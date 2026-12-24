"""vowc build/run --app --target ios: the same app as a desktop one, as an iPhone and iPad app.

The program and runtime/vow_app_ios.m (UIKit, WKWebView, AVFoundation, NSURLSession) are built with Xcode's
clang for iOS 16 and up, into a .app with ui/, the icon (made by actool from icon.png) and an Info.plist.
--target ios-simulator, and vowc run, build for the iOS Simulator and sign for it alone; --target ios builds for
a phone and signs with an Apple Development identity and a provisioning profile Xcode has already made."""
import hashlib
import json
import os
import platform
import plistlib
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
from datetime import datetime, timezone
from pathlib import Path

from .app import RUNTIME, _err, _uses_camera
from .types import eff_base

MIN_IOS = "16.0"
FRAMEWORKS = ("UIKit", "WebKit", "AVFoundation", "CoreImage", "CoreMedia", "CoreVideo", "CoreGraphics", "ImageIO", "Security", "UserNotifications", "Foundation")
PROFILES = Path.home() / "Library/Developer/Xcode/UserData/Provisioning Profiles"
FORWARD = ("VOW_", "ANTHROPIC_", "OPENAI_")      # environment a Simulator run passes on, like a desktop run


def _uses(ck, effect):
    return any(eff_base(u) == effect for f in ck.fn_decls for u in getattr(f.sig, "uses", ()))


def _warn(code, msg):
    print(json.dumps({"severity": "warning", "code": code, "msg": msg}), file=sys.stderr)


def _sdk(simulator):
    sdk = "iphonesimulator" if simulator else "iphoneos"
    r = subprocess.run(["xcrun", "--sdk", sdk, "--show-sdk-path"], capture_output=True, text=True)
    if platform.system() != "Darwin" or r.returncode:
        _err("building for iOS needs a Mac with Xcode (from the App Store), opened once to finish installing")
        return None
    return r.stdout.strip()


def bundle_id(ck):
    return "dev.vow.app." + "".join(c if c.isalnum() else "-" for c in ck.mcp["name"])


def _icon(png, bundle, simulator):
    """icon.png as the asset catalog iOS reads the Home Screen icon from; returns Info.plist keys."""
    with tempfile.TemporaryDirectory() as td:
        sets = Path(td) / "Assets.xcassets" / "AppIcon.appiconset"
        sets.mkdir(parents=True)
        r = subprocess.run(["sips", "-s", "format", "png", "-z", "1024", "1024", str(png), "--out", str(sets / "icon.png")],
                           capture_output=True, text=True)
        if r.returncode:
            _err(f"icon.png could not be read as an image: {r.stderr.strip()[-200:]}")
            return None
        (sets / "Contents.json").write_text(json.dumps({
            "images": [{"filename": "icon.png", "idiom": "universal", "platform": "ios", "size": "1024x1024"}],
            "info": {"author": "vowc", "version": 1}}))
        (sets.parent / "Contents.json").write_text(json.dumps({"info": {"author": "vowc", "version": 1}}))
        partial = Path(td) / "partial.plist"
        r = subprocess.run(["xcrun", "actool", str(sets.parent), "--compile", str(bundle),
                            "--platform", "iphonesimulator" if simulator else "iphoneos",
                            "--minimum-deployment-target", MIN_IOS, "--target-device", "iphone", "--target-device", "ipad",
                            "--app-icon", "AppIcon", "--output-partial-info-plist", str(partial),
                            "--output-format", "human-readable-text"], capture_output=True, text=True)
        if r.returncode or not partial.is_file():
            _err("could not make the app icon from icon.png: " + (r.stderr or r.stdout).strip()[-300:])
            return None
        with open(partial, "rb") as fh:
            return plistlib.load(fh)


def _info(ck, csrc, simulator, ident, sdk):
    from .driver import pim_usage
    shown = ck.mcp["app"]["title"]
    info = {"CFBundleName": shown, "CFBundleDisplayName": shown, "CFBundleExecutable": shown,
            "CFBundleIdentifier": ident, "CFBundlePackageType": "APPL", "CFBundleShortVersionString": "1.0",
            "CFBundleVersion": "1", "CFBundleInfoDictionaryVersion": "6.0", "CFBundleDevelopmentRegion": "en",
            "MinimumOSVersion": MIN_IOS, "LSRequiresIPhoneOS": True, "UIDeviceFamily": [1, 2],
            "CFBundleSupportedPlatforms": ["iPhoneSimulator" if simulator else "iPhoneOS"],
            "DTPlatformName": "iphonesimulator" if simulator else "iphoneos",
            "DTSDKName": Path(sdk).name.removesuffix(".sdk").lower(),
            "UILaunchScreen": {}, "UIRequiredDeviceCapabilities": ["arm64"],
            "UISupportedInterfaceOrientations": ["UIInterfaceOrientationPortrait", "UIInterfaceOrientationLandscapeLeft",
                                                 "UIInterfaceOrientationLandscapeRight"],
            "UISupportedInterfaceOrientations~ipad": ["UIInterfaceOrientationPortrait", "UIInterfaceOrientationPortraitUpsideDown",
                                                      "UIInterfaceOrientationLandscapeLeft", "UIInterfaceOrientationLandscapeRight"],
            # plain http only to this network's own devices (a speaker, a printer); the internet needs https
            "NSAppTransportSecurity": {"NSAllowsLocalNetworking": True}}
    if _uses_camera(ck):
        info["NSCameraUsageDescription"] = f"{shown} shows and uses what your camera sees."
    if any(p.rtc for p in (ck.page, *ck.side_pages)) or _uses(ck, "Net"):
        info["NSLocalNetworkUsageDescription"] = f"{shown} talks to devices on your network."
    info.update(pim_usage(csrc, shown))
    return info


# ---------- signing for a phone ----------

def _profile(path):
    r = subprocess.run(["security", "cms", "-D", "-i", str(path)], capture_output=True)
    return plistlib.loads(r.stdout) if r.returncode == 0 and r.stdout else None


def _identities():
    """{sha1: name} of the code-signing identities in the keychain."""
    r = subprocess.run(["security", "find-identity", "-v", "-p", "codesigning"], capture_output=True, text=True)
    return {m.group(1).lower(): m.group(2) for m in re.finditer(r"\)\s+([0-9A-F]{40})\s+\"([^\"]+)\"", r.stdout)}


def _signing(ident):
    """(profile path, profile, identity sha1, bundle id) for a development profile this Mac can sign with, or None.
    An explicit profile for this app wins; otherwise a wildcard one."""
    ids = _identities()
    now = datetime.now(timezone.utc)
    best = None
    for path in sorted(PROFILES.glob("*.mobileprovision")) if PROFILES.is_dir() else []:
        p = _profile(path)
        if not p or "iOS" not in p.get("Platform", []):
            continue
        ent = p.get("Entitlements", {})
        if not ent.get("get-task-allow"):
            continue                              # development profiles only: those install on your own devices
        exp = p.get("ExpirationDate")
        if exp and exp.replace(tzinfo=timezone.utc) < now:
            continue
        certs = [hashlib.sha1(c).hexdigest() for c in p.get("DeveloperCertificates", [])]
        sha = next((c for c in certs if c in ids), None)
        if not sha:
            continue
        team, app = ent.get("application-identifier", ".").split(".", 1)
        if app == ident:
            return path, p, sha, ident
        if app == "*" and not best:
            best = (path, p, sha, ident)
    return best


def _sign_for_phone(bundle, ident):
    found = _signing(ident)
    if not found:
        _err("signing for a phone needs an Apple Development certificate and a development provisioning profile: "
             "open Xcode, sign in under Settings > Accounts, make any iOS project with your team and run it on your "
             "phone once; vowc then finds what Xcode made. --target ios-simulator needs none of this")
        return False
    path, prof, sha, ident = found
    ent = dict(prof["Entitlements"])
    team = ent["application-identifier"].split(".", 1)[0]
    ent["application-identifier"] = f"{team}.{ident}"
    if "keychain-access-groups" in ent:
        ent["keychain-access-groups"] = [f"{team}.{ident}"]
    shutil.copy(path, bundle / "embedded.mobileprovision")
    with tempfile.NamedTemporaryFile("wb", suffix=".plist", delete=False) as fh:
        plistlib.dump(ent, fh)
        entf = fh.name
    r = subprocess.run(["codesign", "--force", "--sign", sha.upper(), "--entitlements", entf, "--timestamp=none", str(bundle)],
                       capture_output=True, text=True)
    os.unlink(entf)
    if r.returncode:
        _err("could not sign the app: " + r.stderr.strip()[-300:])
        return False
    print(f"signed with {prof.get('TeamName', team)}'s profile \"{prof.get('Name', path.name)}\"")
    return True


# ---------- building ----------

def _bundle(ck, csrc, entry, bundle, release, emit_c, simulator):
    from .driver import compile_c
    sdk = _sdk(simulator)
    if not sdk:
        return False
    if "vow_ov_" in csrc:
        print(json.dumps({"severity": "error", "code": "E0595", "msg": "iOS lets no app draw over others, so an iOS app cannot use "
                          "Overlay", "fix": "draw in the app's own page instead"}), file=sys.stderr)
        return False
    if "vow_sch_add" in csrc or "vow_sch_remove" in csrc or "vow_sch_list" in csrc:
        print(json.dumps({"severity": "error", "code": "E0594", "msg": "iOS decides itself when apps run in the background, so an iOS "
                          "app cannot use Schedule", "fix": "use timers while the app is open, or schedule the Mac, Windows or Linux build"}), file=sys.stderr)
        return False
    if "vow_ctl_" in csrc:                                  # main may name every effect, so look at what is called
        print(json.dumps({"severity": "error", "code": "E0593", "msg": "iOS lets no app see or control other apps, so an iOS app "
                          "cannot use Screen or Control", "fix": "keep those parts in the Mac, Windows or Linux build"}), file=sys.stderr)
        return False
    if "vow_live_" in csrc:
        print(json.dumps({"severity": "error", "code": "E0597", "msg": "an iOS app cannot hold a realtime voice conversation yet: "
                          "iOS has no WebSocket client in Vow", "fix": "keep realtime_open in the Mac, Windows or Linux build, or "
                          "use record_audio, transcribe, chat_stream and speak, which work on iOS"}), file=sys.stderr)
        return False
    if _uses(ck, "Proc"):
        _warn("W0592", "iOS starts no other programs: on an iPhone run() gives \"\" and last_status() is -1, "
                       "so give the program another way: local_addresses() finds the network, and the page opens links itself")
    ident = bundle_id(ck)
    if not simulator:
        found = _signing(ident)
        if found:
            ident = found[3]
    shown = ck.mcp["app"]["title"]
    bundle.mkdir(parents=True)
    arch = f"arm64-apple-ios{MIN_IOS}" + ("-simulator" if simulator else "")
    extra = [str(RUNTIME / "vow_app_ios.m"), "-DVOW_APP", "-DVOW_IOS", "-fobjc-arc", "-isysroot", sdk, "-target", arch]
    for fw in FRAMEWORKS:
        extra += ["-framework", fw]
    ents = None
    if simulator:
        # The Simulator reads an app's entitlements from its program, as Xcode puts them there; without a
        # keychain group the app's own keychain refuses every item
        with tempfile.NamedTemporaryFile("wb", suffix=".plist", delete=False) as fh:
            plistlib.dump({"application-identifier": f"SIMULATOR.{ident}", "keychain-access-groups": [f"SIMULATOR.{ident}"]}, fh)
            ents = fh.name
        extra += ["-Wl,-sectcreate,__TEXT,__entitlements," + ents]
    made = compile_c(csrc, str(bundle / shown), release, emit_c=emit_c, links=ck.links, extra=extra, cross=True)
    if ents:
        os.unlink(ents)
    if not made:
        return False
    shutil.rmtree(bundle / f"{shown}.dSYM", ignore_errors=True)    # debug symbols stay out of the app
    from .ui_bundle import copy_ui
    copy_ui(Path(entry).resolve().parent / "ui", bundle / "ui")
    info = _info(ck, csrc, simulator, ident, sdk)
    icon = Path(entry).resolve().parent / "icon.png"
    if icon.is_file():
        keys = _icon(icon, bundle, simulator)
        if keys is None:
            return False
        info.update(keys)
    with open(bundle / "Info.plist", "wb") as fh:
        plistlib.dump(info, fh)
    if simulator:
        r = subprocess.run(["codesign", "--force", "--sign", "-", "--timestamp=none", str(bundle)], capture_output=True, text=True)
        if r.returncode:
            _err("could not sign the app for the Simulator: " + r.stderr.strip()[-300:])
            return False
        return True
    return _sign_for_phone(bundle, ident)


def build(ck, csrc, entry, out, release, emit_c=None, simulator=False):
    name = ck.mcp["app"]["title"] + (" (Simulator)" if simulator else "")
    bundle = Path(out) if out else Path(entry).resolve().parent / "ios" / f"{name}.app"
    if bundle.suffix != ".app":
        bundle = bundle.with_name(bundle.name + ".app")
    if bundle.exists():
        if not (bundle / "Info.plist").is_file():
            _err(f"{bundle} is in the way and is not an iOS app; move it or choose another -o")
            return 1
        shutil.rmtree(bundle)
    if not _bundle(ck, csrc, entry, bundle, release, emit_c, simulator):
        shutil.rmtree(bundle, ignore_errors=True)
        return 1
    q = shlex.quote(str(bundle))
    if simulator:
        print(f"built {bundle}: install it with: xcrun simctl install booted {q}")
    else:
        print(f"built {bundle}: install it on a connected phone with: xcrun devicectl device install app --device DEVICE {q} "
              f"(xcrun devicectl list devices names them)")
    return 0


# ---------- running in the Simulator ----------

def _simulator():
    """The UDID of the Simulator to use: VOW_IOS_SIMULATOR (a name or UDID), else a booted iPhone, else the newest."""
    r = subprocess.run(["xcrun", "simctl", "list", "devices", "available", "-j"], capture_output=True, text=True)
    if r.returncode:
        _err("the iOS Simulator is not set up: open Xcode once, and add an iOS platform under Settings > Components")
        return None, None
    devs = [(rt, d) for rt, ds in json.loads(r.stdout)["devices"].items() if "iOS" in rt for d in ds]
    want = os.environ.get("VOW_IOS_SIMULATOR", "")
    if want:
        pick = [d for _, d in devs if want in (d["udid"], d["name"])]
        if not pick:
            _err(f"no Simulator called {want}: xcrun simctl list devices available names them")
            return None, None
        return pick[0]["udid"], pick[0]["state"]
    phones = [(rt, d) for rt, d in devs if d["name"].startswith("iPhone")]
    booted = [d for _, d in phones if d["state"] == "Booted"]
    if booted:
        return booted[0]["udid"], "Booted"
    if not phones:
        _err("no iPhone Simulator: add one in Xcode under Window > Devices and Simulators")
        return None, None
    newest = max(phones, key=lambda p: [int(x) for x in re.findall(r"\d+", p[0])])
    return newest[1]["udid"], newest[1]["state"]


def run(ck, csrc, entry, release, emit_c=None):
    """Build for the Simulator, install, start it and show what it prints; Ctrl-C ends it."""
    udid, state = _simulator()
    if not udid:
        return 1
    probe = bool(os.environ.get("VOW_APP_PROBE"))
    if state != "Booted":
        print(f"starting the Simulator {udid} (the first start can take a few minutes)", file=sys.stderr, flush=True)
        subprocess.run(["xcrun", "simctl", "boot", udid], capture_output=True)
    if not probe:
        subprocess.run(["open", "-a", "Simulator", "--args", "-CurrentDeviceUDID", udid], capture_output=True)
    try:
        subprocess.run(["xcrun", "simctl", "bootstatus", udid, "-b"], capture_output=True, timeout=600)
    except subprocess.TimeoutExpired:
        _err(f"the Simulator {udid} did not finish starting within 10 minutes")
        return 1
    with tempfile.TemporaryDirectory() as td:
        bundle = Path(td) / f"{ck.mcp['app']['title']}.app"
        if not _bundle(ck, csrc, entry, bundle, release, emit_c, simulator=True):
            return 1
        print("installing the app", file=sys.stderr, flush=True)
        r = subprocess.run(["xcrun", "simctl", "install", udid, str(bundle)], capture_output=True, text=True)
        if r.returncode:
            _err("could not install the app in the Simulator: " + r.stderr.strip()[-300:])
            return 1
    env = dict(os.environ)
    for k, v in os.environ.items():
        if k.startswith(FORWARD):
            env["SIMCTL_CHILD_" + k] = v
    try:
        print("launching it", file=sys.stderr, flush=True)
        r = subprocess.run(["xcrun", "simctl", "launch", "--console-pty", "--terminate-running-process", udid, bundle_id(ck)],
                           env=env, timeout=300 if probe else None)   # a probe ends itself; the page gets 60 s to load
        return r.returncode
    except subprocess.TimeoutExpired:
        subprocess.run(["xcrun", "simctl", "terminate", udid, bundle_id(ck)], capture_output=True)
        _err("the probe did not finish within 5 minutes")
        return 1
    except KeyboardInterrupt:
        subprocess.run(["xcrun", "simctl", "terminate", udid, bundle_id(ck)], capture_output=True)
        return 130

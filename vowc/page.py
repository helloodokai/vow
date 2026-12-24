"""What an app's page may reach beyond its own files, declared once at the top of the program:

    page uses Net("api.openai.com"), Microphone, Camera, Screen, WebRTC, Secret("OPENAI_API_KEY");

Net names the one host the page may connect to (fetch, WebSocket), over https and wss only: it becomes the page's
Content Security Policy connect-src, and every other host stays blocked. Microphone, Camera and Screen let the page's
getUserMedia and getDisplayMedia have those; the shell grants them for the app's own page and nothing else, and the
system still asks the person. Secret names the keys the page may keep in the system keychain itself, with
vowSecret.save(name, value): the value goes from the page to the keychain without passing through the program.

WebRTC is the wide one. A call's media goes to whatever address its offer and answer name, which no CSP covers, so
naming a host does not hold it. A page that does not declare it has none: each shell turns WebRTC off in the engine
(WebKit's PeerConnectionEnabled, WebKitGTK's enable-webrtc) or, where Chromium cannot, leaves it no address to reach
(WebView2: UDP off and every TCP connection through a proxy that answers nothing). A page that declares it may call
anywhere; the review card and vow.policy say so in those words, and such an app has no sealed frame, since a page the
app did not write would get the same way out.

A second page of its own holds a call apart from that:

    page "call.html" uses Microphone, Camera, Screen, WebRTC calls offer;

ui/call.html runs in a web view of its own, opened by the main page (vowPage) and seen by nobody. It has what its own
line says and nothing of the main page's; it may call only the pub fns after calls; it has no sealed frame, no vowSocket
and no keychain. The main page keeps its sealed frame and has no WebRTC."""
import json
import re
from dataclasses import dataclass

from .types import eff_args, eff_base, satisfies

_LABEL = r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?"
_HOST = re.compile(rf"{_LABEL}(?:\.{_LABEL})+")
_PATH = re.compile(r"(?:/[A-Za-z0-9._~%!$&'()+,;=:@-]*)*")


@dataclass(frozen=True)
class PageReach:
    host: str = ""             # "api.openai.com" or "api.openai.com/v1/realtime"
    mic: bool = False
    cam: bool = False
    screen: bool = False
    rtc: bool = False          # WebRTC calls, to any address
    secrets: tuple = ()        # ("OPENAI_API_KEY",): keys the page keeps in the keychain itself
    file: str = ""
    line: int = 0
    name: str = ""             # a second page: its file in ui/; "" is the app's own page
    calls: tuple = ()          # the pub fns a second page may call

    @property
    def who(self):
        return f"its page {self.name}" if self.name else "its page"

    @property
    def uses(self):
        """How the program declares it, for messages."""
        return f'page "{self.name}" uses' if self.name else "page uses"

    def connect_src(self):
        """The CSP sources for the host: https and wss only."""
        return f"https://{self.host} wss://{self.host}" if self.host else ""

    def in_english(self):
        """For the review card: empty when the page reaches nothing beyond its own files."""
        parts = []
        if self.host:
            parts.append(f"{self.who} talks to {self.host} (https and wss)" if self.rtc else
                         f"{self.who} talks only to {self.host} (https and wss, no WebRTC)")
        if self.rtc:
            parts.append(f"{self.who} makes WebRTC calls, which can send sound, video and data to any address")
        if self.mic:
            parts.append(f"{self.who} listens through the microphone")
        if self.cam:
            parts.append(f"{self.who} sees through the camera")
        if self.screen:
            parts.append(f"{self.who} may ask to see the screen")
        if self.secrets:
            parts.append(f"{self.who} keeps {', '.join(self.secrets)} in the keychain, never through the program")
        if self.name:
            parts.append(f"{self.who} may call only {', '.join(self.calls)}" if self.calls else f"{self.who} calls no function")
        return "; ".join(parts)

    def secrets_c(self):
        """The names for the runtime's check: ",A,B,"."""
        return "," + ",".join(self.secrets) + "," if self.secrets else ""

    def no_call(self):
        """Why the page has no RTCPeerConnection, and what to do instead."""
        if self.rtc:
            return ("this system's web view has no WebRTC (on Linux, WebKitGTK built without it); "
                    "talk to the model over a WebSocket, or from the program with realtime_open")
        why = ("this app's page has no WebRTC: a call goes to whatever address its offer and answer name, "
               "which no Content Security Policy covers, so the program must say " + self.uses + " WebRTC"
               + ("" if self.name else ", or give the call a page of its own (page \"call.html\" uses WebRTC)"))
        if self.name:
            return why
        if self.host:
            return f"{why}. Or send the microphone to {self.host} over a WebSocket (wss://{self.host}) instead"
        return f"{why}. Or talk with a model from the program with realtime_open"

    def guard_js(self):
        """The page's own refusal, before the shell's: getUserMedia and getDisplayMedia fail at once saying what the
        program must declare; a web view with no media capture at all says that, never a silent undefined; and
        RTCPeerConnection, where the page has none, says why and what to do."""
        flag = lambda b: str(b).lower()
        uses = self.uses.replace('"', '\\"')
        return ("(() => { const md = navigator.mediaDevices, real = md && md.getUserMedia && md.getUserMedia.bind(md);\n"
                "  const show = md && md.getDisplayMedia && md.getDisplayMedia.bind(md);\n"
                f"  const mic = {flag(self.mic)}, cam = {flag(self.cam)}, screen = {flag(self.screen)};\n"
                "  const no = (why, name) => Promise.reject(new DOMException(why, name || 'NotAllowedError'));\n"
                "  const ask = c => {\n"
                "    c = c || {};\n"
                "    if (c.video && !cam) return no(\"this app's page may not use the camera: the program needs " + uses + " Camera "
                "(or shows it with camera_start)\");\n"
                "    if (c.audio && !mic) return no(\"this app's page may not use the microphone: the program needs " + uses + " Microphone\");\n"
                "    if (!real) return no(\"this system's web view gives pages no microphone or camera (on Linux, WebKitGTK built without "
                "media streams); use record_audio or camera_start in the program instead\", 'NotSupportedError');\n"
                "    return real(c);\n"
                "  };\n"
                "  const askShow = c => !screen ? no(\"this app's page may not see the screen: the program needs " + uses + " Screen\")\n"
                "    : !show ? no(\"this system's web view cannot share the screen (iOS has no screen sharing for pages)\", 'NotSupportedError')\n"
                "    : show(c);\n"
                "  if (md) for (const [k, value] of [['getUserMedia', ask], ['getDisplayMedia', askShow]]) Object.defineProperty(md, k, { value });\n"
                "  else Object.defineProperty(navigator, 'mediaDevices', { value: Object.freeze({ getUserMedia: ask, getDisplayMedia: askShow, "
                "enumerateDevices: () => Promise.resolve([]) }) });\n"
                "  // without page uses WebRTC the shell turns it off in the engine for every frame (Windows: it can reach no\n"
                "  // address); this only says so, in words, where a page looks first\n"
                f"  if ({flag(self.rtc)} && window.RTCPeerConnection) return;\n"
                "  const no_call = function () { throw new DOMException(" + json.dumps(self.no_call()) + ", 'NotSupportedError'); };\n"
                "  for (const k of ['RTCPeerConnection', 'webkitRTCPeerConnection']) Object.defineProperty(window, k, { value: no_call });\n"
                "})();\n")


def host_problem(h):
    """Why h cannot be the page's host, or None. One public name, no wildcard, address, port or scheme."""
    host, _, path = h.partition("/")
    if "://" in h:
        return f"{h!r} has a scheme; write the host alone, like \"api.openai.com\" (the page uses https and wss)"
    if "*" in h:
        return f"{h!r} is a wildcard; name the one host the page talks to"
    if ":" in host or "[" in host:
        return f"{h!r} has a port or is an address; the page talks to one named host over https or wss"
    if host != host.lower():
        return f"{h!r}: write the host in lower case"
    if host == "localhost" or host.endswith(".localhost") or re.fullmatch(r"[0-9.]+", host):
        return (f"{h!r} is this computer or an address; the page already talks to the program through vow.NAME(...), "
                "so call a pub fn instead")
    if not _HOST.fullmatch(host):
        return f"{h!r} is not a host name like \"api.openai.com\""
    if path and not _PATH.fullmatch("/" + path):
        return f"{h!r} has a path that is not plain URL text"
    return None


def page_reach(pages, d, policy=None, web=False):
    """pages: the A.Page of the app's own page. At most one, naming Net with one host and the devices, inside vow.policy."""
    if not pages:
        return PageReach()
    if web:
        d.err("E0550", pages[0], "page uses is for an app's page (vowc --app); in a web build the page is the browser's "
                                 "own, and its network, microphone and camera are the browser's to give",
              "build with --app, or keep the page line out of the web build")
    for extra in pages[1:]:
        d.err("E0598", extra, "a program has one page declaration; put the host and the microphone in the first")
    return reach(pages[0], d, policy)


def side_pages(pages, d, policy, web, ui, fns):
    """The program's second pages: page "call.html" uses ... calls f;. fns: the pub fns a page may be given."""
    out = {}
    for p in pages:
        if web:
            d.err("E0550", p, "a second page is for an app (vowc --app); in a web build the page is the browser's own",
                  "build with --app, or keep the page line out of the web build")
            continue
        if not re.fullmatch(r"(?:[A-Za-z0-9_-][A-Za-z0-9._-]*/)*[A-Za-z0-9_-][A-Za-z0-9._-]*\.html?", p.name):
            d.err("E0598", p, f'{p.name!r} is not a page: name a file in ui/, like page "call.html" uses Microphone;')
            continue
        if p.name in ("index.html", "index.htm"):
            d.err("E0598", p, "index.html is the app's own page; say page uses ...; for that one")
            continue
        if p.name in out:
            d.err("E0598", p, f'page "{p.name}" is declared twice; put everything in the first')
            continue
        if not (ui / p.name).is_file():
            d.err("E0598", p, f'page "{p.name}": there is no {p.name} in ui/', f"make {ui / p.name}")
            continue
        calls = []
        for t in p.calls:
            if t.text not in fns:
                d.err("E0598", t, f'page "{p.name}" calls {t.text}, and the program\'s main file has no pub fn {t.text} '
                                  f"(its pub functions: {', '.join(sorted(fns)) or 'none'})")
            elif t.text not in calls:
                calls.append(t.text)
        out[p.name] = reach(p, d, policy, tuple(calls))
    return list(out.values())


def reach(p, d, policy, calls=()):
    allowed = set() if policy is None else policy.allowed(p.file)
    if policy is not None and p.name:                    # allow WebRTC in "ui/call.html";
        allowed |= {e for e, f in policy.entries if f is not None and f.removeprefix("./") == f"ui/{p.name}"}
    host, has, secrets = "", set(), []
    for e, tok in p.uses:
        base = eff_base(e)
        args = eff_args(e) or ()
        if policy is not None and not satisfies(e, allowed):
            d.err("E0560", tok, f'page{f' "{p.name}"' if p.name else ''} uses {e}, which vow.policy does not allow')
        if base == "Net":
            if not args:
                d.err("E0598", tok, "page uses Net needs the one host the page may connect to, like Net(\"api.openai.com\"); "
                                    "a page that may reach anywhere is not allowed")
            elif any(a in ("read", "write") for a in args):
                d.err("E0598", tok, "a page's network is named by host only; read and write do not apply to it")
            elif len(args) > 1 or host:
                d.err("E0598", tok, "a page talks to one host; put the others behind a pub fn the page calls")
            elif host_problem(args[0]):
                d.err("E0598", tok, host_problem(args[0]))
            else:
                host = args[0]
        elif base in ("Microphone", "Camera", "Screen", "WebRTC") and not args:
            has.add(base)
        elif base == "Secret" and p.name:
            d.err("E0598", tok, "a second page keeps no keys; the app's own page can (page uses Secret(\"NAME\");)")
        elif base == "Secret" and args:
            for a in args:
                if not re.fullmatch(r"[A-Z0-9_]{1,63}", a):
                    d.err("E0598", tok, f"{a!r}: a key's name is like OPENAI_API_KEY (A-Z, 0-9 and _)")
                elif a not in secrets:
                    secrets.append(a)
        elif base == "Secret":
            d.err("E0598", tok, "page uses Secret names the keys the page may keep, like Secret(\"OPENAI_API_KEY\"); "
                                "a page that may keep any key is not allowed")
        else:
            d.err("E0598", tok, f"a page may use Net(\"host\"), Microphone, Camera, Screen, WebRTC and Secret(\"NAME\"), not {e}")
    return PageReach(host, "Microphone" in has, "Camera" in has, "Screen" in has, "WebRTC" in has, tuple(secrets), p.file, p.line,
                     p.name, calls)

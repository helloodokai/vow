"""What an app's page may reach beyond its own files, declared once at the top of the program:

    page uses Net("api.openai.com"), Microphone;

Net names the one host the page may connect to (fetch, WebSocket, a WebRTC call's offer), over https and wss only:
it becomes the page's Content Security Policy connect-src, and every other host stays blocked. Microphone lets the
page's getUserMedia have the microphone; the shell grants it for the app's own page and nothing else."""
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
    file: str = ""
    line: int = 0

    def connect_src(self):
        """The CSP sources for the host: https and wss only."""
        return f"https://{self.host} wss://{self.host}" if self.host else ""

    def in_english(self):
        """For the review card: empty when the page reaches nothing beyond its own files."""
        parts = []
        if self.host:
            parts.append(f"its page talks only to {self.host} (https and wss)")
        if self.mic:
            parts.append("its page listens through the microphone")
        return "; ".join(parts)

    def guard_js(self):
        """The page's own refusal, before the shell's: getUserMedia without page uses Microphone, or for the camera,
        fails at once saying why; a web view with no media capture at all says that, never a silent undefined."""
        return ("(() => { const md = navigator.mediaDevices, real = md && md.getUserMedia && md.getUserMedia.bind(md);\n"
                f"  const mic = {str(self.mic).lower()};\n"
                "  const no = (why, name) => Promise.reject(new DOMException(why, name || 'NotAllowedError'));\n"
                "  const ask = c => {\n"
                "    c = c || {};\n"
                "    if (c.video) return no(\"an app's page may not use the camera: use camera_start in the program\");\n"
                "    if (c.audio && !mic) return no(\"this app's page may not use the microphone: the program needs page uses Microphone\");\n"
                "    if (!real) return no(\"this system's web view gives pages no microphone (on Linux, WebKitGTK built without "
                "media streams); use record_audio in the program instead\", 'NotSupportedError');\n"
                "    return real(c);\n"
                "  };\n"
                "  if (md) Object.defineProperty(md, 'getUserMedia', { value: ask });\n"
                "  else Object.defineProperty(navigator, 'mediaDevices', { value: Object.freeze({ getUserMedia: ask, "
                "enumerateDevices: () => Promise.resolve([]) }) });\n"
                "  const RTC = window.RTCPeerConnection, host = " + ("true" if self.host else "false") + ";\n"
                "  if (!RTC && !host) return;\n"
                "  // a call goes only through the named host: no call at all without one, and no STUN or TURN servers of its own\n"
                "  const call = function (cfg) {\n"
                "    if (!host) throw new DOMException(\"this app's page may not open a call: the program needs page uses Net(\\\"host\\\")\", 'NotAllowedError');\n"
                "    if (cfg && cfg.iceServers && cfg.iceServers.length) throw new DOMException(\"this app's page may not name STUN or TURN servers: "
                "a call goes through the host page uses Net names\", 'NotAllowedError');\n"
                "    if (!RTC) throw new DOMException(\"this system's web view has no WebRTC (on Linux, WebKitGTK built without it): "
                "send the microphone to the host over a WebSocket instead\", 'NotSupportedError');\n"
                "    return new RTC(cfg);\n"
                "  };\n"
                "  if (RTC) call.prototype = RTC.prototype;\n"
                "  for (const k of ['RTCPeerConnection', 'webkitRTCPeerConnection']) Object.defineProperty(window, k, { value: call });\n"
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
    """pages: every A.Page in the program. At most one, naming Net with one host and Microphone, inside vow.policy."""
    if not pages:
        return PageReach()
    if web:
        d.err("E0550", pages[0], "page uses is for an app's page (vowc --app); in a web build the page is the browser's "
                                 "own, and its network and microphone are the browser's to give",
              "build with --app, or keep the page line out of the web build")
    for extra in pages[1:]:
        d.err("E0598", extra, "a program has one page declaration; put the host and the microphone in the first")
    p = pages[0]
    host, mic = "", False
    for e, tok in p.uses:
        base = eff_base(e)
        args = eff_args(e) or ()
        if policy is not None and not satisfies(e, policy.allowed(p.file)):
            d.err("E0560", tok, f"page uses {e}, which vow.policy does not allow")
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
        elif base == "Microphone" and not args:
            mic = True
        else:
            d.err("E0598", tok, f"a page may use Net(\"host\") and Microphone, not {e}")
    return PageReach(host, mic, p.file, p.line)

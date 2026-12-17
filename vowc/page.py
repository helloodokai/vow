"""What an app's page may reach beyond its own files, declared once at the top of the program:

    page uses Net("api.openai.com"), Microphone;

Net names the hosts the page may connect to (fetch, WebSocket, a WebRTC call's offer), and only those: they become the
page's Content Security Policy connect-src. Microphone and Camera let the page's getUserMedia have that device; the
shell grants it for the app's own page and nothing else, and refuses whatever is not declared."""
from dataclasses import dataclass

from .types import eff_args, eff_base

LOOPBACK = ("127.0.0.1", "localhost", "[::1]")


@dataclass(frozen=True)
class PageReach:
    hosts: tuple = ()          # "api.openai.com" or "api.openai.com/v1/realtime"
    mic: bool = False
    camera: bool = False
    file: str = ""
    line: int = 0

    def connect_src(self):
        """The CSP sources for hosts: https and wss, or for this computer http and ws on any port."""
        out = []
        for h in self.hosts:
            host, slash, path = h.partition("/")
            path = slash + path
            if host in LOOPBACK:
                out += [f"http://{host}:*{path}", f"ws://{host}:*{path}"]
            else:
                out += [f"https://{host}{path}", f"wss://{host}{path}"]
        return " ".join(out)

    def in_english(self):
        """For the review card: empty when the page reaches nothing beyond its own files."""
        parts = []
        if self.hosts:
            parts.append("its page talks only to " + ", ".join(self.hosts))
        if self.mic:
            parts.append("its page listens through the microphone")
        if self.camera:
            parts.append("its page uses the camera")
        return "; ".join(parts)

    def guard_js(self):
        """The page's own refusal, before the shell's: getUserMedia for an undeclared device fails at once, saying why."""
        return ("(() => { const md = navigator.mediaDevices, real = md && md.getUserMedia && md.getUserMedia.bind(md);\n"
                f"  const mic = {str(self.mic).lower()}, cam = {str(self.camera).lower()};\n"
                "  const no = why => Promise.reject(new DOMException(why, 'NotAllowedError'));\n"
                "  const ask = c => {\n"
                "    c = c || {};\n"
                "    if (c.audio && !mic) return no(\"this app's page may not use the microphone: the program needs page uses Microphone\");\n"
                "    if (c.video && !cam) return no(\"this app's page may not use the camera: the program needs page uses Camera\");\n"
                "    if (!real) return no('this system\\'s web view gives the page no microphone or camera');\n"
                "    return real(c);\n"
                "  };\n"
                "  if (md) Object.defineProperty(md, 'getUserMedia', { value: ask });\n"
                "  else Object.defineProperty(navigator, 'mediaDevices', { value: Object.freeze({ getUserMedia: ask, "
                "enumerateDevices: () => Promise.resolve([]) }) });\n"
                "})();\n")


def page_reach(pages, d):
    """pages: every A.Page in the program. At most one; Net only with hosts; devices Microphone and Camera."""
    if not pages:
        return PageReach()
    for extra in pages[1:]:
        d.err("E0598", extra, "a program has one page declaration; put every host and device in the first",
              None)
    p = pages[0]
    hosts, mic, camera = [], False, False
    for e, tok in p.uses:
        base = eff_base(e)
        args = eff_args(e) or ()
        if base == "Net":
            if not args:
                d.err("E0598", tok, "page uses Net needs the hosts the page may connect to, like Net(\"api.openai.com\"); "
                                    "a page that may reach anywhere is not allowed")
            elif any(a in ("read", "write") for a in args):
                d.err("E0598", tok, "a page's network is named by host only; read and write do not apply to it")
            else:
                hosts += [a for a in args if a not in hosts]
        elif base == "Microphone" and not args:
            mic = True
        elif base == "Camera" and not args:
            camera = True
        else:
            d.err("E0598", tok, f"a page may use Net(\"host\", ...), Microphone and Camera, not {e}")
    return PageReach(tuple(hosts), mic, camera, p.file, p.line)

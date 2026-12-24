"""vow.policy: what a whole program may ever do, written once by a person.

    // comments
    allow Io;
    allow Fs(read, "data");
    allow Net("api.stripe.com/v1/refunds") in "billing.vow";
    allow link "sqlite3";

It sits next to the entry file. With no vow.policy nothing changes. With one, every function's
uses must fit inside the entries for its file, main may only do what the policy allows, and the
built program also runs inside an operating-system sandbox made from the same entries (macOS: the system
sandbox; Linux: Landlock and seccomp; Windows: an AppContainer).
"""
import os
import re
from dataclasses import dataclass, field
from pathlib import Path

from .types import EFFECTS, PAGE_EFFECTS

# effects that work through other apps (the window server, the clipboard, notifications, the launcher): a process
# sandbox would cut them off, so a program using one runs without the OS sandbox; vow.policy still limits it
DESKTOP = {"Ui", "Clipboard", "Notify", "Open", "Calendar", "Reminders", "Contacts", "Screen", "Control", "Schedule", "Overlay", "Pick", "Speech", "Microphone", "Location", "Photos", "Presence"}

LINE = re.compile(r'^allow\s+(?:link\s+"([^"]+)"|([A-Za-z]+)\s*(?:\(([^)]*)\))?)\s*(?:in\s+"([^"]+)")?\s*;$')


@dataclass
class Policy:
    path: Path
    entries: list = field(default_factory=list)      # (effect, file or None)
    links: set = field(default_factory=set)

    def allowed(self, file):
        """Effects a function in this file may use."""
        rel = os.path.normpath(os.path.relpath(os.path.abspath(file), self.path.parent))
        return {e for e, f in self.entries if f is None or os.path.normpath(f) == rel}

    def sandbox_effects(self):
        """Everything allowed anywhere in the program: what the operating system lets the process do."""
        return {e for e, _ in self.entries}


def effect_text(name, args):
    """The checker's spelling of an effect: Fs and Db scopes keep their quotes, Net hosts lose them."""
    if args is None:
        return name
    parts = [a.strip() for a in args.split(",") if a.strip()]
    if name not in ("Fs", "Db"):
        parts = [a.strip('"') for a in parts]
    return f"{name}({','.join(parts)})"


def load(entry, d):
    """The vow.policy next to the entry file, or None when there is none."""
    path = Path(entry).resolve().parent / "vow.policy"
    if not path.exists():
        return None
    pol = Policy(path)
    for n, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        line = raw.split("//", 1)[0].strip()
        if not line:
            continue
        m = LINE.match(line)
        at = (str(path), n, 1)
        if not m:
            d.err("E0561", at, 'vow.policy lines look like: allow Net("api.x.com"); or allow Fs(read, "data") in "a.vow"; '
                               'or allow link "sqlite3";')
            continue
        lib, name, args, file = m.groups()
        if lib:
            pol.links.add(lib)
            continue
        if name not in EFFECTS + PAGE_EFFECTS:
            d.err("E0561", at, f"unknown effect '{name}' in vow.policy; the effects are {', '.join(EFFECTS + PAGE_EFFECTS)}")
            continue
        pol.entries.append((effect_text(name, args), file))
    return pol



SYSTEM_READ = ('(allow file-read-data (literal "/"))(allow file-read* (subpath "/usr") (subpath "/bin") (subpath "/System") (subpath "/Library") '
               '(subpath "/private/etc/ssl") (subpath "/private/var/db") (subpath "/opt/homebrew") (subpath "/dev"))')


def sandbox_profile(effects):
    """macOS sandbox rules (SBPL) allowing only what these effects need; None when the OS sandbox can't apply.
    @CWD@ and @ARGS@ are filled in when the program starts (the working folder, the command-line paths).
    Host names and Db tables are not visible to the OS: the network is on or off, Db may use the working folder."""
    from .types import eff_base, scope_parts
    bases = {eff_base(e) for e in effects}
    if bases & DESKTOP:
        return None

    def esc(s):
        return s.replace("\\", "\\\\").replace('"', '\\"')

    def where(s):
        if s == "args":
            return "@ARGS@"
        p = s.strip('"')
        if p.startswith("/"):
            return f'(subpath "{esc(p.rstrip("/") or "/")}")'
        p = p.removeprefix("./").rstrip("/")
        return '(subpath "@CWD@")' if p in ("", ".") else f'(subpath "@CWD@/{esc(p)}")'

    rules = ["(version 1)", "(deny default)", "(allow file-read-metadata)", "(allow sysctl-read)",
             '(allow file-read* (literal "/dev/urandom") (literal "/dev/random") (literal "/dev/null"))',
             '(allow file-write-data (literal "/dev/null") (literal "/dev/tty"))']
    for e in sorted(effects):
        if eff_base(e) != "Fs":
            continue
        modes, scopes = scope_parts(e)
        if scopes and not scopes - {"picked"}:     # picked files need Pick, which runs without the OS sandbox
            continue
        scopes = scopes - {"picked"}
        for m in sorted(modes):
            op = "file-read*" if m == "read" else "file-write*"
            rules.append(f"(allow {op} {' '.join(where(s) for s in sorted(scopes))})" if scopes else f"(allow {op})")
    if "Proc" in bases:
        rules += ["(allow process-fork)", "(allow process-exec*)", "(allow mach-lookup)", SYSTEM_READ]
    if bases & {"Net", "Model", "Mcp"}:     # HTTP runs in this process; hosts are checked by Vow on every request and redirect
        rules += ["(allow network-outbound)", "(allow network-bind)", "(allow network-inbound)", "(allow mach-lookup)",
                  SYSTEM_READ]
    if "Db" in bases:
        rules += ['(allow file-read* file-write* (subpath "@CWD@") (subpath "/private/var/tmp"))']
    if "Secret" in bases:   # the keychain, through /usr/bin/security (run by popen: /bin/sh, which is /bin/bash) and no other program
        rules += ["(allow process-fork)", '(allow process-exec (literal "/bin/sh") (literal "/bin/bash") (literal "/usr/bin/security"))',
                  "(allow mach-lookup)", "(allow ipc-posix-shm*)", SYSTEM_READ,
                  '(allow file-read* file-write* (regex #"/Library/Keychains(/|$)"))',
                  '(allow file-read* (regex #"/Library/Preferences/"))',
                  '(allow file-write-data (literal "/dev/null"))']
    return "".join(dict.fromkeys(rules))


def sandbox_spec(effects):
    """The same rules for Linux (Landlock and seccomp) and Windows (an AppContainer), one per line:
    "r PATH" or "w PATH" for a folder and everything in it (@CWD@ is the working folder, @ARGS@ the command-line
    paths), "R" or "W" for anywhere, "n" network, "p" run programs, "d" the database's files. None when the
    OS sandbox can't apply. A scope with a control character is left out, so it can only allow less."""
    from .types import eff_base, scope_parts
    bases = {eff_base(e) for e in effects}
    if bases & DESKTOP:
        return None

    def where(s):
        if s == "args":
            return "@ARGS@"
        p = s.strip('"')
        if p.startswith("/"):
            return p.rstrip("/") or "/"
        p = p.removeprefix("./").rstrip("/")
        return "@CWD@" if p in ("", ".") else f"@CWD@/{p}"

    lines = []
    for e in sorted(effects):
        if eff_base(e) != "Fs":
            continue
        modes, scopes = scope_parts(e)
        if scopes and not scopes - {"picked"}:
            continue
        scopes = scopes - {"picked"}
        for m in sorted(modes):
            if not scopes:
                lines.append(m[0].upper())
            lines += [f"{m[0]} {where(s)}" for s in sorted(scopes) if not any(ord(c) < 32 for c in s)]
    if "Proc" in bases:
        lines.append("p")
    if bases & {"Net", "Model", "Mcp"}:
        lines.append("n")
    if "Db" in bases:
        lines.append("d")
    if "Secret" in bases:   # the keychain helper (secret-tool on Linux) is a program of its own, over D-Bus
        lines += ["p", "n"]
    return "\n".join(dict.fromkeys(lines))

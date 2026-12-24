"""vowc deploy KIND main.vow: everything needed to run a program as a service, a scheduled job, a container
or an AWS Lambda function, written from what main actually does (its effects, hosts and secrets), so the
sandbox it gets is no wider than the program needs. Nothing is sent anywhere: it writes files and says the
one command that installs them."""
import json
import os
import platform
import re
import shutil
import sys
from pathlib import Path

KINDS = ("systemd", "cron", "container", "lambda")
USAGE = ("usage: vowc deploy systemd|cron|container|lambda main.vow [--every WHEN] [--name NAME] [--port N] [--domain NAME] [-o DIR] [-- ARGS]\n"
         "  WHEN: 5m, 15m, hourly, daily, \"daily 09:30\", weekly, or a cron line \"*/10 * * * *\" (cron only)")


# ---- what the program does, from its effects

def profile(ck, files):
    """What main does, in the terms a deploy needs."""
    from .driver import manifest
    from .types import satisfies, scope_parts
    from .agent_cmds import secrets_reached
    row = next(r for r in manifest(ck) if r["name"] == "main")
    used = [next((d for d in row["declared"] if satisfies(u, {d})), u.replace("*", "")) for u in row["used"]]
    bases = {u.split("(")[0] for u in used}
    hosts = []
    for u in used:
        if u.startswith("Net("):
            hosts += [h.strip().strip('"') for h in u[4:-1].split(",") if h.strip() and h.strip() not in ("read", "write")]
    any_host = "Net" in bases and (not hosts or any(u == "Net" or not scope_parts(u)[1] for u in used if u.startswith("Net")))
    src = "\n".join(Path(f).read_text(encoding="utf-8") for f in files)
    secrets = secrets_reached(ck.fns.get("main"))
    calls_out = any(f + "(" in src for f in ("http_get", "http_post", "http_request", "http_all", "http_get_all",
                                              "tcp_connect", "ws_connect", "ws_connect_with", "ask", "ask_system", "try_ask_system"))
    listens = "tcp_listen(" in src or "http_listen(" in src
    calls_out = calls_out or "Model" in bases or "postgres://" in src or "DATABASE_URL" in src
    return {
        "net": ("Net" in bases or "Model" in bases) and (calls_out or not listens), "hosts": [] if any_host else sorted(set(hosts)),
        "listens": listens, "db": "Db" in bases, "proc": "Proc" in bases,
        "writes": any(u == "Fs" or u.startswith("Fs(write") or (u.startswith("Fs(") and "write" in u) for u in used)
                  or "Db" in bases,
        "write_dirs": write_dirs(used),
        "model": "Model" in bases, "secrets": [n for n, _ in secrets if n != "*"],   # a secret named at run time has no line to fill in
        "postgres": "postgres://" in src or "DATABASE_URL" in src,
    }


def write_dirs(used):
    """Where main may write: None for anywhere, else the folders (and "args" for paths given on the command line)."""
    dirs = []
    for u in used:
        if u == "Fs":
            return None
        if u.startswith("Fs(") and "write" in u:
            rest = [w.strip().strip('"') for w in u[3:-1].split(",")[1:] if w.strip()]
            if not rest:
                return None
            dirs += rest
    return dirs


def schedule(when, kind):
    """(cron line, systemd OnCalendar) for a WHEN, or an error message."""
    w = when.strip().lower()
    m = re.fullmatch(r"(\d+)m", w)
    if m:
        n = int(m.group(1))
        if not 1 <= n <= 59 or 60 % n:
            return None, f"--every {when}: minutes must divide an hour (1, 2, 5, 10, 15, 20, 30)"
        return (f"*/{n} * * * *", f"*:0/{n}"), None
    if w in ("1h", "hourly"):
        return ("0 * * * *", "hourly"), None
    if w == "weekly":
        return ("0 0 * * 1", "Mon *-*-* 00:00:00"), None
    m = re.fullmatch(r"daily(?: (\d{1,2}):(\d{2}))?", w)
    if m:
        h, mi = (int(m.group(1)), int(m.group(2))) if m.group(1) else (0, 0)
        if h > 23 or mi > 59:
            return None, f"--every {when}: the time is HH:MM, 00:00 to 23:59"
        return (f"{mi} {h} * * *", f"*-*-* {h:02d}:{mi:02d}:00"), None
    if len(w.split()) == 5 and re.fullmatch(r"[\d*/,\- ]+", w):
        if kind != "cron":
            return None, f"--every {when}: a cron line works for cron; for {kind} use 5m, hourly, daily, \"daily 09:30\" or weekly"
        return (w, None), None
    return None, f"--every {when}: use 5m, 15m, hourly, daily, \"daily 09:30\", weekly, or a cron line for cron"


def vow_ref():
    """The release tag a container build fetches the compiler from: this compiler's own version."""
    from .driver import RUNTIME
    log = (RUNTIME.parent / "CHANGELOG.md")
    m = re.search(r"^## v(\d+)\.(\d+)", log.read_text(encoding="utf-8"), re.M) if log.exists() else None
    return f"v{m.group(1)}.{m.group(2)}.0" if m else "main"


# ---- the files for each kind

def secrets_env(p, name):
    model_keys = ("VOW_MODEL", "ANTHROPIC_API_KEY", "OPENAI_API_KEY") if p["model"] else ()
    keys = [k for k in p["secrets"] if k not in model_keys]
    if p["postgres"] and "DATABASE_URL" not in keys:
        keys.append("DATABASE_URL")
    if not keys and not model_keys:
        return None
    lines = [f"# values for {name}; copy to secrets.env, fill in, and keep it out of git (chmod 600)"]
    lines += [f"{k}=" for k in keys]
    if model_keys:
        lines += ["# the model: claude-opus-5-5 with ANTHROPIC_API_KEY, openai:NAME with OPENAI_API_KEY,",
                  "# or ollama:NAME for a model on this server (no key). Leave the others empty.",
                  "# VOW_EMBED_MODEL picks the embedding model the same way, e.g. ollama:nomic-embed-text."]
        lines += [f"{k}=" for k in model_keys]
    return "\n".join(lines) + "\n"


def sh_words(args):
    """ARGS as shell words, each quoted"""
    import shlex
    return "".join(" " + shlex.quote(a) for a in args)


def systemd_words(args):
    """ARGS for an ExecStart= line: systemd's own quoting, with % and $ escaped"""
    out = ""
    for a in args:
        a = a.replace("\\", "\\\\").replace('"', '\\"').replace("%", "%%").replace("$", "$$")
        out += f' "{a}"'
    return out


def caddy_site(name, domain, port):
    """HTTPS for a server: Caddy gets and renews the certificate and passes requests to the program on this machine."""
    return (f"# {name}: HTTPS for {domain}, written by vowc deploy. Caddy gets and renews the certificate;\n"
            f"# the program listens on 127.0.0.1:{port} only. Visitors' addresses are in X-Forwarded-For.\n"
            f"{domain} {{\n\tencode zstd gzip\n\treverse_proxy 127.0.0.1:{port}\n}}\n")


def caddy_install(name, domain):
    return f"""if command -v caddy >/dev/null 2>&1; then
  install -d -m 755 /etc/caddy/sites
  install -m 644 {name}.caddy /etc/caddy/sites/{name}.caddy
  grep -qs '^import /etc/caddy/sites/\\*' /etc/caddy/Caddyfile || printf '\\nimport /etc/caddy/sites/*.caddy\\n' >> /etc/caddy/Caddyfile
  if caddy validate --config /etc/caddy/Caddyfile --adapter caddyfile >/dev/null; then
    systemctl reload caddy
    echo "https://{domain} (point its DNS at this server and open ports 80 and 443)"
  else
    echo "Caddy rejected /etc/caddy/Caddyfile (see above); {name} itself is running"; exit 1
  fi
else
  echo "for HTTPS install Caddy (https://caddyserver.com/docs/install), then run this again"
fi
"""


def systemd_files(name, p, every, port, args=(), domain=None):
    hardening = [
        "DynamicUser=yes", "NoNewPrivileges=yes", "ProtectSystem=strict", "ProtectHome=yes", "PrivateTmp=yes",
        "PrivateDevices=yes", "ProtectKernelTunables=yes", "ProtectKernelModules=yes", "ProtectKernelLogs=yes",
        "ProtectControlGroups=yes", "ProtectClock=yes", "ProtectHostname=yes", "RestrictNamespaces=yes",
        "RestrictRealtime=yes", "RestrictSUIDSGID=yes", "LockPersonality=yes", "MemoryDenyWriteExecute=yes",
        "SystemCallArchitectures=native", "SystemCallFilter=@system-service", "CapabilityBoundingSet=",
        "UMask=0077",
    ]
    why = []
    if p["net"] or p["listens"]:
        hardening.append("RestrictAddressFamilies=AF_INET AF_INET6 AF_UNIX")
        why.append("network: " + (", ".join(p["hosts"]) if p["hosts"] else "any host") if p["net"] else "network: listens only")
    else:
        hardening += ["PrivateNetwork=yes", "RestrictAddressFamilies=AF_UNIX"]
        why.append("no network (the program has no Net effect)")
    if not p["proc"]:
        hardening += ["NoExecPaths=/", f"ExecPaths=/opt/{name}"]
        why.append("runs no other programs (no Proc effect)")
    if p["writes"]:
        hardening += [f"StateDirectory={name}", f"WorkingDirectory=/var/lib/{name}"]
        extra = []
        for d in (p.get("write_dirs") or []):
            if d == "args":
                extra += [a for a in args if a.startswith("/")]
            elif d.startswith("/"):
                extra.append(d)
        if extra:
            hardening.append("ReadWritePaths=" + " ".join(f"-{d}" for d in extra))
            why.append(f"writes under /var/lib/{name} and " + ", ".join(extra))
        else:
            why.append(f"writes only under /var/lib/{name}")
    else:
        why.append("writes no files")
    if any(a.startswith(("/home/", "/root")) for a in args):
        hardening[hardening.index("ProtectHome=yes")] = "ProtectHome=read-only"
    env = []
    if port:
        env.append(f"Environment=PORT={port}")
    if domain:
        env.append("Environment=VOW_LISTEN_HOST=127.0.0.1")
        why.append(f"reached only through Caddy at https://{domain}")
    if p["db"] and not p["postgres"]:
        env.append(f"Environment=DB_PATH=/var/lib/{name}/{name}.db")
    if secrets_env(p, name):
        env.append(f"EnvironmentFile=/etc/{name}/secrets.env")
    if every:
        svc_kind = ["Type=oneshot"]
        wanted = ""
    else:
        svc_kind = ["Restart=on-failure", "RestartSec=2"]
        wanted = "\n[Install]\nWantedBy=multi-user.target\n"
    unit = (f"# {name}: written by vowc deploy from what main does; " + "; ".join(why) + "\n"
            f"[Unit]\nDescription={name} (Vow)\nAfter=network-online.target\nWants=network-online.target\n\n"
            f"[Service]\nExecStart=/opt/{name}/{name}{systemd_words(args)}\n" + "\n".join(svc_kind + env + hardening) + "\n" + wanted)
    files = {f"{name}.service": unit}
    if every:
        files[f"{name}.timer"] = (f"[Unit]\nDescription=run {name} on a schedule\n\n[Timer]\nOnCalendar={every[1]}\n"
                                  f"Persistent=true\nRandomizedDelaySec=30\n\n[Install]\nWantedBy=timers.target\n")
    units = f"{name}.service" + (f" {name}.timer" if every else "")
    start = f"{name}.timer" if every else f"{name}.service"
    files["install.sh"] = f"""#!/bin/sh
# installs {name} as a systemd {'timer' if every else 'service'}: sudo sh install.sh
set -eu
cd "$(dirname "$0")"
[ -x ./{name} ] || {{ echo "build it here first: vowc build ../../main.vow -o ./{name} --release"; exit 1; }}
install -d -m 755 /opt/{name}
install -m 755 ./{name} /opt/{name}/{name}
""" + (f"""install -d -m 700 /etc/{name}
if [ -f secrets.env ]; then install -m 600 secrets.env /etc/{name}/secrets.env
elif [ ! -f /etc/{name}/secrets.env ]; then echo "fill in secrets.env (from secrets.env.example) first"; exit 1; fi
""" if secrets_env(p, name) else "") + f"""install -m 644 {units} /etc/systemd/system/
systemctl daemon-reload
systemctl enable --now {start}
systemctl --no-pager status {start} | head -5
echo "logs: journalctl -u {name} -f"
""" + (caddy_install(name, domain) if domain else "")
    if domain:
        files[f"{name}.caddy"] = caddy_site(name, domain, port)
    return files


def cron_files(name, p, every, args=()):
    files = {"run.sh": f"""#!/bin/sh
# runs {name} once; skips if the last run is still going; appends its output to {name}.log
cd "$(dirname "$0")"
mkdir .lock 2>/dev/null || exit 0
trap 'rmdir .lock' EXIT
""" + ("set -a; [ -f secrets.env ] && . ./secrets.env; set +a\n" if secrets_env(p, name) else "") +
        f"./{name}{sh_words(args)} >> {name}.log 2>&1\n"}
    files["install.sh"] = f"""#!/bin/sh
# adds {name} to your crontab (once): sh install.sh
set -eu
here="$(cd "$(dirname "$0")" && pwd)"
[ -x "$here/{name}" ] || {{ echo "build first: vowc deploy cron main.vow --every ..."; exit 1; }}
line="{every[0]} \\"$here/run.sh\\""
( crontab -l 2>/dev/null | grep -vF "$here/run.sh" || true; echo "$line" ) | crontab -
echo "scheduled: $line"
"""
    return files


def container_files(name, p, port, src_name, args=()):
    pkgs = ["ca-certificates"] if (p["net"] or p["db"]) else []
    if p["net"]:
        pkgs.append("libcurl4")
    if p["db"]:
        pkgs += ["libsqlite3-0"] + (["libpq5"] if p["postgres"] else [])
    run_pkgs = (f"RUN apt-get update && apt-get install -y --no-install-recommends {' '.join(pkgs)} "
                f"&& rm -rf /var/lib/apt/lists/*\n") if pkgs else ""
    data = "/data" if p["writes"] else None
    flags = ["--read-only", "--cap-drop ALL", "--security-opt no-new-privileges", "--pids-limit 256"]
    if not p["net"] and not p["listens"]:
        flags.append("--network none")
    if port:
        flags.append(f"-p {port}:{port}")
    if data:
        flags.append(f"-v {name}-data:/data")
    if secrets_env(p, name):
        flags.append("--env-file deploy/container/secrets.env")
    env = []
    if port:
        env.append(f"PORT={port}")
    if p["db"] and not p["postgres"]:
        env.append(f"DB_PATH=/data/{name}.db")
    dockerfile = f"""# {name}: written by vowc deploy. Build from the project folder:
#   docker build -f deploy/container/Dockerfile -t {name} .
#   docker run {' '.join(flags)} {name}
FROM debian:bookworm-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends python3 gcc libc6-dev libsqlite3-dev git ca-certificates \\
    && rm -rf /var/lib/apt/lists/*
ARG VOW_REF={vow_ref()}
RUN git clone --depth 1 --branch "$VOW_REF" https://github.com/helloodokai/vow /opt/vow
WORKDIR /src
COPY . .
RUN sh /opt/vow/bin/vowc test {src_name} && sh /opt/vow/bin/vowc build {src_name} -o /src/app --release

FROM debian:bookworm-slim
{run_pkgs}COPY --from=build /src/app /usr/local/bin/{name}
""" + (f"RUN mkdir -p /data && chown 65532:65532 /data\nVOLUME /data\nWORKDIR /data\n" if data else "") + \
        (f"ENV {' '.join(env)}\n" if env else "") + (f"EXPOSE {port}\n" if port else "") + \
        f"USER 65532:65532\nENTRYPOINT [\"/usr/local/bin/{name}\"]\n" + \
        (f"CMD {json.dumps(list(args))}\n" if args else "")
    files = {"Dockerfile": dockerfile, "run.sh": f"#!/bin/sh\n# build and run {name} in a locked-down container\nset -eu\n"
             f"cd \"$(dirname \"$0\")/../..\"\ndocker build -f deploy/container/Dockerfile -t {name} .\n"
             f"exec docker run --rm {' '.join(flags)} {name} \"$@\"\n"}
    return files


BOOTSTRAP = '''// The Lambda runtime loop, written by vowc deploy: it takes each event from the Lambda Runtime API,
// runs the handler with the event in a file, and posts what the handler printed as the answer.
// A handler that exits with a non-zero code fails that one invocation; the loop keeps going.

fn base() -> str uses Env {
    return f"http://{env("AWS_LAMBDA_RUNTIME_API", "127.0.0.1:9001")}/2018-06-01/runtime";
}

// the error body Lambda expects
fn failure(why: str) -> str
  example failure("bad") == "{\\"errorMessage\\": \\"bad\\", \\"errorType\\": \\"HandlerFailed\\"}"
{
    return f"{{\\"errorMessage\\": {json_quote(why)}, \\"errorType\\": \\"HandlerFailed\\"}}";
}

fn next_event() -> HttpResponse uses Net("127.0.0.1"), Env timeout 3600 {
    return http_request("GET", f"{base()}/invocation/next", list(str), "");
}

fn answer(id: str, ok: bool, body: str) uses Net("127.0.0.1"), Env, Io timeout 10 {
    var path = f"{base()}/invocation/{id}/response";
    var headers = list(str);
    var out = body;
    if not ok {
        path = f"{base()}/invocation/{id}/error";
        headers = list_of(["Content-Type: application/json", "Lambda-Runtime-Function-Error-Type: HandlerFailed"]);
        out = failure(body);
    }
    let r = http_request("POST", path, headers, out);
    if not r.ok { log_error(f"answer not accepted id={id} status={r.status} error={r.error}"); }
}

fn main() uses Io, Env, Fs(write, "/tmp"), Proc, Net("127.0.0.1"), Clock {
    while true {
        arena {
            let ev = next_event();
            let id = http_header(ev.headers, "Lambda-Runtime-Aws-Request-Id");
            if ev.ok and id != "" {
                write_file("/tmp/event.json", ev.body);
                let handler = shell_quote(f"{env("LAMBDA_TASK_ROOT", "/var/task")}/handler");
                let out = run(f"{handler} /tmp/event.json 2>/tmp/handler.err");
                if last_status() == 0 { answer(id, true, out); }
                else { answer(id, false, f"exit {last_status()}: {try_read_file("/tmp/handler.err", "")}"); }
            } else {
                log_warn(f"no event status={ev.status} error={ev.error}");
                sleep_ms(1000);                    // the Runtime API is not answering: wait, then ask again
            }
        }
    }
}
'''


def lambda_files(name, p, src_name):
    dockerfile = f"""# {name} as an AWS Lambda container image, written by vowc deploy. Build from the project folder:
#   docker build --platform linux/arm64 -f deploy/lambda/Dockerfile -t {name} .
# Try it locally (the base image has the Lambda emulator):
#   docker run --rm -p 9000:8080 {'--env-file deploy/lambda/secrets.env ' if secrets_env(p, name) else ''}{name}
#   curl -d '{{"hello": "world"}}' http://localhost:9000/2015-03-31/functions/function/invocations
FROM public.ecr.aws/amazonlinux/amazonlinux:2023 AS build
RUN dnf install -y python3 gcc git sqlite-devel ca-certificates && dnf clean all
ARG VOW_REF={vow_ref()}
RUN git clone --depth 1 --branch "$VOW_REF" https://github.com/helloodokai/vow /opt/vow
WORKDIR /src
COPY . .
RUN sh /opt/vow/bin/vowc test {src_name} && sh /opt/vow/bin/vowc build {src_name} -o /out/handler --release \\
    && sh /opt/vow/bin/vowc test deploy/lambda/bootstrap.vow && sh /opt/vow/bin/vowc build deploy/lambda/bootstrap.vow -o /out/bootstrap --release
# the shared libraries the two programs need (curl, sqlite and theirs), minus the C library the base image has
RUN mkdir -p /out/lib && ldd /out/handler /out/bootstrap | awk '/=> \\// {{print $3}}' | sort -u \
    | grep -Ev '/(libc|libm|libdl|libpthread|librt|ld-linux[^/]*)\\.so' | xargs -r -I{{}} cp -L {{}} /out/lib/

FROM public.ecr.aws/lambda/provided:al2023
COPY --from=build /out/handler /var/task/handler
COPY --from=build /out/lib /var/task/lib
COPY --from=build /out/bootstrap /var/runtime/bootstrap
CMD ["handler"]
"""
    return {"Dockerfile": dockerfile, "bootstrap.vow": BOOTSTRAP}


# ---- the command

def deploy(argv):
    from .diag import Diags
    from .driver import front_end, report, CGen, compile_c
    prog_args = []
    if "--" in argv:
        k = argv.index("--")
        argv, prog_args = argv[:k], argv[k + 1:]
    args, every, name, out, domain, i = [], None, None, None, None, 0
    while i < len(argv):
        a = argv[i]
        if a in ("--every", "--name", "-o", "--port", "--domain") and i + 1 < len(argv):
            if a == "--every": every = argv[i + 1]
            elif a == "--name": name = argv[i + 1]
            elif a == "--domain": domain = argv[i + 1].lower()
            elif a == "-o": out = argv[i + 1]
            i += 2
            continue
        args.append(a)
        i += 1
    port_arg = next((argv[k + 1] for k in range(len(argv) - 1) if argv[k] == "--port"), None)
    if len(args) != 2 or args[0] not in KINDS:
        print(USAGE, file=sys.stderr)
        return 2
    kind, src = args
    d = Diags()
    ck = front_end([src], d)
    if ck and "main" not in ck.fns:
        d.err("E0201", (src, 1, 1), "no fn main to deploy")
        ck = None
    report(d, False)
    if ck is None:
        return 1
    p = profile(ck, [src])
    project = Path(src).resolve().parent
    name = name or re.sub(r"[^a-z0-9-]", "-", project.name.lower()).strip("-") or "app"
    if not re.fullmatch(r"[a-z0-9][a-z0-9-]{0,62}", name):
        print(f"--name {name}: use lower-case letters, digits and -", file=sys.stderr)
        return 2
    port = None
    if p["listens"]:
        port = port_arg or "8080"
        if not re.fullmatch(r"\d{2,5}", port) or not 1 <= int(port) <= 65535:
            print(f"--port {port}: a number from 1 to 65535", file=sys.stderr)
            return 2
    sched = None
    if kind == "cron" and not every:
        print("cron needs --every WHEN, e.g. --every 15m or --every \"daily 09:30\"", file=sys.stderr)
        return 2
    if every:
        if kind in ("container", "lambda"):
            print(f"--every is for systemd and cron; schedule a {kind} with your platform's scheduler "
                  "(e.g. EventBridge for Lambda)", file=sys.stderr)
            return 2
        sched, err = schedule(every, kind)
        if err:
            print(err, file=sys.stderr)
            return 2
    if kind == "lambda" and p["listens"]:
        print("a Lambda function answers events, it does not listen on a port: use container or systemd for a server",
              file=sys.stderr)
        return 2
    if domain:
        if kind != "systemd" or not p["listens"] or every:
            print("--domain puts Caddy (HTTPS) in front of a server deployed with systemd; for a container use your "
                  "platform's load balancer or a proxy beside it", file=sys.stderr)
            return 2
        if not re.fullmatch(r"(?=.{1,253}$)([a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?\.)+[a-z][a-z0-9-]{0,61}[a-z0-9]", domain):
            print(f"--domain {domain}: a host name like api.example.com", file=sys.stderr)
            return 2
    dest = Path(out) if out else project / "deploy" / kind
    src_name = os.path.relpath(Path(src).resolve(), project).replace(os.sep, "/")
    if kind == "systemd":
        files = systemd_files(name, p, sched, port, prog_args, domain)
    elif kind == "cron":
        files = cron_files(name, p, sched, prog_args)
    elif kind == "container":
        files = container_files(name, p, port, src_name, prog_args)
    else:
        if prog_args:
            print("a Lambda handler gets the event file as its argument; it takes no other arguments", file=sys.stderr)
            return 2
        files = lambda_files(name, p, src_name)
    env = secrets_env(p, name)
    if env:
        files["secrets.env.example"] = env
    dest.mkdir(parents=True, exist_ok=True)
    for fn, text in files.items():
        f = dest / fn
        f.write_text(text, encoding="utf-8", newline="\n")
        if fn.endswith(".sh"):
            f.chmod(0o755)
    if kind in ("container", "lambda"):
        ign = project / ".dockerignore"
        if not ign.exists():
            ign.write_text("deploy/*/secrets.env\n*.db\n.git\n", encoding="utf-8", newline="\n")
            files[".dockerignore (project folder)"] = ""
    built = None
    if kind == "cron" or (kind == "systemd" and platform.system() == "Linux"):
        csrc = CGen(ck, release=True).program()
        built = dest / name
        if not compile_c(csrc, str(built), release=True, links=ck.links):
            return 1
    print(f"{kind} for {name} in {os.path.relpath(dest)}:")
    for fn in sorted(files):
        print(f"  {fn}")
    if built:
        print(f"  {name} (built, --release)")
    said = []
    if p["net"]:
        said.append("network to " + (", ".join(p["hosts"]) if p["hosts"] else "any host"))
    elif not p["listens"]:
        said.append("no network")
    if p["listens"]:
        said.append(f"listens on 127.0.0.1:{port} behind Caddy for https://{domain}" if domain else f"listens on PORT={port}")
    said.append("writes files" if p["writes"] else "writes no files")
    if not p["proc"]:
        said.append("runs no other programs")
    if p["secrets"]:
        said.append("secrets " + ", ".join(p["secrets"]))
    if kind == "cron":
        print("what main may do (checked by the program itself; cron adds no OS sandbox): " + "; ".join(said))
    else:
        print("sandbox from main's effects: " + "; ".join(said))
    if prog_args:
        print(f"note: the arguments are copied as given ({' '.join(prog_args)}); use paths that exist where it will run")
    rel = os.path.relpath(dest)
    if env:
        print(f"next: copy {rel}/secrets.env.example to {rel}/secrets.env and fill it in, then")
    if kind == "systemd":
        if built:
            print(f"next: sudo sh {rel}/install.sh")
        else:
            import shlex
            again = " ".join(shlex.quote(a) for a in sys.argv[1:]) if sys.argv[1:2] == ["deploy"] else f"deploy systemd {src_name}"
            print(f"next: copy the project folder to the Linux server; in it run vowc build {src_name} -o deploy/systemd/{name} "
                  f"--release, then sudo sh deploy/systemd/install.sh")
    elif kind == "cron":
        print(f"next: sh {rel}/install.sh")
    elif kind == "container":
        print(f"next: sh {rel}/run.sh")
    else:
        print(f"next: from {os.path.relpath(project)}, docker build --platform linux/arm64 -f deploy/lambda/Dockerfile -t {name} . ; "
              f"push it to ECR and create the "
              f"function from the image (architecture arm64). The handler reads the event from the file arg(1) and prints "
              f"the answer; a non-zero exit fails the invocation.")
    return 0

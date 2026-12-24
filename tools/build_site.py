"""Build the docs site: docs/ from this checkout at the root (the newest version), and each release's docs/
under /vX.Y/ so older versions stay readable. versions.json lists them for the picker in site.js.
    python3 tools/build_site.py OUT_DIR"""
import io, json, re, shutil, subprocess, sys, tarfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def newest_version():
    m = re.search(r"^## v(\d+\.\d+)", (ROOT / "CHANGELOG.md").read_text(encoding="utf-8"), re.M)
    return f"v{m.group(1)}" if m else "dev"


def release_tags():
    """vX.Y and vX.Y.Z tags whose tree has docs/, newest first, one per minor version."""
    tags = subprocess.run(["git", "tag", "--list", "v*"], cwd=ROOT, capture_output=True, text=True).stdout.split()
    tags = [t for t in tags if re.fullmatch(r"v\d+\.\d+(\.\d+)?", t)]
    seen, out = set(), []
    for t in sorted(tags, key=lambda t: [int(x) for x in re.findall(r"\d+", t)], reverse=True):
        minor = ".".join(t.split(".")[:2])
        if minor in seen:
            continue
        if subprocess.run(["git", "cat-file", "-e", f"{t}:docs/index.html"], cwd=ROOT, capture_output=True).returncode == 0:
            seen.add(minor)
            out.append((minor, t))
    return out


def main(out):
    out = Path(out)
    shutil.rmtree(out, ignore_errors=True)
    shutil.copytree(ROOT / "docs", out)
    newest = newest_version()
    versions = [{"version": newest, "path": ""}]
    for minor, tag in release_tags():
        if minor == newest:
            continue
        tar = subprocess.run(["git", "archive", "--format=tar", tag, "docs"], cwd=ROOT, capture_output=True, check=True).stdout
        with tarfile.open(fileobj=io.BytesIO(tar)) as tf:
            for m in tf.getmembers():
                if not m.isfile() or ".." in Path(m.name).parts or not m.name.startswith("docs/"):
                    continue
                dest = out / minor / m.name[len("docs/"):]
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(tf.extractfile(m).read())
        versions.append({"version": minor, "path": f"{minor}/"})
    (out / "versions.json").write_text(json.dumps(versions, indent=1) + "\n", encoding="utf-8")
    print(f"site in {out}: {', '.join(v['version'] for v in versions)}")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "_site")

"""Fetches the pinned files of deps.lock.json into deps/<name>. A download whose SHA-256 differs is refused.
"python tools/fetch_deps.py nr" also fetches what Neural Rendering needs (NVIDIA's model, the port, our forwarder's source).

Subtitles (libass) are built from source by vcpkg: set VCPKG_ROOT (CI: the same, or VCPKG_INSTALLATION_ROOT).
FFmpeg's build server keeps daily builds for a limited time only: keep the zips in deps/dl.
"""
import hashlib, json, os, pathlib, shutil, subprocess, sys, urllib.parse, zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def download(url, out):
    """With curl, a part of Windows: Python can refuse a good site when Windows' store holds an old certificate of its issuer."""
    subprocess.run(["curl", "--fail", "--location", "--silent", "--show-error", "--proto", "=https", "--proto-redir", "=https",
                    "--connect-timeout", "30", "--speed-limit", "1000", "--speed-time", "60", "--retry", "3",
                    "--output", str(out), url], check=True)


def files(name, dep):
    for rel, digest in dep["files"].items():
        out = ROOT / "deps" / name / rel
        if not out.exists() or sha256(out) != digest:
            out.parent.mkdir(parents=True, exist_ok=True)
            part = out.with_suffix(".part")
            download(dep["url"] + rel, part)
            if sha256(part) != digest:
                sys.exit(f"{name}: {rel} has another SHA-256 than deps.lock.json: refused")
            part.replace(out)
    print(f"{name}: {dep['version']}")


def vcpkg(name, dep):
    """Built from source by vcpkg (manifest mode): the manifest's builtin-baseline pins every version and source hash.
    VCPKG_ROOT: a git clone of microsoft/vcpkg that has that commit. Its caches follow vcpkg's usual variables."""
    exe = shutil.which("vcpkg", path=os.environ.get("VCPKG_ROOT") or os.environ.get("VCPKG_INSTALLATION_ROOT"))
    if not exe:
        sys.exit(f"{name}: set VCPKG_ROOT to a clone of https://github.com/microsoft/vcpkg (bootstrap-vcpkg.bat)")
    manifest = ROOT / dep["vcpkg"]
    subprocess.run([exe, "install", f"--vcpkg-root={pathlib.Path(exe).parent}", f"--x-manifest-root={manifest}",
                    f"--x-install-root={ROOT / 'deps' / name}", f"--overlay-triplets={manifest / 'triplets'}",
                    f"--triplet={dep['triplet']}", f"--host-triplet={dep['triplet']}"], check=True)
    print(f"{name}: {dep['version']}")


def fetch(name, dep):
    if "vcpkg" in dep:
        return vcpkg(name, dep)
    if "files" in dep:
        return files(name, dep)
    target = ROOT / "deps" / name
    stamp = target / ".sha256"
    if stamp.exists() and stamp.read_text() == dep["sha256"]:
        print(f"{name}: already there")
        return
    path = ROOT / "deps/dl" / urllib.parse.unquote(dep["url"].rsplit("/", 1)[1])
    if not path.exists():
        path.parent.mkdir(parents=True, exist_ok=True)
        part = path.with_suffix(".part")
        download(dep["url"], part)
        part.replace(path)
    if sha256(path) != dep["sha256"]:
        sys.exit(f"{name}: {path} has another SHA-256 than deps.lock.json: refused")
    if target.exists():
        shutil.rmtree(target)
    with zipfile.ZipFile(path) as z:
        for info in z.infolist():
            rel = pathlib.PurePosixPath(info.filename).parts[dep["strip"]:]  # without the archive's top folder
            path_ = "/".join(rel) + "/"
            if info.is_dir() or not rel or ".." in rel or not any(path_.startswith(k + "/") for k in dep.get("keep", [rel[0]])):
                continue
            out = target.joinpath(*rel)
            out.parent.mkdir(parents=True, exist_ok=True)
            with z.open(info) as src, open(out, "wb") as dst:
                shutil.copyfileobj(src, dst)
    stamp.write_text(dep["sha256"])
    print(f"{name}: {dep['version']}")


for name, dep in json.loads((ROOT / "deps.lock.json").read_text()).items():
    if dep.get("optional") in (None, *sys.argv[1:]):
        fetch(name, dep)

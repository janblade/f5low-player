"""Puts the player into one zip that runs after unpacking.
   python tools/make_release.py <version, like 0.1.0> <output folder> <folder with Microsoft's x64 CRT DLLs>   (after build.ps1)
Only the files listed here go in. Never: NVIDIA's model, AMD's FSR files (get-fsr.cmd fetches those from AMD)."""
import hashlib, json, pathlib, shutil, subprocess, sys, zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"
version, out, crt = sys.argv[1], pathlib.Path(sys.argv[2]).resolve(), pathlib.Path(sys.argv[3])
if subprocess.check_output(["git", "-C", str(ROOT), "status", "--porcelain"], text=True).strip():
    sys.exit("uncommitted changes: the zip would not match its source")
folder = out / f"F5Low-Player-{version}"
if folder.exists():
    sys.exit(f"{folder} exists already")
if (ROOT / "deps/f5low-local").exists() or (BUILD / "f5low/f5low.dll").read_bytes() != (ROOT / "deps/f5low/f5low.dll").read_bytes():
    sys.exit("deps/f5low-local replaces parts of the pinned f5low kit (or did at the last build): not for a release")
folder.mkdir(parents=True)

libraries = [p.name for pattern in ("av*-*.dll", "sw*-*.dll") for p in BUILD.glob(pattern)]
for f in ["f5player.exe", "ass-9.dll", "fribidi-0.dll", *libraries]:
    shutil.copy2(BUILD / f, folder)
for f in ["msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll"]:
    shutil.copy2(crt / f, folder)
for d in ["ui", "sharpen", "ai", "licences"]:
    shutil.copytree(BUILD / d, folder / d)
(folder / "f5low").mkdir()
for f in ["f5low.dll", "libxess_fg.dll", "libxell.dll", "LICENSE", "XeSS_LICENSE.txt", "zstd_LICENSE.txt"]:
    shutil.copy2(BUILD / "f5low" / f, folder / "f5low")

deps = json.loads((ROOT / "deps.lock.json").read_text(encoding="utf-8"))
sources = "\n".join(["   FFmpeg " + deps["ffmpeg"]["version"] + ": https://github.com/FFmpeg/FFmpeg, built by https://github.com/BtbN/FFmpeg-Builds",
                     "   f5low " + deps["f5low"]["version"] + ": https://github.com/janblade/f5low-fg",
                     "   " + deps["subs"]["version"].split(" (")[0] + ": built by https://github.com/microsoft/vcpkg"])
text = (ROOT / "tools/release/README.txt").read_text(encoding="utf-8").replace("@SOURCES@", sources).replace("@VERSION@", version)
(folder / "README.txt").write_text(text, encoding="utf-8", newline="\r\n")

fsr = deps["fidelityfx"]
wanted = "\n".join(f"    '{k.split('/')[-1]}' = '{v}'" for k, v in fsr["files"].items() if k.endswith(".dll"))
script = (ROOT / "tools/tester-kit/get-fsr.ps1").read_text(encoding="utf-8")
beside = "Split-Path -Parent $MyInvocation.MyCommand.Path"
in_kit = f"Join-Path ({beside}) 'player'"
assert in_kit in script
script = script.replace(in_kit, beside).replace("@URL@", fsr["url"]).replace("@FILES@", wanted)  # here the player is beside it
(folder / "get-fsr.ps1").write_text(script, encoding="utf-8", newline="\r\n")
(folder / "get-fsr.cmd").write_text((ROOT / "tools/release/get-fsr.cmd").read_text(encoding="utf-8"), encoding="utf-8", newline="\r\n")

target = out / f"F5Low-Player-{version}-portable.zip"
with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for p in sorted(folder.rglob("*")):
        if p.is_file():
            assert not any(w in p.name.lower() for w in ("nvngx", "fidelityfx_loader", "fidelityfx_frame")), p
            z.write(p, p.relative_to(out))
print(target, target.stat().st_size, hashlib.sha256(target.read_bytes()).hexdigest())

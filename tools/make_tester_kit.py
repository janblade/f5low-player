"""Puts the kit for testers with other graphics cards into one zip.
   python tools/make_tester_kit.py <output folder> <folder with Microsoft's x64 CRT DLLs>     (after build.ps1)
Never in it: Neural Rendering (NVIDIA's model), AMD's files, anything not listed here."""
import hashlib, json, pathlib, shutil, subprocess, sys, zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD, SOURCE = ROOT / "build", ROOT / "tools/tester-kit"
out, crt = pathlib.Path(sys.argv[1]).resolve(), pathlib.Path(sys.argv[2])
commit = subprocess.check_output(["git", "-C", str(ROOT), "rev-parse", "--short=8", "HEAD"], text=True).strip()
if subprocess.check_output(["git", "-C", str(ROOT), "status", "--porcelain"], text=True).strip():
    sys.exit("uncommitted changes: the kit would not match its commit")
name = f"F5LowPlayer-tester-kit-{commit}"
kit = out / name
if kit.exists():
    sys.exit(f"{kit} exists already")
player = kit / "player"
player.mkdir(parents=True)
for f in ["f5player.exe", "f5bench.exe", "ass-9.dll", "fribidi-0.dll", *[p.name for p in BUILD.glob("av*-*.dll")],
          *[p.name for p in BUILD.glob("sw*-*.dll")]]:
    shutil.copy2(BUILD / f, player)
for f in ["msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll"]:
    shutil.copy2(crt / f, player)
for d in ["ui", "sharpen", "ai", "licences"]:
    shutil.copytree(BUILD / d, player / d)
(player / "f5low").mkdir()
for f in ["f5low.dll", "libxess_fg.dll", "libxell.dll", "LICENSE", "XeSS_LICENSE.txt", "zstd_LICENSE.txt"]:
    shutil.copy2(BUILD / "f5low" / f, player / "f5low")
for f in ["test.cmd", "test.ps1", "get-fsr.cmd", "README.txt"]:
    shutil.copy2(SOURCE / f, kit)
fsr = json.loads((ROOT / "deps.lock.json").read_text(encoding="utf-8"))
fsr = fsr.get("deps", fsr)["fidelityfx"]
files = "\r\n".join(f"    '{k.split('/')[-1]}' = '{v}'" for k, v in fsr["files"].items() if k.endswith(".dll"))
script = (SOURCE / "get-fsr.ps1").read_bytes().decode().replace("@URL@", fsr["url"]).replace("@FILES@", files)
(kit / "get-fsr.ps1").write_bytes(script.encode())
target = out / (name + ".zip")
with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for p in sorted(kit.rglob("*")):
        if p.is_file():
            assert not any(w in p.name.lower() for w in ("nvngx", "fidelityfx_loader", "fidelityfx_frame")), p
            z.write(p, p.relative_to(out))
            print(p.relative_to(kit), p.stat().st_size)
print(target, target.stat().st_size, hashlib.sha256(target.read_bytes()).hexdigest())

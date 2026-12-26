"""Copies Optical F5Low from an OptiScaler-F5 checkout into third_party/optiscaler, unchanged, and records the commit.

  python tools/sync_motion.py <OptiScaler-NR checkout> <commit or branch>
  python tools/sync_motion.py --check      the copied files still are the recorded ones
Never edit the copies: change them in OptiScaler-F5 and sync again.
"""
import hashlib, json, pathlib, subprocess, sys

DEST = pathlib.Path(__file__).resolve().parent.parent / "third_party/optiscaler"
SOURCE = DEST / "SOURCE.json"
FILES = [f"motion/{f}" for f in (
    "OpticalFlow_Dx12.cpp", "OpticalFlow_Dx12.h", "OpticalFlow_Hlsl.h", "SceneCut_Dx12.cpp", "SceneCut_Dx12.h",
    "SceneCut_Hlsl.h", "TrustMask_Dx12.cpp", "TrustMask_Dx12.h", "TrustMask_Hlsl.h", "Luma_Hlsl.h",
    "CameraModel_Hlsl.h", "CameraFusion_Hlsl.h", "FlowDebug_Hlsl.h", "MotionProfiles.h")]
FILES += ["native/F5LowShaderBytecode.h", "native/FlowDebugViews.h"]


def digest(data):
    return hashlib.sha256(data).hexdigest()


def check():
    recorded = json.loads(SOURCE.read_text())["files"]
    bad = [f for f, h in recorded.items() if not (DEST / f).exists() or digest((DEST / f).read_bytes()) != h]
    if bad or set(recorded) != set(FILES):
        sys.exit(f"differs from the recorded commit: {bad or 'file list'}")
    print(f"{len(recorded)} files match {json.loads(SOURCE.read_text())['commit'][:9]}")


def main():
    if sys.argv[1:] == ["--check"]:
        return check()
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    git = ["git", "-C", sys.argv[1]]
    commit = subprocess.run([*git, "rev-parse", "--verify", sys.argv[2] + "^{commit}"], check=True, capture_output=True, text=True).stdout.strip()
    hashes = {}
    for f in FILES:
        data = subprocess.run([*git, "show", f"{commit}:OptiScaler/{f}"], check=True, capture_output=True).stdout
        (DEST / f).parent.mkdir(parents=True, exist_ok=True)
        (DEST / f).write_bytes(data)
        hashes[f] = digest(data)
    SOURCE.write_text(json.dumps({"repo": "https://github.com/janblade/OptiScaler-F5-DLSSNR-Multipass", "commit": commit, "files": hashes}, indent=1) + "\n", newline="\n")
    check()


main()

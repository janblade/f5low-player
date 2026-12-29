"""The tests that need no graphics card, internet or window: about a minute. Build first."""
import os
import pathlib
import subprocess
import sys

build = pathlib.Path(os.environ.get("F5P_BUILD") or pathlib.Path(__file__).resolve().parent.parent / "build")
running = {name: subprocess.Popen([str(build / f"{name}.exe")], cwd=build, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
           for name in ("core_test", "player_test", "source_test", "youtube_test", "pictures_test", "twitch_test", "crunchyroll_test")}
failed = []
for name, run in running.items():
    try:
        said = run.communicate(timeout=300)[0]
    except subprocess.TimeoutExpired:
        run.kill()
        said = run.communicate()[0] + "\n(took too long)"
    print(f"{name}: {'ok' if run.returncode == 0 else 'FAILED'}")
    if run.returncode:
        failed.append(name)
        print(said[-3000:])
sys.exit(1 if failed else 0)

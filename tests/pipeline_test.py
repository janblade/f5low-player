"""Makes the clips and runs tests/pipeline_test.cpp on them. Windowless; the sound device is used, muted. The link runs
play them from a server on 127.0.0.1 (stream_server.py); nothing goes to the internet.
   python tests/pipeline_test.py <ffmpeg.exe> <work folder> [run names...]   (from the repository, after build.ps1)"""
import os
import shutil
import subprocess
import sys
from pathlib import Path

sys.dont_write_bytecode = True
from stream_server import Handler, Server

ROOT = Path(__file__).resolve().parents[1]
FFMPEG, WORK = sys.argv[1], Path(sys.argv[2]).resolve()
CLIPS = WORK / "clips"
CLIPS.mkdir(parents=True, exist_ok=True)
(WORK / "empty").mkdir(exist_ok=True)


def ffmpeg(*args):
    subprocess.run([FFMPEG, "-v", "error", "-y", *map(str, args)], check=True)


def numbered(name, fps, seconds, size="640x360", extra=(), sound=True, vf="", offset=0):
    """testsrc2 with the picture number as 16 black / white blocks along the top (40 of 640 pixels each)."""
    out = CLIPS / name
    if out.exists():
        return out
    w, h = map(int, size.split("x"))
    bars = (f"geq=lum='if(lt(Y,{40 * h // 360}),16+219*mod(floor(N/pow(2,floor(X*16/W))),2),lum(X,Y))':"
            f"cb='if(lt(Y,{20 * h // 360}),128,cb(X,Y))':cr='if(lt(Y,{20 * h // 360}),128,cr(X,Y))'")
    args = ["-f", "lavfi", "-i", f"testsrc2=size={w}x{h}:rate={fps}:duration={seconds}"]
    if sound:
        args += ["-f", "lavfi", "-i", f"sine=frequency=440:sample_rate=48000:duration={seconds}", "-c:a", "aac"]
    args += ["-vf", bars + vf, "-c:v", "libx264", "-preset", "veryfast", "-crf", "16", "-g", "150", "-pix_fmt", "yuv420p"]
    ffmpeg(*args, *extra, out)
    return out


def link_video(name, seconds):
    """A link's video stream: numbered, 30 fps, 4 Mbit/s all along, so that a place in the file is a place in time."""
    return numbered(name, 30, seconds, sound=False, extra=["-g", "60", "-crf", "-1", "-b:v", "4M", "-minrate", "4M", "-maxrate", "4M",
                                                           "-bufsize", "1M", "-x264-params", "nal-hrd=cbr", "-movflags", "+faststart"])


def link_sound(name, seconds, *codec):
    if not (CLIPS / name).exists():
        ffmpeg("-f", "lavfi", "-i", f"sine=frequency=440:sample_rate=48000:duration={seconds}", *(codec or ["-c:a", "aac"]),
               *(["-movflags", "+faststart"] if name.endswith("m4a") else []), CLIPS / name)


def make_link():
    for seconds in (20, 40, 60):
        link_video(f"link_v{seconds}.mp4", seconds)
    for seconds in (12, 20, 26, 40, 60):
        link_sound(f"link_s{seconds}.m4a", seconds)
    # what YouTube mostly gives: VP9 or AV1 and Opus in WebM
    # no sound from 1 s to 8 s: far more than the ring holds
    link_sound("link_hole.m4a", 20, "-af", "aselect='lt(t,1)+gte(t,8)'", "-c:a", "aac")
    link_sound("link_s20.webm", 20, "-c:a", "libopus")
    if not (CLIPS / "link_v20.webm").exists():
        ffmpeg("-i", CLIPS / "link_v20.mp4", "-c:v", "libvpx-vp9", "-b:v", "1M", "-deadline", "realtime", "-cpu-used", "8", "-g", "60",
               CLIPS / "link_v20.webm")
    # pieces of a live stream: a0.. the programme, b0.. an advertisement with another size and clock
    for letter, seconds, size, start in (("a", 20, "640x360", 54936), ("b", 6, "1280x720", 60)):
        if not (CLIPS / f"{letter}0.ts").exists():
            whole = numbered(f"piece_{letter}.mkv", 30, seconds, size=size, extra=["-g", "60", "-sc_threshold", "0"])
            ffmpeg("-i", whole, "-c", "copy", "-output_ts_offset", start, "-f", "segment", "-segment_time", 2, "-segment_format", "mpegts",
                   CLIPS / f"{letter}%d.ts")
    if not (CLIPS / "odd.m3u8").exists():  # a playlist with encrypted pieces, whose names say nothing
        (CLIPS / "odd.key").write_bytes(bytes(range(16)))
        (WORK / "odd.txt").write_text("odd.key\n" + (CLIPS / "odd.key").as_posix() + "\n")
        ffmpeg("-i", CLIPS / "link_v20.mp4", "-c", "copy", "-hls_time", 4, "-hls_segment_type", "mpegts", "-hls_list_size", 0, "-hls_key_info_file", WORK / "odd.txt",
               "-hls_segment_filename", CLIPS / "odd%d", CLIPS / "odd.m3u8")
    openssl = shutil.which("openssl")
    if openssl and not (WORK / "cert.pem").exists():
        (WORK / "cert.cnf").write_text("[req]\ndistinguished_name=d\nx509_extensions=e\nprompt=no\n[d]\nCN=127.0.0.1\n"
                                       "[e]\nsubjectAltName=IP:127.0.0.1\n")
        subprocess.run([openssl, "req", "-x509", "-config", str(WORK / "cert.cnf"), "-newkey", "rsa:2048", "-nodes", "-keyout",
                        str(WORK / "key.pem"), "-out", str(WORK / "cert.pem"), "-days", "3650"], capture_output=True, check=True)


def make():
    make_link()
    for fps in (24, 25, 30, 50):
        numbered(f"n{fps}.mkv", fps, 30 if fps == 30 else 14)
    numbered("six.mkv", 30, 6)
    for name, content in (("text.mkv", b"this is not a video\n" * 100), ("empty.mkv", b"")):
        (CLIPS / name).write_bytes(content)
    whole = (CLIPS / "six.mkv").read_bytes()
    (CLIPS / "truncated.mkv").write_bytes(whole[: len(whole) // 2])
    numbered("silent.mkv", 30, 2, sound=False)
    if not (CLIPS / "one.mkv").exists():
        ffmpeg("-f", "lavfi", "-i", "testsrc2=size=640x360:rate=30", "-frames:v", "1", "-c:v", "libx264", "-pix_fmt", "yuv420p", CLIPS / "one.mkv")
    if not (CLIPS / "sound.m4a").exists():
        ffmpeg("-f", "lavfi", "-i", "sine=frequency=440:sample_rate=48000:duration=2", "-c:a", "aac", CLIPS / "sound.m4a")
    # codecs nobody knows: the picture's (the file fails), the sound's (it plays on in silence)
    (CLIPS / "nocodec.mkv").write_bytes(whole.replace(b"V_MPEG4/ISO/AVC", b"V_XXXXX/ISO/AVC"))
    (CLIPS / "nosound.mkv").write_bytes(whole.replace(b"A_AAC", b"A_XXX"))
    numbered("wide.mkv", 30, 2, vf=",setsar=100")
    if not (CLIPS / "broad2.mkv").exists():  # wider than Neural Rendering takes
        ffmpeg("-f", "lavfi", "-i", "testsrc2=size=8200x256:rate=30:duration=20", "-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt", "yuv420p",
               CLIPS / "broad2.mkv")
    numbered("tiny.mkv", 30, 6, size="48x48")
    numbered("vfr.mkv", 30, 4, vf=",select='if(lt(n,60),1,not(mod(n,3)))'", extra=["-fps_mode", "vfr"])
    numbered("offset.ts", 30, 2, extra=["-output_ts_offset", "1000"])
    numbered("odd.mkv", 30, 2, extra=["-vf", "scale=641:361", "-pix_fmt", "yuv444p"])
    numbered("tenbit.mkv", 30, 2, extra=["-pix_fmt", "yuv420p10le"])
    numbered("pq.mkv", 30, 2, extra=["-pix_fmt", "yuv420p10le", "-color_primaries", "bt2020", "-color_trc", "smpte2084", "-colorspace", "bt2020nc"])
    a = numbered("a.ts", 30, 2, sound=False)
    b = numbered("b.ts", 30, 2, size="480x270", sound=False, extra=["-output_ts_offset", "2"])
    (CLIPS / "sizes.ts").write_bytes(a.read_bytes() + b.read_bytes())
    again = numbered("again.ts", 30, 2, sound=False)
    (CLIPS / "backwards.ts").write_bytes(a.read_bytes() + again.read_bytes())
    # timestamps that jump ahead: one picture's only, and everything from there on
    first = numbered("first.ts", 30, 2)
    one = numbered("lone.ts", 30, "0.033", sound=False, extra=["-output_ts_offset", "1000"])
    rest = numbered("rest.ts", 30, 2, extra=["-output_ts_offset", "2.05"])
    (CLIPS / "spike.ts").write_bytes(first.read_bytes() + one.read_bytes() + rest.read_bytes())
    far = numbered("far.ts", 30, 2, extra=["-output_ts_offset", "1000"])
    (CLIPS / "forward.ts").write_bytes(first.read_bytes() + far.read_bytes())
    # no sound from 1 s to 16 s
    numbered("hole.mkv", 30, 18, extra=["-af", "aselect='lt(t,1)+gte(t,16)'"])
    if not (CLIPS / "cut.mkv").exists():
        ffmpeg("-f", "lavfi", "-i", "testsrc2=size=640x360:rate=30:duration=2", "-f", "lavfi", "-i", "mandelbrot=size=640x360:rate=30",
               "-filter_complex", "[1]trim=duration=2,setpts=PTS-STARTPTS[b];[0][b]concat=n=2:v=1[v]", "-map", "[v]", "-c:v", "libx264",
               "-pix_fmt", "yuv420p", CLIPS / "cut.mkv")
    # a cut between two pictures with the same brightness everywhere on average, and flashes, which are no cuts
    shot = lambda seed: f"color=gray:size=640x360:rate=30:duration=2,format=gray,noise=alls=100:all_seed={seed},gblur=6,eq=contrast=9"
    if not (CLIPS / "alike.mkv").exists():
        ffmpeg("-f", "lavfi", "-i", shot(1), "-f", "lavfi", "-i", shot(2), "-filter_complex", "[0][1]concat=n=2:v=1[v]", "-map", "[v]",
               "-c:v", "libx264", "-pix_fmt", "yuv420p", CLIPS / "alike.mkv")
    if not (CLIPS / "flash.mkv").exists():
        ffmpeg("-f", "lavfi", "-i", "mandelbrot=size=640x360:rate=30:start_scale=0.4:end_scale=0.3", "-t", 3, "-vf",
               "eq=brightness='if(eq(mod(n,20),10),0.4,0)':eval=frame", "-c:v", "libx264", "-pix_fmt", "yuv420p", CLIPS / "flash.mkv")


def runs(player):
    exe = [str(player / "pipeline_test.exe")]
    c = lambda n: str(CLIPS / n)
    r = {f"play{fps}": [*exe, "play", player, c(f"n{fps}.mkv"), fps, 6, 8] for fps in (24, 25, 30, 50)}
    r["playfsr"] = [*exe, "play", player, c("n30.mkv"), 30, 2, 6, 2]
    r["playoff"] = [*exe, "play", player, c("n30.mkv"), 30, 1, 5]
    r["seek"] = [*exe, "seek", player, c("n30.mkv"), 30]
    r["control"] = [*exe, "control", player, c("six.mkv"), c("n30.mkv")]
    r["files"] = [*exe, "files", player, CLIPS]
    r["churn"] = [*exe, "churn", player, c("six.mkv")]
    r["churnfsr"] = [*exe, "churn", player, c("six.mkv"), 2, 2]
    if (player / "f5low/libxell.dll").exists():
        r["playintel"] = [*exe, "play", player, c("n24.mkv"), 24, 6, 6, 1]
        r["fewintel"] = [*exe, "few", player, c("n24.mkv")]
        r["playintel30"] = [*exe, "play", player, c("n30.mkv"), 30, 5, 6, 1]
        r["churnintel"] = [*exe, "churn", player, c("six.mkv"), 6, 1]
    r["larger"] = [*exe, "larger", player, c("n30.mkv"), c("pq.mkv")]
    r["bad"] = [*exe, "bad", player, c("six.mkv"), WORK / "empty"]
    r["edge"] = [*exe, "edge", player, CLIPS]
    r["split"] = [*exe, "split", player, CLIPS]
    r["demux"] = [*exe, "demux", player, plain.url, secure.url if secure else "-"] # the network alone: no GPU
    for part in ("play", "stall", "lost", "seek", "sound", "open", "idle", "live"):
        r[f"link{part}"] = [*exe, f"link{part}", player, plain.url, secure.url if secure else "-"]
    return r


make()
plain = Server(CLIPS)
secure = Server(CLIPS, (WORK / "cert.pem", WORK / "key.pem")) if (WORK / "cert.pem").exists() else None
player = Path(os.environ.get("F5P_BUILD", ROOT / "build"))
failed = []
for name, command in runs(player).items():
    if len(sys.argv) > 3 and name not in sys.argv[3:]:
        continue
    print(f"== {name}", flush=True)
    try:
        Handler.seen.update(requests=0, idle=0, moved=0, agents=set())
        run = subprocess.run(list(map(str, command)), timeout=95, stderr=subprocess.PIPE, text=True, errors="replace")
        print(run.stderr, end="")
        wrong = run.returncode != 0
        if name.startswith("link") or name == "demux":
            seen = Handler.seen
            print(f"  server: {seen['requests']} requests ({seen['moved']} sent on), {seen['idle']} closed as idle, "
                  f"agents {sorted(map(str, seen['agents']))}")
            if "://" in run.stderr or "127.0.0.1" in run.stderr or "localhost" in run.stderr:
                print("FAIL an address reached stderr")
                wrong = True
            if seen["agents"] != {"f5test/1.0"} or (name == "linkidle" and not seen["idle"]):
                print("FAIL what the server saw")
                wrong = True
        if wrong:
            failed.append(name)
    except subprocess.TimeoutExpired:
        failed.append(name + " (timed out)")
print("FAILED: " + ", ".join(failed) if failed else "all ok")
sys.exit(1 if failed else 0)

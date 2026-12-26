"""What must not get into this public repository: programs, videos, big files, keys, private paths, changed copies.
python tools/check_repo.py            every tracked file (GitHub runs this)
python tools/check_repo.py --staged   what the next commit holds (the pre-commit hook)
python tools/check_repo.py --test     does it still find what it should?"""
import hashlib
import json
import re
import subprocess
import sys

PROGRAMS = {"dll", "exe", "lib", "pdb", "obj", "sys", "msi", "zip", "7z", "rar", "nvn", "onnx", "bin", "rgba", "y4m",
            "mkv", "mp4", "webm", "mov", "avi", "m4a", "mp3", "wav", "ass", "srt", "pem", "key", "pfx", "p12", "env"}
BIG = 1_000_000
ALLOWED_BIG = {"third_party/optiscaler/native/F5LowShaderBytecode.h": 4_000_000, "docs/images/banner.gif": 6_000_000}
PRIVATE = [
    ("a GitHub token", rb"gh[pousr]_[A-Za-z0-9]{30,}|github_pat_[A-Za-z0-9_]{40,}"),
    ("an API key", rb"sk-(?:ant-|proj-)?[A-Za-z0-9_-]{24,}|AIza[0-9A-Za-z_-]{35}|AKIA[0-9A-Z]{16}|xox[abprs]-[0-9A-Za-z-]{20,}"),
    ("a private key", rb"-----BEGIN [A-Z ]*PRIVATE KEY-----"),
    ("a password", rb"(?i)\b(?:password|passwd|secret|api_?key|token)\b\s*[:=]\s*[\"'][^\"'\s]{12,}[\"']"),
    ("somebody's folder", rb"(?i)[A-Z]:[\\/]{1,2}Users[\\/]{1,2}(?!Public|<|%|you\b|name\b)[A-Za-z0-9]"),
    ("somebody's e-mail address", rb"(?i)(?<![a-z0-9._%+-])[a-z0-9._%+-]{1,64}@(?:gmail|outlook|hotmail|yahoo|icloud|proton|live)\.[a-z]{2,}"),
    ("a stream address", rb"https://[a-z0-9.-]+\.googlevideo\.com/videoplayback\?[^\s\"']{80,}"),
]


def git(*args):
    return subprocess.run(["git", *args], capture_output=True, check=True).stdout


def problems(name, data):
    ending = name.rsplit("/", 1)[-1].rsplit(".", 1)[-1].lower()
    if ending in PROGRAMS:
        yield f"a .{ending} file does not belong here"
    if len(data) > ALLOWED_BIG.get(name, BIG):
        yield f"{len(data) // 1000} KB is too big"
        return
    if data[:2] == b"MZ":
        yield "this is a Windows program"
    if name != "tools/check_repo.py":
        for what, pattern in PRIVATE:
            if found := re.search(pattern, data):
                yield f"line {data[:found.start()].count(10) + 1} looks like {what}"  # not printed: it may be real


def test():
    wrong = 0
    token = b"ghp" + b"_" + b"a" * 36
    for name, data, count in (("a.cpp", b"int main() {}", 0), ("a.dll", b"x", 1), ("a.txt", b"MZ\x90", 1), ("a.txt", token, 1),
                              ("a.txt", b"x" * (BIG + 1), 1), ("a.txt", b"C:" + b"\\Users\\somebody\\x", 1),
                              ("a.txt", b"C:/Users/Public/x", 0), ("a.py", b"password = " + b"'correct-horse-battery'", 1),
                              ("a.txt", b"some.one" + b"@gmail.com", 1), ("a.txt", b"1+x@users.noreply.github.com", 0)):
        got = list(problems(name, data))
        if len(got) != count:
            wrong += 1
            print("FAIL", name, data[:40], got)
    print("check_repo:", "FAILED" if wrong else "ok")
    return wrong


def main():
    if "--test" in sys.argv:
        return test()
    staged = "--staged" in sys.argv
    listed = git("diff", "--cached", "--name-only", "--diff-filter=ACMR", "-z") if staged else git("ls-files", "-z")
    wrong = 0
    for name in filter(None, listed.decode().split("\0")):
        for problem in problems(name, git("show", ":" + name)):
            wrong += 1
            print(f"{name}: {problem}", file=sys.stderr)
    # the copied sources are the ones their list names
    copies = json.loads(git("show", ":third_party/optiscaler/SOURCE.json"))["files"]
    for name, digest in copies.items():
        if hashlib.sha256(git("show", ":third_party/optiscaler/" + name).replace(b"\r\n", b"\n")).hexdigest() != digest and \
                hashlib.sha256(git("show", ":third_party/optiscaler/" + name)).hexdigest() != digest:
            wrong += 1
            print(f"third_party/optiscaler/{name}: not the copy it was (tools/sync_motion.py updates it)", file=sys.stderr)
    if wrong:
        print(f"\nStopped: {wrong} thing(s) that must not be in a public repository.", file=sys.stderr)
    return wrong


sys.exit(1 if main() else 0)

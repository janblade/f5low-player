"""A small server on 127.0.0.1 that misbehaves as a link's address asks, for tests/pipeline_test.py.
   /<any tag>/<file of the folder>?<what>=<value>&...      (the tag keeps the "once" of one run from the next)
   stall=AT:S  once, before the byte at AT (a fraction of the file): nothing for S seconds
   cut=AT      once, the connection is closed at AT
   forbid=AT   nothing from AT on: the answer ends there, later requests for it get 403 (0: at once)
   needs=1     403 without the Referer and the Cookie of the test
   status=N    every request gets this status
   move=AT     a request that begins at AT or later is sent on (302) to to=<server>, else to this one
   dead=AT     from AT on nothing is ever sent
   idle=S      a connection whose reader takes nothing for S seconds is closed
   rate=N      N bytes a second
   Playlists, made here of 2 s pieces in the folder:  /<tag>/<piece>-<piece>-....m3u8  (a change of the first letter: a break)
   live=N      N pieces are there at the first request, one more every 2 s, the newest 6 listed; else all, a recording
   gone=N      N pieces long; then the playlist gets 404 instead of an end mark
   aes=1       the playlist is the folder's odd.m3u8, made by ffmpeg: encrypted pieces with odd names and their key. It
               sets a cookie, without which, and the test's own, the pieces and the key get 403
   away=N      piece N is said to be on another server; key=1: the pieces are said to be encrypted, by a key in a local file"""
import socket
import ssl
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

CHUNK = 1 << 14


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    done = set()  # what has happened once
    seen = {"requests": 0, "idle": 0, "moved": 0, "agents": set()}
    lock = threading.Lock()
    began = {}  # when a live playlist was first asked for

    def log_message(self, *args):
        pass

    def once(self, what):
        with self.lock:
            first = (self.path, what) not in self.done
            self.done.add((self.path, what))
        return first

    def refuse(self, status):
        self.send_response(status)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def playlist(self, pieces, how):
        first, last, end = 0, len(pieces), True
        if "live" in how:
            since = time.time() - self.began.setdefault(self.path, time.time())
            there = int(how["live"]) + int(since / 2)
            if "gone" in how and there > int(how["gone"]):
                return self.refuse(404)
            last = min(last, there)
            first, end = max(0, last - 6), there > len(pieces)
        lines = ["#EXTM3U", "#EXT-X-VERSION:3", "#EXT-X-TARGETDURATION:2", f"#EXT-X-MEDIA-SEQUENCE:{first}"]
        if "key" in how:
            lines.append('#EXT-X-KEY:METHOD=AES-128,URI="file:///C:/Windows/win.ini"')
        for k in range(first, last):
            if k and pieces[k][0] != pieces[k - 1][0]:
                lines.append("#EXT-X-DISCONTINUITY")
            lines += ["#EXTINF:2.0,", "http://localhost:1/x.ts" if how.get("away") == str(k) else f"{pieces[k]}.ts"]
        body = ("\n".join(lines + ["#EXT-X-ENDLIST"] * end) + "\n").encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/vnd.apple.mpegurl")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        self.seen["requests"] += 1
        self.seen["agents"].add(self.headers.get("User-Agent"))
        url = urlsplit(self.path)
        how = {k: v[0] for k, v in parse_qs(url.query).items()}
        if url.path.endswith(".m3u8") and "aes" not in how:
            return self.playlist(Path(url.path).stem.split("-"), how)
        file = self.server.folder / Path(url.path).name
        if not file.is_file():
            return self.refuse(404)
        if "needs" in how and (self.headers.get("Referer") != "https://video.example.org/" or self.headers.get("Cookie") != "a=1"):
            return self.refuse(403)
        odd = file.name.startswith("odd") and file.suffix != ".m3u8"
        if odd and self.headers.get("Cookie") not in ("a=1; srv=9", "srv=9; a=1"):
            return self.refuse(403)
        if "status" in how:
            return self.refuse(int(how["status"]))
        size = file.stat().st_size
        begin, end = 0, size - 1
        asked = self.headers.get("Range", "")
        if asked.startswith("bytes="):
            a, _, b = asked[6:].partition("-")
            begin, end = int(a), min(int(b), size - 1) if b else size - 1
        if "move" in how and begin >= int(float(how["move"]) * size):
            rest = "&".join(q for q in url.query.split("&") if q.split("=")[0] not in ("move", "to"))
            self.seen["moved"] += 1
            self.send_response(302)
            self.send_header("Location", f"{how.get('to', self.server.url)}{url.path}?{rest}")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        limit = int(float(how["forbid"]) * size) if "forbid" in how else size
        if begin >= limit:
            return self.refuse(403)
        if begin > end:
            return self.refuse(416)
        self.send_response(206 if asked else 200)
        self.send_header("Content-Length", str(end - begin + 1))
        if asked:
            self.send_header("Content-Range", f"bytes {begin}-{end}/{size}")
        self.send_header("Accept-Ranges", "bytes")
        if "aes" in how:
            self.send_header("Set-Cookie", "srv=9; Path=/")
        self.end_headers()
        if "idle" in how:  # little room in between, so that a reader that stops is noticed
            self.connection.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 1 << 16)
            self.connection.settimeout(float(how["idle"]))
        stall = how.get("stall", "").split(":")
        stall_at = int(float(stall[0]) * size) if stall[0] else -1
        cut_at = int(float(how["cut"]) * size) if "cut" in how else -1
        dead_at = int(float(how["dead"]) * size) if "dead" in how else size
        rate = float(how.get("rate", 0))
        try:
            with open(file, "rb") as f:
                f.seek(begin)
                at = begin
                while at <= end:
                    if at >= dead_at:
                        self.wfile.flush()
                        time.sleep(120)
                        break
                    n = min(CHUNK, end + 1 - at, limit - at)
                    if at < dead_at:
                        n = min(n, dead_at - at)
                    for mark in (stall_at, cut_at):
                        if at < mark < at + n:
                            n = mark - at
                    if n <= 0 or (at == cut_at and self.once("cut")):
                        self.close_connection = True
                        return
                    if at == stall_at and self.once("stall"):
                        self.wfile.flush()
                        time.sleep(float(stall[1]))
                    self.wfile.write(f.read(n))
                    at += n
                    if rate:
                        time.sleep(n / rate)
        except TimeoutError:  # "idle"
            self.seen["idle"] += 1
            self.close_connection = True
        except OSError:  # the player went
            self.close_connection = True


class Server(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, folder, certificate=None):
        super().__init__(("127.0.0.1", 0), Handler)
        self.folder = Path(folder)
        scheme = "http"
        if certificate:
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.load_cert_chain(*certificate)
            self.socket = context.wrap_socket(self.socket, server_side=True)
            scheme = "https"
        self.url = f"{scheme}://127.0.0.1:{self.server_address[1]}"
        threading.Thread(target=self.serve_forever, daemon=True).start()

    def handle_error(self, request, client_address):  # a refused certificate, a closed connection
        pass


if __name__ == "__main__":  # by hand: stream_server.py <folder> [certificate key]
    print(Server(sys.argv[1], sys.argv[2:4] if len(sys.argv) > 3 else None).url, flush=True)
    while True:
        time.sleep(3600)

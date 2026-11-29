#!/usr/bin/env python3
"""Push the Mac's Now Playing to Kiki's board through the Bemfa topic "kikimusic".

  BEMFA_UID=... python3 scripts/now_playing.py            # keep running (Ctrl-C clears the board)
  python3 scripts/now_playing.py --once                    # push the current song once
  python3 scripts/now_playing.py --dry-run                 # print payloads, send nothing
  python3 scripts/now_playing.py --once --dry-run --save-cover c.rgb565   # preview a cover in the simulator

Sources, in order:
  1. `media-control get` (brew install media-control): every app that shows in the macOS
     Now Playing widget, including NetEase Cloud Music, QQ Music and browsers.
  2. AppleScript: Apple Music and Spotify only (no extra install).
A push happens when the song, play/pause state or cover changes, and every 4 minutes while
playing, so the board drops a song by itself when the Mac sleeps. The payload is compact JSON
(<= 256 bytes, Bemfa's limit); see components/dash_model/include/dash_music.h.

Covers: Bemfa cannot carry an image, so the script converts the cover to 200x200 RGB565 with
macOS's sips, uploads it to the hub (pinned certificate, token server/secrets/music_token) and
puts only its id ("c") in the push; the board downloads it from the hub. Without a token or a
cover the board shows its vinyl. Song titles never reach the hub.
The Bemfa UID comes from $BEMFA_UID, --uid-file, or a hidden prompt, and is never printed.
"""
import argparse
import base64
import getpass
import hashlib
import http.client
import json
import os
import re
import shutil
import signal
import socket
import ssl
import subprocess
import sys
import tempfile
import time
import urllib.parse
import urllib.request
from pathlib import Path

API = "https://apis.bemfa.com/va/postJsonMsg"
HEARTBEAT_S = 240
POLL_S = 2.0
MIN_GAP_S = 3.0  # Bemfa is a shared free service: never push faster than this

ROOT = Path(__file__).resolve().parent.parent
HUB = "https://8.138.138.222:8443"  # DASH_HUB_BASE in main/app.h
HUB_CN = "esp-dash.local"           # the name in the pinned self-signed certificate
HUB_CA = ROOT / "server" / "certs" / "hub.pem"
TOKEN_FILE = ROOT / "server" / "secrets" / "music_token"
COVER = 200  # dash_cover.h: DASH_COVER_W x DASH_COVER_H RGB565, little endian
COVER_BYTES = COVER * COVER * 2
REUPLOAD_S = 3600     # the hub keeps covers in memory only: upload again after an hour
UPLOAD_RETRY_S = 30
COVER_RETRY_S = 10    # artwork often appears a moment after the title changes
COVER_TRIES = 3
ART_MAX = 8 * 1024 * 1024

# One script per player, run only while that player is running: AppleScript resolves an
# app's terms when it compiles, so naming an app that is not installed breaks the whole script.
PLAYERS = {
    "Music": "duration of current track",
    "Spotify": "(duration of current track) / 1000",
}
PLAYER_SCRIPT = """
tell application "{app}"
    if player state is playing or player state is paused then
        return (player state as text) & linefeed & name of current track & linefeed & artist of current track & linefeed & ({duration}) & linefeed & player position
    end if
end tell
return ""
"""
MUSIC_ART_SCRIPT = """
on run argv
    tell application "Music"
        if (count of artworks of current track) is 0 then return ""
        set d to raw data of artwork 1 of current track
    end tell
    set f to open for access (POSIX file (item 1 of argv)) with write permission
    try
        set eof f to 0
        write d to f
    end try
    close access f
    return "ok"
end run
"""
SPOTIFY_ART_SCRIPT = 'tell application "Spotify" to return artwork url of current track'


def number(value):
    try:
        return max(0, int(float(value)))
    except (TypeError, ValueError):
        return 0


def from_media_control():
    """Now Playing from media-control, or None when it is not installed or fails."""
    tool = shutil.which("media-control")
    if not tool:
        return None
    try:
        out = subprocess.run([tool, "get"], capture_output=True, text=True, timeout=5).stdout.strip()
        info = json.loads(out) if out else None
    except (OSError, subprocess.SubprocessError, json.JSONDecodeError):
        return None
    if not isinstance(info, dict) or not info.get("title"):
        return {"playing": False}
    elapsed = info.get("elapsedTimeNow", info.get("elapsedTime"))
    art = info.get("artworkData")
    return {"playing": bool(info.get("playing")), "title": str(info["title"]), "artist": str(info.get("artist") or ""),
            "duration": number(info.get("duration")), "elapsed": number(elapsed),
            "art": art if isinstance(art, str) and art else None}


def from_applescript():
    for app, duration in PLAYERS.items():
        if subprocess.run(["pgrep", "-xq", app]).returncode != 0:
            continue  # not running: never launch it
        try:
            out = subprocess.run(["osascript", "-e", PLAYER_SCRIPT.format(app=app, duration=duration)],
                                 capture_output=True, text=True, timeout=5).stdout
        except (OSError, subprocess.SubprocessError):
            continue
        lines = out.rstrip("\n").split("\n")
        if len(lines) >= 5 and lines[1]:
            return {"playing": lines[0] == "playing", "title": lines[1], "artist": lines[2],
                    "duration": number(lines[3].replace(",", ".")), "elapsed": number(lines[4].replace(",", ".")),
                    "app": app}
    return {"playing": False}


def now_playing():
    return from_media_control() or from_applescript()


# ---------------------------------------------------------------- covers

def artwork(song):
    """The current cover as encoded image bytes (JPEG, PNG, ...), or None."""
    try:
        if song.get("art"):
            return base64.b64decode(song["art"])
        if song.get("app") == "Music":
            with tempfile.TemporaryDirectory(prefix="kiki-art-") as tmp:
                path = Path(tmp) / "art"
                out = subprocess.run(["osascript", "-e", MUSIC_ART_SCRIPT, str(path)],
                                     capture_output=True, text=True, timeout=8).stdout.strip()
                return path.read_bytes() if out == "ok" and path.exists() else None
        if song.get("app") == "Spotify":
            url = subprocess.run(["osascript", "-e", SPOTIFY_ART_SCRIPT],
                                 capture_output=True, text=True, timeout=5).stdout.strip()
            if not url.startswith("https://i.scdn.co/"):
                return None
            with urllib.request.urlopen(url, timeout=8) as resp:
                return resp.read(ART_MAX)
    except (OSError, ValueError, subprocess.SubprocessError):
        return None
    return None


def image_suffix(data):
    if data[:3] == b"\xff\xd8\xff":
        return ".jpg"
    if data[:8] == b"\x89PNG\r\n\x1a\n":
        return ".png"
    if data[:4] in (b"II*\x00", b"MM\x00*"):
        return ".tiff"
    if data[:4] == b"RIFF" and data[8:12] == b"WEBP":
        return ".webp"
    if data[4:8] == b"ftyp":
        return ".heic"
    if data[:3] == b"GIF":
        return ".gif"
    return ".jpg"


def sips(*args):
    subprocess.run(["sips", *args], capture_output=True, timeout=15, check=True)


def to_cover(data):
    """Encoded image -> centred square, 200x200, RGB565 (bytes), with macOS's sips."""
    with tempfile.TemporaryDirectory(prefix="kiki-cover-") as tmp:
        src = Path(tmp) / ("in" + image_suffix(data))
        src.write_bytes(data)
        info = subprocess.run(["sips", "-g", "pixelWidth", "-g", "pixelHeight", str(src)],
                              capture_output=True, text=True, timeout=10).stdout
        sizes = [re.search(rf"{k}: (\d+)", info) for k in ("pixelWidth", "pixelHeight")]
        if not all(sizes):
            raise ValueError("not an image")
        w, h = (int(m.group(1)) for m in sizes)
        if w != h:  # crop in its own step: sips does not promise to apply options in order
            square = Path(tmp) / "square.png"
            side = min(w, h)
            sips("-s", "format", "png", "-c", str(side), str(side), str(src), "--out", str(square))
            src = square
        out = Path(tmp) / "cover.bmp"
        sips("-s", "format", "bmp", "-z", str(COVER), str(COVER), str(src), "--out", str(out))
        return bmp_to_rgb565(out.read_bytes())


BAYER = ((0, 8, 2, 10), (12, 4, 14, 6), (3, 11, 1, 9), (15, 7, 13, 5))


def bmp_to_rgb565(data, size=COVER):
    """A 24/32-bit size x size BMP -> RGB565 little endian, ordered-dithered against banding."""
    if data[:2] != b"BM" or len(data) < 54:
        raise ValueError("not a BMP")

    def u32(at):
        return int.from_bytes(data[at:at + 4], "little")

    offset = u32(10)
    w = int.from_bytes(data[18:22], "little", signed=True)
    h = int.from_bytes(data[22:26], "little", signed=True)
    bpp, compression = int.from_bytes(data[28:30], "little"), u32(30)
    if w != size or abs(h) != size or bpp not in (24, 32) or compression not in (0, 3):
        raise ValueError(f"unexpected BMP {w}x{h} {bpp} bpp")
    masks = (0xFF0000, 0xFF00, 0xFF)
    if compression == 3:
        masks = (u32(54), u32(58), u32(62))  # right after the 40-byte info header (V4/V5 too)
    shifts = [(m & -m).bit_length() - 1 if m else 0 for m in masks]
    step, stride = bpp // 8, (w * bpp + 31) // 32 * 4
    if offset + stride * size > len(data):
        raise ValueError("short BMP")
    out = bytearray(size * size * 2)
    for y in range(size):
        row = offset + stride * (size - 1 - y if h > 0 else y)  # a positive height is bottom-up
        dither = BAYER[y & 3]
        for x in range(size):
            at = row + x * step
            px = int.from_bytes(data[at:at + step], "little")
            r, g, b = (((px & m) >> s) & 255 for m, s in zip(masks, shifts))
            t = dither[x & 3]
            v = (min(31, (r + (t >> 1)) >> 3) << 11) | (min(63, (g + (t >> 2)) >> 2) << 5) | min(31, (b + (t >> 1)) >> 3)
            out[2 * (y * size + x)] = v & 255
            out[2 * (y * size + x) + 1] = v >> 8
    return bytes(out)


def song_cover(song):
    data = artwork(song)
    return to_cover(data) if data else None


def cover_id(px):
    """What the board checks: the first 16 hex digits of the SHA-256 (dash_cover.h)."""
    return hashlib.sha256(px).hexdigest()[:16]


def upload(hub, token, px):
    parts = urllib.parse.urlsplit(hub)
    host, port = parts.hostname, parts.port or 443
    ctx = ssl.create_default_context(cafile=str(HUB_CA))

    class Conn(http.client.HTTPSConnection):
        def connect(self):
            sock = socket.create_connection((host, port), timeout=10)
            self.sock = ctx.wrap_socket(sock, server_hostname=HUB_CN)  # verify the pinned name

    conn = Conn(host, port, timeout=10)
    try:
        conn.request("POST", "/api/music/cover", body=px, headers={
            "Authorization": f"Bearer {token}", "Content-Type": "application/octet-stream"})
        resp = conn.getresponse()
        body = resp.read()
    finally:
        conn.close()
    if resp.status != 200:
        raise OSError(f"hub http {resp.status}")
    return json.loads(body)["id"]


class Covers:
    """The cover id for each song: converted once, uploaded when the hub may lack it."""

    def __init__(self, enabled=True, hub=HUB, token="", dry_run=False, save=None, uploader=upload, fetch=None):
        self.enabled, self.hub, self.token, self.dry_run, self.save = enabled, hub, token, dry_run, save
        self.uploader = uploader
        self.fetch = fetch or song_cover
        self.songs = {}    # (title, artist) -> [pixels or None, tries, last try]
        self.uploads = {}  # id -> [ever uploaded, next upload at]

    def pixels(self, song, now):
        key = (song["title"], song.get("artist", ""))
        entry = self.songs.get(key)
        if entry is None:
            if len(self.songs) >= 16:
                self.songs.clear()
            entry = self.songs[key] = [None, 0, None]
        if entry[0] is None and entry[1] < COVER_TRIES and (entry[2] is None or now - entry[2] >= COVER_RETRY_S):
            entry[1], entry[2] = entry[1] + 1, now
            try:
                entry[0] = self.fetch(song)
            except (OSError, ValueError, subprocess.SubprocessError):
                entry[1] = COVER_TRIES  # an image sips cannot read will not get better
            if entry[0] and self.save:
                Path(self.save).write_bytes(entry[0])
                print(f"封面已保存：{self.save}", flush=True)
        return entry[0]

    def lookup(self, song, now=None):
        if not self.enabled or not song.get("title") or not (self.token or self.dry_run):
            return None
        now = time.monotonic() if now is None else now
        px = self.pixels(song, now)
        if not px:
            return None
        cid = cover_id(px)
        state = self.uploads.setdefault(cid, [False, now])
        if now >= state[1]:
            if self.dry_run:
                print(f"would upload cover {cid} ({len(px)} bytes)", flush=True)
                state[:] = [True, now + REUPLOAD_S]
            else:
                try:
                    if self.uploader(self.hub, self.token, px) != cid:
                        raise ValueError("hub id mismatch")
                    state[:] = [True, now + REUPLOAD_S]
                except (OSError, ValueError, KeyError, ssl.SSLError, http.client.HTTPException) as error:
                    print(f"封面上传失败：{error}", file=sys.stderr, flush=True)
                    state[1] = now + UPLOAD_RETRY_S
        return cid if state[0] else None  # never uploaded yet: the board shows its vinyl


# ---------------------------------------------------------------- Bemfa

def cut(text, limit):
    data = text.encode("utf-8")[:limit]
    return data.decode("utf-8", "ignore")


def payload(song, cover=None):
    if not song.get("title"):
        return {"v": 1, "p": 0}
    msg = {"v": 1, "p": 1 if song["playing"] else 0, "t": cut(song["title"], 90), "a": cut(song["artist"], 60),
           "s": "mac", "d": song["duration"], "e": min(song["elapsed"], song["duration"] or song["elapsed"]),
           "ts": int(time.time())}
    if cover:
        msg["c"] = cover
    while len(json.dumps(msg, ensure_ascii=False, separators=(",", ":")).encode("utf-8")) > 256:
        msg["t"] = cut(msg["t"], len(msg["t"].encode("utf-8")) - 6)  # Bemfa's 256-byte cap
    return msg


def send(uid, topic, msg, dry_run):
    text = json.dumps(msg, ensure_ascii=False, separators=(",", ":"))
    if dry_run:
        print("would send:", text, flush=True)
        return True
    body = json.dumps({"uid": uid, "topic": topic, "type": 1, "msg": text}).encode("utf-8")
    req = urllib.request.Request(API, data=body, headers={"Content-Type": "application/json; charset=utf-8"})
    try:
        with urllib.request.urlopen(req, timeout=15) as resp:
            reply = json.load(resp)
    except (OSError, ValueError) as error:
        print(f"推送失败：{error}", file=sys.stderr, flush=True)
        return False
    if reply.get("code") != 0:
        hint = "（请先在巴法云控制台新建主题 kikimusic）" if reply.get("code") == 40004 else ""
        print(f"巴法云返回 code={reply.get('code')}{hint}", file=sys.stderr, flush=True)
        return False
    state = "播放" if msg.get("p") else ("暂停" if msg.get("t") else "停止")
    print(f"已推送：{state} {msg.get('t', '')}{'（带封面）' if msg.get('c') else ''}", flush=True)
    return True


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--once", action="store_true", help="push the current state once and exit")
    p.add_argument("--dry-run", action="store_true", help="print the payloads instead of sending them")
    p.add_argument("--topic", default="kikimusic")
    p.add_argument("--uid-file")
    p.add_argument("--no-cover", action="store_true", help="never send covers (the board shows its vinyl)")
    p.add_argument("--hub", default=HUB, help="hub that keeps the covers (default: %(default)s)")
    p.add_argument("--hub-token-file", default=str(TOKEN_FILE), help="cover upload token (default: %(default)s)")
    p.add_argument("--save-cover", metavar="PATH", help="also write each converted cover (200x200 RGB565) here")
    args = p.parse_args()

    uid = ""
    if not args.dry_run:
        uid = os.environ.get("BEMFA_UID", "")
        if args.uid_file:
            uid = Path(args.uid_file).read_text(encoding="utf-8").strip()
        if not uid:
            uid = getpass.getpass("巴法云私钥 UID（隐藏输入）：").strip()
    if not shutil.which("media-control"):
        print("提示：没装 media-control，只能读到 Apple Music / Spotify（brew install media-control 可支持网易云、QQ 音乐）。",
              file=sys.stderr, flush=True)
    token = ""
    if not args.no_cover and not args.dry_run:
        try:
            token = Path(args.hub_token_file).read_text(encoding="utf-8").strip()
        except OSError:
            pass
        if not token:
            print(f"提示：没有 {args.hub_token_file}，不上传封面，板子显示黑胶（设置方法见 README「正在听」）。",
                  file=sys.stderr, flush=True)
    covers = Covers(enabled=not args.no_cover, hub=args.hub, token=token, dry_run=args.dry_run, save=args.save_cover)

    if args.once:
        song = now_playing()
        return 0 if send(uid, args.topic, payload(song, covers.lookup(song)), args.dry_run) else 1

    def stop(*_):
        send(uid, args.topic, {"v": 1, "p": 0}, args.dry_run)  # the board stops at once
        sys.exit(0)

    signal.signal(signal.SIGINT, stop)
    signal.signal(signal.SIGTERM, stop)
    last_key, last_sent = None, 0.0
    while True:
        song = now_playing()
        cover = covers.lookup(song)
        key = (song.get("title"), song.get("artist"), song.get("playing"), cover)
        now = time.monotonic()
        due = key != last_key or (song.get("playing") and now - last_sent >= HEARTBEAT_S)
        if due and now - last_sent >= MIN_GAP_S:
            if send(uid, args.topic, payload(song, cover), args.dry_run):
                last_key, last_sent = key, now
        time.sleep(POLL_S)


if __name__ == "__main__":
    sys.exit(main())

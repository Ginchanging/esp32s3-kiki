#!/usr/bin/env python3
"""Push the Mac's Now Playing to Kiki's board through the Bemfa topic "kikimusic".

  BEMFA_UID=... python3 scripts/now_playing.py            # keep running (Ctrl-C clears the board)
  python3 scripts/now_playing.py --once                    # push the current song once
  python3 scripts/now_playing.py --dry-run                 # print payloads, send nothing

Sources, in order:
  1. `media-control get` (brew install media-control): every app that shows in the macOS
     Now Playing widget, including NetEase Cloud Music, QQ Music and browsers.
  2. AppleScript: Apple Music and Spotify only (no extra install).
A push happens when the song or play/pause state changes, and every 4 minutes while playing,
so the board drops a song by itself when the Mac sleeps. The payload is compact JSON
(<= 256 bytes, Bemfa's limit); see components/dash_model/include/dash_music.h.
The Bemfa UID comes from $BEMFA_UID, --uid-file, or a hidden prompt, and is never printed.
"""
import argparse
import getpass
import json
import os
import shutil
import signal
import subprocess
import sys
import time
import urllib.request
from pathlib import Path

API = "https://apis.bemfa.com/va/postJsonMsg"
HEARTBEAT_S = 240
POLL_S = 2.0
MIN_GAP_S = 3.0  # Bemfa is a shared free service: never push faster than this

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
    return {"playing": bool(info.get("playing")), "title": str(info["title"]), "artist": str(info.get("artist") or ""),
            "duration": number(info.get("duration")), "elapsed": number(elapsed)}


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
                    "duration": number(lines[3].replace(",", ".")), "elapsed": number(lines[4].replace(",", "."))}
    return {"playing": False}


def now_playing():
    return from_media_control() or from_applescript()


def cut(text, limit):
    data = text.encode("utf-8")[:limit]
    return data.decode("utf-8", "ignore")


def payload(song):
    if not song.get("title"):
        return {"v": 1, "p": 0}
    msg = {"v": 1, "p": 1 if song["playing"] else 0, "t": cut(song["title"], 90), "a": cut(song["artist"], 60),
           "s": "mac", "d": song["duration"], "e": min(song["elapsed"], song["duration"] or song["elapsed"]),
           "ts": int(time.time())}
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
    print(f"已推送：{state} {msg.get('t', '')}", flush=True)
    return True


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--once", action="store_true", help="push the current state once and exit")
    p.add_argument("--dry-run", action="store_true", help="print the payloads instead of sending them")
    p.add_argument("--topic", default="kikimusic")
    p.add_argument("--uid-file")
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

    if args.once:
        return 0 if send(uid, args.topic, payload(now_playing()), args.dry_run) else 1

    def stop(*_):
        send(uid, args.topic, {"v": 1, "p": 0}, args.dry_run)  # the board stops at once
        sys.exit(0)

    signal.signal(signal.SIGINT, stop)
    signal.signal(signal.SIGTERM, stop)
    last_key, last_sent = None, 0.0
    while True:
        song = now_playing()
        key = (song.get("title"), song.get("artist"), song.get("playing"))
        now = time.monotonic()
        due = key != last_key or (song.get("playing") and now - last_sent >= HEARTBEAT_S)
        if due and now - last_sent >= MIN_GAP_S:
            if send(uid, args.topic, payload(song), args.dry_run):
                last_key, last_sent = key, now
        time.sleep(POLL_S)


if __name__ == "__main__":
    sys.exit(main())

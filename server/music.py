"""Kiki's records: songs the user converted from their own files on the Mac
(scripts/music_lib.py), served only to the board (device token). Standard library only.

The library lives in the hub's systemd state directory (directory 0700, files 0600).
Administration is SSH-only, like the OTA store.

  python3 -I /opt/esp-dash/music.py add --wav track.wav --meta meta.json [--cover cover.rgb565]
  python3 -I /opt/esp-dash/music.py list
  python3 -I /opt/esp-dash/music.py rm <id>

A track id is the first 16 hex digits of the SHA-256 of its WAV file (mono IMA ADPCM, see
components/dash_model/include/dash_adpcm.h). Titles are never logged.
"""
import argparse
import contextlib
try:
    import fcntl
except ImportError:  # the tests also run on machines without it
    fcntl = None
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import sys
import tempfile
import threading

MAX_TRACKS = 8                   # DASH_PLAYER_TRACKS
MAX_BYTES = 6 * 1024 * 1024      # KIKI_EXT_MUSIC_MAX: one song in the extension's PSRAM
LIBRARY_LIMIT = 8192             # the board's response buffer
TITLE_BYTES = 63                 # DASH_MUSIC_TITLE - 1
ARTIST_BYTES = 47                # DASH_MUSIC_ARTIST - 1
COVER_BYTES = 200 * 200 * 2      # dash_cover.h
TRACK_ID = re.compile(r"[0-9a-f]{16}\Z")
DEFAULT_ROOT = "/var/lib/esp-dash/music"


def library_root():
    state = os.environ.get("STATE_DIRECTORY", "").split(":")[0]
    return Path(os.environ.get("MUSIC_DIRECTORY") or (Path(state) / "music" if state else DEFAULT_ROOT))


def wav_info(data):
    """Validate a complete mono IMA ADPCM WAV and return its playback parameters."""
    size = len(data)
    if len(data) < 12 or data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise ValueError("not a WAV file")
    at, fmt, fact = 12, None, None
    while at + 8 <= min(size, 4096):  # the extension reads at most this much header
        cid, length = data[at:at + 4], struct.unpack_from("<I", data, at + 4)[0]
        if at + 8 + length > size:
            raise ValueError("truncated WAV chunk")
        if cid == b"data":
            if fmt is None:
                raise ValueError("data before fmt")
            offset = at + 8
            rate, align = fmt
            full, rest = divmod(length, align)
            samples = full * (1 + (align - 4) * 2) + (1 + (rest - 4) * 2 if rest >= 4 else 0)
            if fact is not None:
                samples = min(samples, fact)
            if samples <= 0:
                raise ValueError("no audio")
            return {"rate": rate, "block_align": align, "samples": samples,
                    "duration_ms": samples * 1000 // rate, "data_offset": offset, "data_bytes": length}
        body = data[at + 8:at + 8 + length]
        if cid == b"fmt ":
            if length < 16:
                raise ValueError("short fmt")
            tag, channels, rate, _, align, bits = struct.unpack_from("<HHIIHH", body)
            if tag != 0x11 or channels != 1 or bits != 4:
                raise ValueError("not mono IMA ADPCM")
            if not 8000 <= rate <= 48000 or not 5 <= align <= 2048:
                raise ValueError("unsupported rate or block size")
            if length >= 20 and struct.unpack_from("<H", body, 16)[0] >= 2 and \
                    struct.unpack_from("<H", body, 18)[0] != 1 + (align - 4) * 2:
                raise ValueError("samples per block")
            fmt = (rate, align)
        elif cid == b"fact" and length >= 4:
            fact = struct.unpack_from("<I", body)[0]
        at += 8 + length + (length & 1)
    raise ValueError("no data chunk")


def cut_utf8(text, limit):
    """At most limit bytes of UTF-8, cut on a character boundary, without control characters."""
    text = "".join(ch for ch in str(text) if ch.isprintable()).strip()
    raw = text.encode()[:limit]
    return raw.decode("utf-8", "ignore")


class MusicLibrary:
    """Read side, used by dashd.py. Reloads library.json whenever it changes."""

    def __init__(self, root=None):
        self.root = Path(root) if root is not None else library_root()
        self.lock = threading.Lock()
        self.cache = (None, [])

    def tracks(self):
        path = self.root / "library.json"
        with self.lock:
            try:
                stamp = path.stat().st_mtime_ns
            except OSError:
                return []
            if self.cache[0] == stamp:
                return self.cache[1]
            try:
                tracks = read_library(self.root)[:MAX_TRACKS]
            except (OSError, ValueError):
                tracks = []
            self.cache = (stamp, tracks)
            return tracks

    def device_json(self):
        """The board's library: at most LIBRARY_LIMIT bytes, whole tracks only."""
        out = {"v": 1, "tracks": []}
        for t in self.tracks():
            item = {"id": t["id"], "h": t.get("sha256", ""), "t": cut_utf8(t.get("title", ""), TITLE_BYTES),
                    "a": cut_utf8(t.get("artist", ""), ARTIST_BYTES), "d": int(t.get("duration_s", 0)),
                    "n": int(t.get("bytes", 0)), "c": t.get("cover", "")}
            out["tracks"].append(item)
            if len(json.dumps(out, ensure_ascii=False, separators=(",", ":")).encode()) > LIBRARY_LIMIT:
                out["tracks"].pop()
                break
        return out

    def track_file(self, tid):
        """(path, size) of a track in the library, or None."""
        if not TRACK_ID.fullmatch(tid or ""):
            return None
        for t in self.tracks():
            if t["id"] == tid:
                path = self.root / f"{tid}.wav"
                try:
                    size = path.stat().st_size
                except OSError:
                    return None
                return (path, size) if size == t.get("bytes") else None
        return None

    def cover(self, cid):
        """A cover one of the tracks names (80,000 bytes of RGB565), or None."""
        if not TRACK_ID.fullmatch(cid or "") or not any(t.get("cover") == cid for t in self.tracks()):
            return None
        try:
            data = (self.root / f"{cid}.rgb565").read_bytes()
        except OSError:
            return None
        return data if len(data) == COVER_BYTES else None


# ---------------------------------------------------------------- administration (root, SSH)

@contextlib.contextmanager
def locked(root):
    # Inherit systemd's state-directory owner. With DynamicUser this can be an
    # ID mapped into the service, so an account lookup is insufficient.
    root.mkdir(mode=0o700, exist_ok=True)
    if os.geteuid() == 0:
        owner = root.parent.stat()
        os.chown(root, owner.st_uid, owner.st_gid)
    root.chmod(0o700)
    with os.fdopen(os.open(root / ".lock", os.O_CREAT | os.O_WRONLY, 0o600), "wb") as f:
        if fcntl:
            fcntl.flock(f, fcntl.LOCK_EX)
        yield


def install(root, name, data):
    fd, tmp = tempfile.mkstemp(prefix=".music-", dir=root)
    try:
        with os.fdopen(fd, "wb") as f:
            f.write(data)
            f.flush()
            if os.geteuid() == 0:
                owner = root.stat()
                os.fchown(f.fileno(), owner.st_uid, owner.st_gid)
            os.fsync(f.fileno())
        os.replace(tmp, root / name)
    except BaseException:
        with contextlib.suppress(OSError):
            os.unlink(tmp)
        raise


def read_library(root):
    try:
        data = json.loads((root / "library.json").read_text())
    except FileNotFoundError:
        return []
    tracks = data.get("tracks") if isinstance(data, dict) else None
    if not isinstance(tracks, list) or any(not isinstance(t, dict) or
                                          not TRACK_ID.fullmatch(str(t.get("id", ""))) for t in tracks):
        raise ValueError("invalid music library")
    return tracks


def write_library(root, tracks):
    install(root, "library.json", json.dumps({"tracks": tracks}, ensure_ascii=False, indent=1).encode())


def add(root, wav, meta, cover=None):
    root = Path(root)
    if len(wav) > MAX_BYTES:
        raise ValueError(f"track larger than {MAX_BYTES} bytes")
    info = wav_info(wav)
    if not isinstance(meta, dict):
        raise ValueError("meta must be an object")
    if cover is not None and len(cover) != COVER_BYTES:
        raise ValueError("cover must be 200x200 RGB565")
    digest = hashlib.sha256(wav).hexdigest()
    tid = digest[:16]
    cid = hashlib.sha256(cover).hexdigest()[:16] if cover else ""
    entry = {"id": tid, "sha256": digest, "title": cut_utf8(meta.get("title", ""), TITLE_BYTES) or tid,
             "artist": cut_utf8(meta.get("artist", ""), ARTIST_BYTES), "duration_s": info["duration_ms"] // 1000,
             "bytes": len(wav), "cover": cid}
    with locked(root):
        tracks = read_library(root)
        known = [t for t in tracks if t.get("id") == tid]
        if not known and len(tracks) >= MAX_TRACKS:
            raise ValueError(f"the library holds at most {MAX_TRACKS} tracks")
        install(root, f"{tid}.wav", wav)
        if cover:
            install(root, f"{cid}.rgb565", cover)
        if known:
            tracks[tracks.index(known[0])] = entry
        else:
            tracks.append(entry)
        write_library(root, tracks)
        prune(root, tracks)
    return entry


def remove(root, tid):
    root = Path(root)
    if not TRACK_ID.fullmatch(tid or ""):
        raise ValueError("bad id")
    with locked(root):
        tracks = read_library(root)
        left = [t for t in tracks if t.get("id") != tid]
        if len(left) == len(tracks):
            raise LookupError("no such track")
        write_library(root, left)
        prune(root, left)


def prune(root, tracks):
    """Delete files no track names any more."""
    keep = {f"{t.get('id')}.wav" for t in tracks} | {f"{t.get('cover')}.rgb565" for t in tracks if t.get("cover")}
    for path in root.iterdir():
        if path.suffix in (".wav", ".rgb565") and path.name not in keep:
            with contextlib.suppress(OSError):
                path.unlink()


def main(argv=None):
    parser = argparse.ArgumentParser(description="Kiki's records on the hub")
    parser.add_argument("--root", default=library_root())
    sub = parser.add_subparsers(dest="action", required=True)
    a = sub.add_parser("add")
    a.add_argument("--wav", required=True)
    a.add_argument("--meta", required=True)
    a.add_argument("--cover")
    sub.add_parser("list")
    r = sub.add_parser("rm")
    r.add_argument("id")
    args = parser.parse_args(argv)
    try:
        if args.action == "add":
            meta = json.loads(Path(args.meta).read_text())
            cover = Path(args.cover).read_bytes() if args.cover else None
            entry = add(args.root, Path(args.wav).read_bytes(), meta, cover)
            print(json.dumps({"id": entry["id"], "bytes": entry["bytes"], "duration_s": entry["duration_s"]}))
        elif args.action == "rm":
            remove(args.root, args.id)
            print("removed")
        else:
            for t in read_library(Path(args.root)):
                d = int(t.get("duration_s", 0))
                print(f"{t.get('id')}  {d // 60}:{d % 60:02d}  {t.get('bytes', 0) / 1048576:.1f} MiB  "
                      f"{t.get('title', '')} - {t.get('artist', '')}")
    except (OSError, ValueError, LookupError) as e:
        print(f"music: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

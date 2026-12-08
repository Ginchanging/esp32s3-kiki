#!/usr/bin/env python3
"""Kiki's records: convert songs you own and put them on the hub for the extension's speaker.

  ./esp.sh songs add a.flac [b.flac ...] [--title T --artist A] [--cover image | --no-cover] [--preview]
  ./esp.sh songs preview a.flac [--seconds 30]   # hear the converted sound on the Mac first
  ./esp.sh songs list
  ./esp.sh songs rm <id>
  python3 scripts/music_lib.py convert a.flac out.wav   # only write the converted file

macOS's afconvert decodes the file (FLAC, ALAC/AAC .m4a, MP3, WAV, AIFF; DRM-protected Apple
Music downloads cannot be read) to 22,050 Hz mono. The script peak-normalizes it to -1 dBFS and
writes mono IMA ADPCM WAV with 256-byte blocks (components/dash_model/include/dash_adpcm.h),
about 11 KB per second. Title, artist and the front cover come from a FLAC file's own tags;
--title/--artist override them, and other formats fall back to the file name. Covers become
200x200 RGB565 like Now Playing covers (scripts/now_playing.py).

Uploads go over SSH to the hub's private state directory (/var/lib/esp-dash/music), served
with the board's device token. Converted files live in a temporary directory for the upload.
"""
import argparse
import array
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import shlex
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
HOST = "esp-hub"
REMOTE = "/opt/esp-dash/music.py"
RATE = 22050               # DASH_ADPCM_RATE
BLOCK = 256                # DASH_ADPCM_BLOCK
BLOCK_SAMPLES = 1 + (BLOCK - 4) * 2
PEAK = 0.891               # -1 dBFS
MAX_BYTES = 6 * 1024 * 1024  # server/music.py MAX_BYTES (one song in the extension's PSRAM)

STEP = (7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88,
        97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
        724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660,
        4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818,
        18500, 20350, 22385, 24623, 27086, 29794, 32767)
INDEX = (-1, -1, -1, -1, 2, 4, 6, 8)


# ---------------------------------------------------------------- IMA ADPCM

def encode_adpcm(samples, block_samples=BLOCK_SAMPLES):
    """int16 samples -> IMA ADPCM blocks (each with its own predictor and step index)."""
    out = bytearray()
    index = 0
    step_table, index_table = STEP, INDEX
    for start in range(0, len(samples), block_samples):
        block = samples[start:start + block_samples]
        if len(block) < block_samples:
            # Core Audio reads whole blocks. The WAV's fact chunk gives the true length.
            block = list(block) + [block[-1]] * (block_samples - len(block))
        pred = block[0]
        out += struct.pack("<hBB", pred, index, 0)
        nibbles = []
        append = nibbles.append
        for s in block[1:]:
            step = step_table[index]
            diff = s - pred
            nib = 0
            if diff < 0:
                nib = 8
                diff = -diff
            vp = step >> 3
            if diff >= step:
                nib |= 4
                diff -= step
                vp += step
            half = step >> 1
            if diff >= half:
                nib |= 2
                diff -= half
                vp += half
            if diff >= step >> 2:
                nib |= 1
                vp += step >> 2
            pred = pred - vp if nib & 8 else pred + vp
            if pred > 32767:
                pred = 32767
            elif pred < -32768:
                pred = -32768
            index += index_table[nib & 7]
            if index < 0:
                index = 0
            elif index > 88:
                index = 88
            append(nib)
        if len(nibbles) & 1:
            append(0)
        out += bytes(nibbles[i] | nibbles[i + 1] << 4 for i in range(0, len(nibbles), 2))
    return bytes(out)


def decode_block(block):
    """The board's decoder (dash_adpcm_decode_block), for tests and checks."""
    if len(block) < 4:
        return []
    pred, index = struct.unpack_from("<h", block)[0], min(block[2], 88)
    out = [pred]
    for byte in block[4:]:
        for nib in (byte & 15, byte >> 4):
            step = STEP[index]
            diff = step >> 3
            if nib & 4:
                diff += step
            if nib & 2:
                diff += step >> 1
            if nib & 1:
                diff += step >> 2
            pred = max(-32768, min(32767, pred - diff if nib & 8 else pred + diff))
            index = max(0, min(88, index + INDEX[nib & 7]))
            out.append(pred)
    return out


def wav_bytes(samples, rate=RATE, block=BLOCK):
    """A complete mono IMA ADPCM WAV file."""
    spb = 1 + (block - 4) * 2
    data = encode_adpcm(samples, spb)
    fmt = struct.pack("<HHIIHHHH", 0x11, 1, rate, rate * block // spb, block, 4, 2, spb)
    fact = struct.pack("<I", len(samples))
    body = (b"WAVE" + b"fmt " + struct.pack("<I", len(fmt)) + fmt + b"fact" + struct.pack("<I", 4) + fact +
            b"data" + struct.pack("<I", len(data)) + data + (b"\0" if len(data) & 1 else b""))
    return b"RIFF" + struct.pack("<I", len(body)) + body


def decode_wav(data):
    """All samples of a file wav_bytes wrote (for tests)."""
    sys.path.insert(0, str(ROOT / "server"))
    from music import wav_info
    info = wav_info(data)
    out = []
    at = info["data_offset"]
    end = at + info["data_bytes"]
    while at < end and len(out) < info["samples"]:
        out += decode_block(data[at:at + info["block_align"]])
        at += info["block_align"]
    return out[:info["samples"]]


# ---------------------------------------------------------------- source files

def float_wav_samples(data):
    """Samples of a 32-bit float mono WAV (what afconvert writes below)."""
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise ValueError("afconvert wrote no WAV")
    at, fmt = 12, None
    while at + 8 <= len(data):
        cid, length = data[at:at + 4], struct.unpack_from("<I", data, at + 4)[0]
        if cid == b"fmt ":
            fmt = struct.unpack_from("<HHIIHH", data, at + 8)
        elif cid == b"data":
            if not fmt or fmt[1] != 1 or fmt[5] != 32 or fmt[0] not in (3, 0xFFFE):
                raise ValueError("unexpected afconvert output format")
            samples = array.array("f")
            samples.frombytes(data[at + 8:at + 8 + length - length % 4])
            if sys.byteorder != "little":
                samples.byteswap()
            return samples
        at += 8 + length + (length & 1)
    raise ValueError("afconvert wrote no audio")


def pcm(path, tmp, seconds=None):
    """path -> normalized int16 mono samples at RATE."""
    out = Path(tmp) / "pcm.wav"
    command = ["afconvert", "-f", "WAVE", "-d", f"LEF32@{RATE}", "-c", "1", "--mix", str(path), str(out)]
    r = subprocess.run(command, capture_output=True, text=True)
    if r.returncode != 0 or not out.exists():
        raise ValueError(f"afconvert could not convert {Path(path).name}: {r.stderr.strip()}")
    floats = float_wav_samples(out.read_bytes())
    out.unlink()
    peak = max((abs(x) for x in floats), default=0.0)
    if not peak:
        raise ValueError(f"{Path(path).name} is silent")
    if seconds is not None:
        floats = floats[:int(seconds * RATE)]
    gain = PEAK * 32767.0 / peak
    return array.array("h", (int(round(x * gain)) for x in floats))


def flac_tags(path):
    """(tags, front cover bytes or None) from a FLAC file's metadata blocks."""
    tags, cover, fallback = {}, None, None
    with open(path, "rb") as f:
        if f.read(4) != b"fLaC":
            return tags, None
        last = False
        while not last:
            head = f.read(4)
            if len(head) < 4:
                break
            last, kind, length = head[0] & 0x80, head[0] & 0x7F, int.from_bytes(head[1:], "big")
            if kind not in (4, 6):
                f.seek(length, 1)
                continue
            body = f.read(length)
            if kind == 4:  # VORBIS_COMMENT
                at = 4 + struct.unpack_from("<I", body)[0]
                for _ in range(struct.unpack_from("<I", body, at)[0]):
                    n = struct.unpack_from("<I", body, at + 4)[0]
                    key, _, value = body[at + 8:at + 8 + n].decode("utf-8", "replace").partition("=")
                    tags.setdefault(key.upper(), value.strip())
                    at += 4 + n
            else:  # PICTURE
                ptype, mime_len = struct.unpack_from(">II", body)
                at = 8 + mime_len
                at += 4 + struct.unpack_from(">I", body, at)[0] + 16
                size = struct.unpack_from(">I", body, at)[0]
                data = body[at + 4:at + 4 + size]
                if ptype == 3 and cover is None:
                    cover = data
                elif fallback is None:
                    fallback = data
    return tags, cover or fallback


def now_playing():
    spec = importlib.util.spec_from_file_location("now_playing", ROOT / "scripts" / "now_playing.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def describe(path, title=None, artist=None, with_cover=True, cover_path=None):
    try:
        tags, art = flac_tags(path) if Path(path).suffix.lower() == ".flac" else ({}, None)
    except struct.error as e:
        raise ValueError(f"invalid FLAC metadata in {Path(path).name}") from e
    meta = {"title": title or tags.get("TITLE") or re.sub(r"^\d+[-_. ]+", "", Path(path).stem),
            "artist": artist or tags.get("ARTIST") or tags.get("ALBUMARTIST") or ""}
    if cover_path:
        return meta, now_playing().to_cover(Path(cover_path).read_bytes())
    cover = None
    if with_cover and art:
        try:
            cover = now_playing().to_cover(art)
        except (OSError, ValueError, subprocess.SubprocessError) as e:
            print(f"  (cover skipped: {e})")
    return meta, cover


def convert(path, tmp, seconds=None):
    wav = wav_bytes(pcm(path, tmp, seconds))
    if len(wav) > MAX_BYTES:
        raise ValueError(f"{Path(path).name}: {len(wav) / 1048576:.1f} MiB is over the 6 MiB limit (about 9 minutes)")
    return wav


def preview(wav, tmp, seconds):
    path = Path(tmp) / "preview.wav"
    path.write_bytes(wav)
    print(f"Previewing up to {seconds:g} s at 22.05 kHz, mono IMA ADPCM", flush=True)
    subprocess.run(["afplay", "-t", str(seconds), str(path)], check=True)


# ---------------------------------------------------------------- hub

def remote(*args, check=True):
    return subprocess.run(["ssh", HOST, shlex.join(["python3", "-I", REMOTE, *args])], text=True, check=check)


def upload(wav, meta, cover):
    staging = subprocess.check_output(["ssh", HOST, "mktemp -d /tmp/kiki-music.XXXXXXXX"], text=True).strip()
    if not re.fullmatch(r"/tmp/kiki-music\.[A-Za-z0-9]{8}", staging):
        raise ValueError("invalid remote staging directory")
    try:
        with tempfile.TemporaryDirectory(prefix="kiki-music-") as tmp:
            files = {"track.wav": wav, "meta.json": json.dumps(meta, ensure_ascii=False).encode()}
            if cover:
                files["cover.rgb565"] = cover
            for name, data in files.items():
                (Path(tmp) / name).write_bytes(data)
            subprocess.run(["scp", "-q", *(str(Path(tmp) / n) for n in files), f"{HOST}:{staging}/"], check=True)
        args = ["add", "--wav", f"{staging}/track.wav", "--meta", f"{staging}/meta.json"]
        if cover:
            args += ["--cover", f"{staging}/cover.rgb565"]
        remote(*args)
    finally:
        subprocess.run(["ssh", HOST, shlex.join(["rm", "-rf", "--", staging])], check=False)


def main(argv=None):
    parser = argparse.ArgumentParser(description="Kiki's records (songs you own -> the extension's speaker)")
    sub = parser.add_subparsers(dest="action", required=True)
    a = sub.add_parser("add", help="convert and upload")
    a.add_argument("files", nargs="+")
    a.add_argument("--title")
    a.add_argument("--artist")
    covers = a.add_mutually_exclusive_group()
    covers.add_argument("--cover", help="use this image instead of the embedded art")
    covers.add_argument("--no-cover", action="store_true")
    a.add_argument("--preview", action="store_true", help="play the first 30 seconds before each upload")
    p = sub.add_parser("preview", help="convert and play on the Mac, upload nothing")
    p.add_argument("file")
    p.add_argument("--seconds", type=float, default=30)
    c = sub.add_parser("convert", help="write the converted WAV, upload nothing")
    c.add_argument("file")
    c.add_argument("out")
    sub.add_parser("list")
    r = sub.add_parser("rm")
    r.add_argument("id")
    args = parser.parse_args(argv)
    try:
        if args.action == "list":
            return remote("list", check=False).returncode
        if args.action == "rm":
            return remote("rm", args.id, check=False).returncode
        with tempfile.TemporaryDirectory(prefix="kiki-music-") as tmp:
            if args.action == "preview":
                if not 1 / RATE <= args.seconds < float("inf"):
                    parser.error("--seconds must be a finite positive playback time")
                preview(convert(args.file, tmp, args.seconds), tmp, args.seconds)
                return 0
            if args.action == "convert":
                Path(args.out).write_bytes(convert(args.file, tmp))
                return 0
            if len(args.files) > 1 and (args.title or args.artist or args.cover):
                parser.error("--title, --artist and --cover need a single file")
            for path in args.files:
                meta, cover = describe(path, args.title, args.artist, not args.no_cover, args.cover)
                print(f"{Path(path).name}: converting...")
                wav = convert(path, tmp)
                if args.preview:
                    preview(wav, tmp, 30)
                print(f"  {len(wav) / 1048576:.1f} MiB, id {hashlib.sha256(wav).hexdigest()[:16]}, "
                      f"cover {'yes' if cover else 'no'}; uploading")
                upload(wav, meta, cover)
        return 0
    except (OSError, ValueError, subprocess.CalledProcessError) as e:
        print(f"music: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())

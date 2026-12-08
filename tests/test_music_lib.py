"""scripts/music_lib.py: the IMA ADPCM encoder, FLAC tags and covers, and the SSH upload."""
import importlib.util
import json
import math
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location("music_lib", ROOT / "scripts" / "music_lib.py")
ml = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ml)
sys.path.insert(0, str(ROOT / "server"))
import music  # noqa: E402


def sine(n, amp=20000, hz=440):
    return [int(round(amp * math.sin(2 * math.pi * hz * i / ml.RATE))) for i in range(n)]


def snr(a, b):
    signal = sum(x * x for x in a)
    noise = sum((x - y) ** 2 for x, y in zip(a, b)) or 1
    return 10 * math.log10(signal / noise)


def flac(tags, pictures=()):
    """A FLAC file's metadata blocks (no audio frames), enough for flac_tags()."""
    vendor = b"test"
    comments = [f"{k}={v}".encode() for k, v in tags]
    body = struct.pack("<I", len(vendor)) + vendor + struct.pack("<I", len(comments))
    body += b"".join(struct.pack("<I", len(c)) + c for c in comments)
    blocks = [(0, bytes(34)), (4, body)]
    for ptype, data in pictures:
        mime, desc = b"image/jpeg", b""
        pic = struct.pack(">II", ptype, len(mime)) + mime + struct.pack(">I", len(desc)) + desc
        pic += struct.pack(">IIIII", 1, 1, 24, 0, len(data)) + data
        blocks.append((6, pic))
    out = b"fLaC"
    for i, (kind, data) in enumerate(blocks):
        out += bytes([kind | (0x80 if i == len(blocks) - 1 else 0)]) + len(data).to_bytes(3, "big") + data
    return out


class AdpcmTest(unittest.TestCase):
    def test_round_trip_matches_the_board(self):
        samples = sine(5513)
        data = ml.wav_bytes(samples)
        info = music.wav_info(data)  # the hub's (and the board's) header rules
        self.assertEqual((info["rate"], info["block_align"], info["samples"]), (22050, 256, 5513))
        decoded = ml.decode_wav(data)
        self.assertEqual(len(decoded), 5513)
        self.assertGreater(snr(samples, decoded), 20)

    def test_quiet_and_loud_edges(self):
        for samples in ([0] * 1000, [32767, -32768] * 600, sine(2000, amp=50)):
            decoded = ml.decode_wav(ml.wav_bytes(samples))
            self.assertEqual(len(decoded), len(samples))
            self.assertTrue(all(-32768 <= x <= 32767 for x in decoded))

    def test_committed_fixture_is_what_the_encoder_writes(self):
        fixture = (ROOT / "tests" / "data" / "adpcm_sine440.wav").read_bytes()
        self.assertEqual(fixture, ml.wav_bytes(sine(5513)))

    def test_float_wav_reader(self):
        pcm = struct.pack("<3f", 0.5, -1.0, 0.25)
        fmt = struct.pack("<HHIIHH", 3, 1, 22050, 22050 * 4, 4, 32)
        body = b"WAVE" + b"fmt " + struct.pack("<I", 16) + fmt + b"data" + struct.pack("<I", len(pcm)) + pcm
        samples = ml.float_wav_samples(b"RIFF" + struct.pack("<I", len(body)) + body)
        self.assertEqual(list(samples), [0.5, -1.0, 0.25])
        with self.assertRaises(ValueError):
            ml.float_wav_samples(b"RIFF\0\0\0\0WAVEdata\0\0\0\0")


class TagsTest(unittest.TestCase):
    def test_flac_tags_and_front_cover(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "001-Song.flac"
            path.write_bytes(flac([("TITLE", "One Song"), ("ARTIST", "宇多田ヒカル"), ("ALBUM", "x")],
                                  [(0, b"\xff\xd8\xffother"), (3, b"\xff\xd8\xfffront")]))
            tags, art = ml.flac_tags(path)
            self.assertEqual((tags["TITLE"], tags["ARTIST"]), ("One Song", "宇多田ヒカル"))
            self.assertEqual(art, b"\xff\xd8\xfffront")
            meta, cover = ml.describe(path, with_cover=False)
            self.assertEqual(meta, {"title": "One Song", "artist": "宇多田ヒカル"})
            self.assertIsNone(cover)
            meta, _ = ml.describe(path, title="Mine", artist="Me", with_cover=False)
            self.assertEqual(meta, {"title": "Mine", "artist": "Me"})

    def test_other_formats_use_the_file_name(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "004-Some Song.m4a"
            path.write_bytes(b"not flac")
            meta, cover = ml.describe(path)
            self.assertEqual(meta, {"title": "Some Song", "artist": ""})
            self.assertIsNone(cover)


class UploadTest(unittest.TestCase):
    def test_titles_travel_in_a_file_never_on_a_command_line(self):
        calls = []

        def fake_run(args, **kwargs):
            calls.append(list(args))
            if args[0] == "scp":
                meta = next(a for a in args if a.endswith("meta.json"))
                self.assertEqual(json.loads(Path(meta).read_text()), {"title": "歌'; rm -rf /", "artist": "A"})
            return mock.Mock(returncode=0)

        with mock.patch.object(ml.subprocess, "check_output", return_value="/tmp/kiki-music.Ab3dE5gH\n"), \
                mock.patch.object(ml.subprocess, "run", side_effect=fake_run):
            ml.upload(ml.wav_bytes(sine(600)), {"title": "歌'; rm -rf /", "artist": "A"}, bytes(80000))
        joined = " ".join(" ".join(c) for c in calls)
        self.assertNotIn("rm -rf /", joined.replace("rm -rf -- /tmp/kiki-music.Ab3dE5gH", ""))
        add = next(c for c in calls if c[0] == "ssh" and "add" in c[-1])
        self.assertIn("--cover /tmp/kiki-music.Ab3dE5gH/cover.rgb565", add[-1])
        self.assertEqual(calls[-1][:2], ["ssh", "esp-hub"])  # the staging directory is always removed

    def test_refuses_a_strange_staging_directory(self):
        with mock.patch.object(ml.subprocess, "check_output", return_value="/etc\n"), \
                mock.patch.object(ml.subprocess, "run", return_value=mock.Mock(returncode=0)):
            with self.assertRaises(ValueError):
                ml.upload(b"", {}, None)


if __name__ == "__main__":
    unittest.main()

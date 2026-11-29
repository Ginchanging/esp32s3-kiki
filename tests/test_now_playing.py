"""scripts/now_playing.py: cover conversion, ids, uploads and the 256-byte Bemfa payload."""
import hashlib
import importlib.util
import json
import shutil
import struct
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location("now_playing", ROOT / "scripts" / "now_playing.py")
np = importlib.util.module_from_spec(spec)
spec.loader.exec_module(np)


def bmp(size, pixel, bpp=24, top_down=False, bitfields=False):
    """A BMP whose pixel(x, y) -> (r, g, b), y = 0 at the top."""
    step = bpp // 8
    stride = (size * bpp + 31) // 32 * 4
    masks = struct.pack("<III", 0xFF0000, 0xFF00, 0xFF) if bitfields else b""
    offset = 54 + len(masks)
    rows = []
    for y in range(size):
        row = bytearray()
        for x in range(size):
            r, g, b = pixel(x, y)
            row += bytes((b, g, r, 255)[:step])
        rows.append(bytes(row) + bytes(stride - len(row)))
    if not top_down:
        rows.reverse()
    body = b"".join(rows)
    header = b"BM" + struct.pack("<IHHI", offset + len(body), 0, 0, offset)
    info = struct.pack("<IiiHHIIiiII", 40, size, -size if top_down else size, 1, bpp, 3 if bitfields else 0,
                       len(body), 2835, 2835, 0, 0)
    return header + info + masks + body


def rgb565(px, x, y, size=np.COVER):
    v = int.from_bytes(px[2 * (y * size + x):2 * (y * size + x) + 2], "little")
    return v >> 11, (v >> 5) & 63, v & 31


class ConvertTest(unittest.TestCase):
    def quadrants(self, x, y):
        return (255, 0, 0) if y < 100 and x < 100 else (0, 255, 0) if y < 100 else (0, 0, 255) if x < 100 else (255, 255, 255)

    def test_layouts_agree(self):
        ref = np.bmp_to_rgb565(bmp(200, self.quadrants))
        self.assertEqual(len(ref), np.COVER_BYTES)
        self.assertEqual(rgb565(ref, 0, 0), (31, 0, 0))        # top left red, not flipped
        self.assertEqual(rgb565(ref, 199, 0), (0, 63, 0))
        self.assertEqual(rgb565(ref, 0, 199), (0, 0, 31))
        self.assertEqual(rgb565(ref, 199, 199), (31, 63, 31))  # white stays white under dithering
        for kw in ({"top_down": True}, {"bpp": 32}, {"bpp": 32, "bitfields": True, "top_down": True}):
            self.assertEqual(np.bmp_to_rgb565(bmp(200, self.quadrants, **kw)), ref, kw)

    def test_dither_spreads_a_flat_grey(self):
        px = np.bmp_to_rgb565(bmp(200, lambda x, y: (100, 100, 100)))
        reds = {rgb565(px, x, y)[0] for x in range(4) for y in range(4)}
        self.assertEqual(reds, {12, 13})  # 100/8 = 12.5: half the cells round up

    def test_rejects_other_images(self):
        with self.assertRaises(ValueError):
            np.bmp_to_rgb565(bmp(4, self.quadrants))
        with self.assertRaises(ValueError):
            np.bmp_to_rgb565(b"\x89PNG....")

    @unittest.skipUnless(shutil.which("sips"), "macOS sips")
    def test_sips_crops_the_centre(self):
        # A 300x200 image: red bars left/right of a green centre square.
        size_w, size_h = 300, 200
        stride = (size_w * 3 + 3) // 4 * 4
        rows = []
        for y in range(size_h):
            row = bytearray()
            for x in range(size_w):
                row += bytes((0, 255, 0) if 50 <= x < 250 else (0, 0, 255))  # BGR
            rows.append(bytes(row) + bytes(stride - len(row)))
        body = b"".join(reversed(rows))
        data = (b"BM" + struct.pack("<IHHI", 54 + len(body), 0, 0, 54) +
                struct.pack("<IiiHHIIiiII", 40, size_w, size_h, 1, 24, 0, len(body), 2835, 2835, 0, 0) + body)
        px = np.to_cover(data)
        self.assertEqual(len(px), np.COVER_BYTES)
        for x, y in ((2, 2), (197, 100), (100, 197)):
            r, g, b = rgb565(px, x, y)
            self.assertTrue(g > 55 and r < 4 and b < 4, (x, y, r, g, b))


class CoverTest(unittest.TestCase):
    def test_id_is_the_sha256_prefix(self):
        px = bytes(range(256)) * (np.COVER_BYTES // 256) + bytes(np.COVER_BYTES % 256)
        self.assertEqual(np.cover_id(px), hashlib.sha256(px).hexdigest()[:16])

    def test_upload_once_and_retry(self):
        px = bytes(np.COVER_BYTES)
        calls, answers = [], ["fail", np.cover_id(px)]

        def uploader(hub, token, data):
            calls.append(token)
            answer = answers.pop(0)
            if answer == "fail":
                raise OSError("offline")
            return answer
        covers = np.Covers(token="t", uploader=uploader, fetch=lambda song: px)
        song = {"title": "晴天", "artist": "周杰伦"}
        self.assertIsNone(covers.lookup(song, now=100))  # upload failed: no "c", the vinyl shows
        self.assertIsNone(covers.lookup(song, now=110))  # waits before retrying
        self.assertEqual(covers.lookup(song, now=131), np.cover_id(px))
        self.assertEqual(covers.lookup(song, now=500), np.cover_id(px))  # no new upload
        self.assertEqual(calls, ["t", "t"])
        self.assertIsNone(np.Covers(token="", fetch=lambda song: px).lookup(song, now=1))  # no token, no cover
        self.assertIsNone(np.Covers(enabled=False, token="t", fetch=lambda s: px).lookup(song, now=1))

    def test_missing_artwork_is_retried_a_few_times(self):
        tries = []
        covers = np.Covers(token="t", uploader=lambda *a: "x", fetch=lambda song: tries.append(1))
        song = {"title": "A", "artist": ""}
        for now in (0, 5, 10, 20, 30, 40, 50):
            self.assertIsNone(covers.lookup(song, now=now))
        self.assertEqual(len(tries), np.COVER_TRIES)


class PayloadTest(unittest.TestCase):
    def test_cover_fits_the_bemfa_limit(self):
        song = {"title": "长" * 80, "artist": "歌" * 30, "playing": True, "duration": 269, "elapsed": 42}
        msg = np.payload(song, "0123456789abcdef")
        self.assertEqual(msg["c"], "0123456789abcdef")
        self.assertLessEqual(len(json.dumps(msg, ensure_ascii=False, separators=(",", ":")).encode()), 256)
        self.assertNotIn("c", np.payload(song))
        self.assertEqual(np.payload({"playing": False}, "0123456789abcdef"), {"v": 1, "p": 0})


if __name__ == "__main__":
    unittest.main()

"""Kiki's records on the hub: the SSH-side library and the device-token endpoints."""
import hashlib
import http.client
import json
import math
import os
import struct
import tempfile
import threading
import unittest
from http.server import ThreadingHTTPServer
from pathlib import Path

import dashd
import music


def adpcm_wav(samples=1010, rate=22050, align=256):
    """A valid mono IMA ADPCM WAV (silence is enough for the header rules)."""
    spb = 1 + (align - 4) * 2
    blocks = -(-samples // spb)
    data = b"".join(bytes(4) + bytes((min(samples - b * spb, spb) - 1 + 1) // 2) for b in range(blocks))
    fmt = struct.pack("<HHIIHHHH", 0x11, 1, rate, rate * align // spb, align, 4, 2, spb)
    body = (b"WAVE" + b"fmt " + struct.pack("<I", len(fmt)) + fmt + b"fact" + struct.pack("<I", 4) +
            struct.pack("<I", samples) + b"data" + struct.pack("<I", len(data)) + data)
    return b"RIFF" + struct.pack("<I", len(body)) + body


class WavTest(unittest.TestCase):
    def test_header_rules(self):
        info = music.wav_info(adpcm_wav(22050))
        self.assertEqual((info["rate"], info["block_align"], info["samples"], info["duration_ms"]),
                         (22050, 256, 22050, 1000))
        good = adpcm_wav()
        for at, value in ((20, 1), (22, 2), (34, 8)):  # PCM, stereo, 8 bits
            bad = bytearray(good)
            bad[at] = value
            with self.assertRaises(ValueError):
                music.wav_info(bytes(bad))
        with self.assertRaises(ValueError):
            music.wav_info(b"RIFF\0\0\0\0WAVE")
        with self.assertRaises(ValueError):
            music.wav_info(good[:50])


class LibraryTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name) / "music"
        self.addCleanup(self.tmp.cleanup)

    def test_add_replace_remove_and_prune(self):
        wav = adpcm_wav(22050 * 3)
        cover = bytes(range(256)) * 312 + bytes(128)
        entry = music.add(self.root, wav, {"title": "One\nSong" + "長" * 40, "artist": "宇多田ヒカル"}, cover)
        tid = hashlib.sha256(wav).hexdigest()[:16]
        self.assertEqual(entry["id"], tid)
        self.assertEqual(entry["duration_s"], 3)
        self.assertLessEqual(len(entry["title"].encode()), music.TITLE_BYTES)
        self.assertNotIn("\n", entry["title"])
        self.assertEqual(os.stat(self.root).st_mode & 0o777, 0o700)
        for private in ("library.json", f"{tid}.wav", f"{entry['cover']}.rgb565"):
            self.assertEqual((self.root / private).stat().st_mode & 0o777, 0o600)

        lib = music.MusicLibrary(self.root)
        device = lib.device_json()
        self.assertEqual(device["tracks"][0]["h"], hashlib.sha256(wav).hexdigest())
        self.assertEqual(device["tracks"][0]["c"], entry["cover"])
        self.assertEqual(lib.track_file(tid)[1], len(wav))
        self.assertEqual(lib.cover(entry["cover"]), cover)
        self.assertIsNone(lib.track_file("../" + tid))
        self.assertIsNone(lib.cover("0" * 16))

        music.add(self.root, wav, {"title": "renamed"})  # same song: replaced in place
        self.assertEqual([t["title"] for t in music.read_library(self.root)], ["renamed"])
        self.assertFalse((self.root / f"{entry['cover']}.rgb565").exists())  # its cover went with it

        music.remove(self.root, tid)
        self.assertEqual(music.read_library(self.root), [])
        self.assertFalse((self.root / f"{tid}.wav").exists())
        with self.assertRaises(LookupError):
            music.remove(self.root, tid)

    def test_limits(self):
        with self.assertRaises(ValueError):
            music.add(self.root, b"RIFF", {})
        with self.assertRaises(ValueError):
            music.add(self.root, adpcm_wav(), {}, b"short cover")
        for i in range(music.MAX_TRACKS):
            music.add(self.root, adpcm_wav(1000 + i), {"title": "x" * 60, "artist": "y" * 40})
        with self.assertRaises(ValueError):
            music.add(self.root, adpcm_wav(5000), {})
        device = music.MusicLibrary(self.root).device_json()
        self.assertEqual(len(device["tracks"]), music.MAX_TRACKS)
        self.assertLessEqual(len(json.dumps(device, ensure_ascii=False, separators=(",", ":")).encode()),
                             music.LIBRARY_LIMIT)

    def test_a_file_changed_behind_the_library_is_not_served(self):
        wav = adpcm_wav()
        tid = music.add(self.root, wav, {})["id"]
        (self.root / f"{tid}.wav").write_bytes(wav + b"x")
        self.assertIsNone(music.MusicLibrary(self.root).track_file(tid))


class EndpointTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.wav = adpcm_wav(22050)
        self.cover = bytes(80000)
        self.entry = music.add(self.root, self.wav, {"title": "Song", "artist": "A"}, self.cover)
        hub = dashd.Hub("x/y", [], None)
        hub.music = music.MusicLibrary(self.root)
        server = ThreadingHTTPServer(("127.0.0.1", 0), dashd.make_handler(hub, "device-token", {}))
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()

        def stop():
            server.shutdown()
            server.server_close()
            thread.join()
        self.addCleanup(stop)
        self.address = server.server_address

    def call(self, path, token="device-token"):
        conn = http.client.HTTPConnection(*self.address, timeout=3)
        conn.request("GET", path, headers={"Authorization": "Bearer " + token})
        response = conn.getresponse()
        result = response.status, response.read(), response.getheader("Content-Type")
        conn.close()
        return result

    def test_library_track_and_cover(self):
        self.assertEqual(self.call("/api/device/music/library", token="wrong")[0], 401)
        code, raw, _ = self.call("/api/device/music/library")
        self.assertEqual(code, 200)
        tracks = json.loads(raw)["tracks"]
        self.assertEqual([(t["id"], t["t"], t["a"], t["d"], t["n"]) for t in tracks],
                         [(self.entry["id"], "Song", "A", 1, len(self.wav))])

        route = "/api/device/music/track/" + self.entry["id"]
        self.assertEqual(self.call(route, token="wrong")[0], 401)
        code, raw, kind = self.call(route)
        self.assertEqual((code, kind), (200, "audio/wav"))
        self.assertEqual(raw, self.wav)
        self.assertEqual(self.call("/api/device/music/track/" + "0" * 16)[0], 404)
        self.assertEqual(self.call("/api/device/music/track/../library.json")[0], 404)

        cover = "/api/device/music/cover/" + self.entry["cover"]
        self.assertEqual(self.call(cover, token="wrong")[0], 401)
        code, raw, _ = self.call(cover)  # no CoverStore: from disk
        self.assertEqual((code, raw), (200, self.cover))


if __name__ == "__main__":
    unittest.main()

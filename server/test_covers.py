"""Now Playing covers: the in-memory store and its two authenticated endpoints."""
import hashlib
import http.client
import threading
import unittest
from http.server import ThreadingHTTPServer

import dashd


def cover(seed):
    return bytes((seed + i) & 255 for i in range(dashd.COVER_BYTES))


class StoreTest(unittest.TestCase):
    def test_ids_lru_and_expiry(self):
        store = dashd.CoverStore("music", limit=2, ttl=100)
        a, b, c = cover(1), cover(2), cover(3)
        ida = store.put(a, now=0)
        self.assertEqual(ida, hashlib.sha256(a).hexdigest()[:16])
        self.assertEqual(store.put(a, now=0), ida)  # same pixels, same id
        idb = store.put(b, now=0)
        self.assertEqual(store.get(ida, now=1), a)  # a is now the most recent
        idc = store.put(c, now=2)
        self.assertIsNone(store.get(idb, now=3))  # the least recently used went
        self.assertEqual(store.get(ida, now=3), a)
        self.assertEqual(store.get(idc, now=3), c)
        self.assertIsNone(store.get(idc, now=103))  # expired
        self.assertIsNone(store.get("../../etc", now=3))
        self.assertIsNone(store.get(ida.upper(), now=3))
        with self.assertRaises(ValueError):
            store.put(b"short")


class EndpointTest(unittest.TestCase):
    def serve(self, covers):
        hub = dashd.Hub("x/y", [], None)
        hub.covers = covers
        server = ThreadingHTTPServer(("127.0.0.1", 0), dashd.make_handler(hub, "device-token", {}))
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()

        def stop():
            server.shutdown()
            server.server_close()
            thread.join()
        self.addCleanup(stop)

        def call(method, path, body=None, token="device-token", length=None):
            conn = http.client.HTTPConnection(*server.server_address, timeout=3)
            headers = {"Authorization": "Bearer " + token, "Content-Type": "application/octet-stream"}
            if length is not None:
                headers["Content-Length"] = str(length)
            conn.request(method, path, body=body, headers=headers)
            response = conn.getresponse()
            result = response.status, response.read(), response.getheader("Content-Type")
            conn.close()
            return result
        return call

    def test_upload_and_download(self):
        call = self.serve(dashd.CoverStore("music-token"))
        data = cover(7)
        self.assertEqual(call("POST", "/api/music/cover", data, token="device-token")[0], 401)
        self.assertEqual(call("POST", "/api/music/cover", data[:-2], token="music-token")[0], 400)
        self.assertEqual(call("POST", "/api/music/cover", data + b"xx", token="music-token")[0], 413)
        code, raw, _ = call("POST", "/api/music/cover", data, token="music-token")
        self.assertEqual(code, 200)
        cid = dashd.json.loads(raw)["id"]
        self.assertEqual(cid, hashlib.sha256(data).hexdigest()[:16])

        route = "/api/device/music/cover/" + cid
        self.assertEqual(call("GET", route, token="music-token")[0], 401)  # upload token cannot read
        code, raw, kind = call("GET", route)
        self.assertEqual((code, kind), (200, "application/octet-stream"))
        self.assertEqual(raw, data)
        self.assertEqual(call("GET", "/api/device/music/cover/" + "0" * 16)[0], 404)
        self.assertEqual(call("GET", "/api/device/music/cover/../status")[0], 404)

    def test_disabled_without_token(self):
        call = self.serve(None)
        self.assertEqual(call("POST", "/api/music/cover", cover(1), token="anything")[0], 404)
        self.assertEqual(call("GET", "/api/device/music/cover/" + "0" * 16)[0], 404)
        self.assertEqual(call("GET", "/api/device/music/cover/" + "0" * 16, token="wrong")[0], 401)


if __name__ == "__main__":
    unittest.main()

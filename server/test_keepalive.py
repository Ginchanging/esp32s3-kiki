"""HTTP/1.1 keep-alive: only the board's authenticated requests keep their connection."""
import http.client
import json
import threading
import unittest
from http.server import ThreadingHTTPServer

import dashd


class KeepAliveTest(unittest.TestCase):
    def setUp(self):
        hub = dashd.Hub("x/y", [], None)
        self.server = ThreadingHTTPServer(("127.0.0.1", 0), dashd.make_handler(hub, "device-token", {}))
        thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        thread.start()

        def stop():
            self.server.shutdown()
            self.server.server_close()
            thread.join()
        self.addCleanup(stop)

    def connect(self):
        conn = http.client.HTTPConnection(*self.server.server_address, timeout=3)
        self.addCleanup(conn.close)
        return conn

    @staticmethod
    def send(conn, method, path, token="device-token", body=None):
        headers = {"Authorization": "Bearer " + token}
        if body is not None:
            headers["Content-Type"] = "application/json"
        conn.request(method, path, body=body, headers=headers)
        response = conn.getresponse()
        response.read()
        return response

    def test_board_polls_share_one_connection(self):
        conn = self.connect()
        first = self.send(conn, "GET", "/api/device/status")
        sock = conn.sock
        second = self.send(conn, "GET", "/api/device/flights")
        third = self.send(conn, "GET", "/api/device/status")
        self.assertEqual((first.status, second.status, third.status), (200, 200, 200))
        self.assertFalse(first.will_close or second.will_close or third.will_close)
        self.assertIs(conn.sock, sock)  # http.client reconnects silently otherwise

    def test_board_post_with_read_body_stays_open(self):
        conn = self.connect()
        bad = self.send(conn, "POST", "/api/device/ota/check", body=json.dumps({"device": "?"}))
        self.assertEqual(bad.status, 400)  # the body was read, so the connection is clean
        self.assertFalse(bad.will_close)
        self.assertEqual(self.send(conn, "GET", "/api/device/status").status, 200)

    def test_others_are_closed(self):
        cases = [
            ("GET", "/api/device/status", "wrong", None, 401),
            ("GET", "/healthz", "device-token", None, 200),
            ("POST", "/api/agent/report", "agent", json.dumps({"cpu": 1}), 401),
            ("POST", "/api/device/mi", "wrong", json.dumps({"dev": "lamp", "on": True}), 401),
        ]
        for method, path, token, body, code in cases:
            with self.subTest(path=path, token=token):
                response = self.send(self.connect(), method, path, token, body)
                self.assertEqual(response.status, code)
                self.assertTrue(response.will_close)
                self.assertEqual(response.getheader("Connection"), "close")

    def test_unread_body_closes_even_for_the_board(self):
        # No Mi Home configured: the handler answers before reading the body,
        # so the leftover bytes must never be parsed as the next request.
        response = self.send(self.connect(), "POST", "/api/device/mi",
                             body=json.dumps({"dev": "lamp", "on": True}))
        self.assertEqual(response.status, 404)
        self.assertTrue(response.will_close)


if __name__ == "__main__":
    unittest.main()

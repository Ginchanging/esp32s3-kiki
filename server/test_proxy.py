"""Offline tests for the proxy monitor, telemetry contract and private config sync."""

import copy
import datetime
import http.client
import json
import os
import sys
import tempfile
import threading
import unittest
from http.server import ThreadingHTTPServer
from pathlib import Path
from unittest.mock import patch

import dashd
import proxy

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import sync_proxy_config

EXAMPLE = json.loads((ROOT / "server/proxy.example.json").read_text())
REPORT = {
    "schema": 1, "reported_at": 1, "name": "AWS-Oregon", "exit_ip": "203.0.113.10",
    "xray_ok": True, "listen_443": True, "xray_err": -1, "conns": 4, "peers": 2,
    "rx_bps": 256000, "tx_bps": 1000, "month_mb": 18841, "quota_gb": 1024,
    "cpu_pct": 6.2, "mem_pct": 31.5, "disk_pct": 24, "uptime_s": 864200,
    "targets": [
        {"name": name, "group": group, "st": "ok", "code": 200, "ms": 42}
        for name, group, *_ in proxy.TARGETS
    ],
}


class ProcAndLedgerTest(unittest.TestCase):
    def test_tcp(self):
        text = """  sl  local_address rem_address   st
      0: 00000000:01BB 00000000:0000 0A
      1: 0100007F:01BB 0A7100CB:A700 01
      2: 0100007F:01BB 0A7100CB:A701 01
      3: 0100007F:01BB 076433C6:A702 01
      4: 0100007F:A703 0A7100CB:01BB 01
      5: 0100007F:01BB 0A7100CB:A704 06
      6: 0100007F:01BB invalid 01
        """
        self.assertEqual(proxy.parse_proc_net_tcp(text), (True, 3, {"203.0.113.10", "198.51.100.7"}))
        text6 = """0: 00000000000000000000000000000000:01BB 00000000000000000000000000000000:0000 0A
        1: 00000000000000000000000001000000:01BB B80D0120000000000000000001000000:A701 01
        2: 00000000000000000000000001000000:01BB 0000000000000000FFFF00000A7100CB:A702 01
        """
        self.assertEqual(proxy.parse_proc_net_tcp(text6, ipv6=True), (True, 2, {"2001:db8::1", "203.0.113.10"}))

    def test_network_interface(self):
        def line(name, rx, tx):
            return f"{name}: {rx} 0 0 0 0 0 0 0 {tx} 0 0 0 0 0 0 0"

        text = "\n".join(line(name, rx, tx) for name, rx, tx in [
            ("lo", 900, 500), ("docker0", 400, 80), ("veth1", 400, 80), ("br-demo", 400, 80),
            ("ens5", 70, 20), ("eth0", 200, 80),
        ]) + "\ninvalid: 1 2 3"
        self.assertEqual(proxy.parse_proc_net_dev(text), ("eth0", 200, 80))
        self.assertEqual(proxy.parse_proc_net_dev(text, "ens5"), ("ens5", 70, 20))
        self.assertEqual(proxy.parse_proc_net_dev(text, "missing"), ("", 0, 0))

    def test_ledger_rollover_reboot_and_permissions(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "traffic.json"
            today = datetime.datetime(2026, 12, 9, 15, 59, tzinfo=datetime.timezone.utc)
            now = today.timestamp()
            clock = lambda: now
            ledger = proxy.TrafficLedger(path, reset_day=10, clock=clock)
            mib = 1024 * 1024
            self.assertEqual(ledger.update(8 * mib, 0, "ens5"), 0)
            self.assertEqual(ledger.update(9 * mib, mib, "ens5"), 2)
            other = proxy.TrafficLedger(path, reset_day=10, clock=clock)
            self.assertEqual(other.month_mb, 2)
            self.assertEqual(other.update(mib, mib, "ens5"), 3)
            self.assertEqual(other.update(80 * mib, 0, "eth0"), 3)
            now += 60  # Dec 10 00:00 in UTC+8, even though it is Dec 9 in UTC
            self.assertEqual(other.update(81 * mib, 0, "eth0"), 0)
            self.assertEqual(other.update(83 * mib, 0, "eth0"), 2)
            self.assertEqual(json.loads(path.read_text())["period"], "2026-12")
            self.assertEqual(path.stat().st_mode & 0o777, 0o600)
            self.assertEqual(os.listdir(temp), ["traffic.json"])
            with patch.object(proxy, "write_private_json", side_effect=OSError):
                with self.assertRaises(OSError):
                    other.update(84 * mib, 0, "eth0")
            self.assertEqual(other.update(85 * mib, 0, "eth0"), 4)


class ProxyHubTest(unittest.TestCase):
    def setUp(self):
        self.now = 1796041980
        self.aws = dict(tcp_ok=True, tcp_ms=148, tls_ok=True, tls_ms=296, tls_code=200)
        self.transit = True, 24
        self.hub = proxy.ProxyHub(EXAMPLE["hub"], "proxy-token", lambda: self.now,
                                 lambda *_: self.aws, lambda *_: self.transit)
        self.report = copy.deepcopy(REPORT)

    def kinds(self):
        return [event["kind"] for event in self.hub.snapshot()["events"]]

    def test_server_cpu_history_keeps_minute_peaks_for_last_hour(self):
        self.hub.accept_report({**REPORT, "cpu_pct": 32})
        self.now += 20
        self.hub.accept_report({**REPORT, "cpu_pct": 12})
        self.assertEqual(self.hub.server_status()["cpu_hist"], [32])
        for sample in range(1, 61):
            self.now += 60
            self.hub.accept_report({**REPORT, "cpu_pct": sample})
        self.assertEqual(self.hub.server_status()["cpu_hist"], list(range(1, 61)))
        self.now += 3600
        self.assertEqual(self.hub.server_status()["cpu_hist"], [])

    def test_quiet_baseline_and_timeout(self):
        self.assertFalse(self.hub.snapshot()["aws"]["ever_reported"])
        self.hub.probe_once()
        self.hub.accept_report(self.report)
        self.assertEqual(self.kinds(), [])
        aws = self.hub.snapshot()["aws"]
        self.assertEqual(aws["reported_at"], self.now)
        self.assertTrue(aws["online"] and aws["ip_match"])
        self.now += 90
        self.hub.check_timeouts()
        self.assertTrue(self.hub.snapshot()["aws"]["online"])
        self.now += 1
        self.hub.check_timeouts()
        self.hub.check_timeouts()
        self.assertFalse(self.hub.snapshot()["aws"]["online"])
        self.assertEqual(self.kinds(), ["aws_down"])
        self.hub.accept_report(self.report)
        self.assertEqual(self.kinds(), ["aws_down", "aws_up"])

    def test_probe_debounce_history_and_recovery(self):
        self.hub.probe_once()
        self.aws.update(tls_ok=False, tls_ms=0, tls_code=0)
        self.transit = False, 0
        self.hub.probe_once()
        self.assertEqual(self.kinds(), [])
        self.assertEqual(self.hub.snapshot()["health"], "warn")
        self.assertEqual(self.hub.snapshot()["transits"][0]["ok_pct"], 50)
        self.aws.update(tls_ok=True, tcp_ms=171)
        self.transit = True, 37
        self.hub.probe_once()
        self.assertEqual(self.hub.snapshot()["hub_probe"]["rtt_hist"], [171])
        self.now += 60
        self.aws.update(tcp_ok=False, tls_ok=False, tcp_ms=0)
        self.transit = False, 0
        self.hub.probe_once()
        self.assertEqual(self.kinds(), [])
        self.hub.probe_once()
        self.assertEqual(self.kinds(), ["link_down", "transit_down"])
        self.assertEqual(self.hub.snapshot()["hub_probe"]["rtt_hist"], [171, 0])
        self.assertEqual(self.hub.snapshot()["health"], "fail")
        self.aws.update(tcp_ok=True, tls_ok=True, tcp_ms=36)
        self.transit = True, 23
        self.hub.probe_once()
        self.assertEqual(self.kinds(), ["link_down", "transit_down", "link_up", "transit_up"])
        for _ in range(61):
            self.now += 60
            self.hub.probe_once()
        self.assertEqual(len(self.hub.snapshot()["hub_probe"]["rtt_hist"]), 60)
        self.assertEqual(self.hub.snapshot()["transits"][0]["ok_pct"], 100)

    def test_report_debounce_and_monotonic_ring(self):
        self.report.update(exit_ip="198.51.100.7", xray_ok=False)
        for target in self.report["targets"]:
            if target["name"] in proxy.CORE_API:
                target["st"] = "fail"
        self.hub.accept_report(self.report)
        self.assertEqual(self.kinds(), ["ip_drift"])
        self.hub.accept_report(self.report)
        self.assertEqual(self.kinds(), ["ip_drift", "xray_down", "ai_down"])
        self.report["exit_ip"] = ""
        self.hub.accept_report(self.report)
        self.assertEqual(self.kinds(), ["ip_drift", "xray_down", "ai_down"])
        self.hub.accept_report(REPORT)
        events = self.hub.snapshot()["events"]
        self.assertEqual(self.kinds(), ["ip_drift", "xray_down", "ai_down", "xray_up", "ip_ok", "ai_up"])
        self.assertEqual([e["id"] for e in events], list(range(self.now*1000, self.now*1000+6)))
        self.assertEqual(self.hub.snapshot()["health"], "ok")
        self.now -= 1
        self.report["exit_ip"] = "198.51.100.7"
        self.hub.accept_report(self.report)
        self.assertEqual(len(self.kinds()), 6)
        self.assertEqual(self.hub.snapshot()["events"][-1]["id"], events[-1]["id"]+1)

    def test_validation_and_classification(self):
        for key, value in (("schema", True), ("cpu_pct", float("inf")), ("mem_pct", True),
                           ("exit_ip", "not-ip"), ("rx_bps", -1), ("quota_gb", "1024"), ("xray_err", -2),
                           ("targets", [{"group": [], "st": "ok"}])):
            with self.subTest(key=key):
                with self.assertRaises(ValueError):
                    self.hub.accept_report({**REPORT, key: value})
        self.assertIsNone(self.hub.report)
        self.hub.accept_report({**REPORT, "exit_ip": "2001:0db8::1", "cpu_pct": 101, "disk_pct": -5})
        aws = self.hub.snapshot()["aws"]
        self.assertEqual((aws["exit_ip"], aws["cpu_pct"], aws["disk_pct"]), ("2001:db8::1", 100, 0))
        for index, status, header, expected in [
            (0, 401, None, "ok"), (0, 429, None, "warn"), (1, 403, "challenge", "warn"),
            (1, 403, None, "fail"), (1, 308, None, "ok"), (2, 400, None, "ok"),
            (3, 404, None, "ok"), (4, 404, None, "warn"), (5, 503, None, "fail"),
        ]:
            with patch.object(proxy, "https_sample", return_value=(status, header, b"")):
                self.assertEqual(proxy.sample_target(proxy.TARGETS[index])["st"], expected)
        with patch.object(proxy, "https_sample", side_effect=TimeoutError):
            result = proxy.sample_target(proxy.TARGETS[0])
            self.assertEqual((result["st"], result["code"]), ("fail", 0))


class ProxyHTTPTest(unittest.TestCase):
    def setUp(self):
        self.names = ["hub", "gcp", "codex"]
        self.hub = dashd.Hub("x/y", self.names, None)
        handler = dashd.make_handler(self.hub, "device-token", {})
        self.server = ThreadingHTTPServer(("127.0.0.1", 0), handler)
        thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        thread.start()
        self.addCleanup(thread.join)
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        self.conn = http.client.HTTPConnection(*self.server.server_address, timeout=3)
        self.addCleanup(self.conn.close)

    def send(self, path, token, body=None):
        method = "POST" if body is not None else "GET"
        self.conn.request(method, path, body=body, headers={"Authorization": f"Bearer {token}"})
        resp = self.conn.getresponse()
        data = resp.read()
        self.assertEqual(len(data), int(resp.getheader("Content-Length")))
        return resp, data

    def test_auth_and_keep_alive(self):
        device, report = "/api/device/proxy", "/api/proxy/report"
        body = json.dumps(REPORT)
        self.assertEqual(self.send(report, "proxy-token", body)[0].status, 404)
        self.assertEqual(self.send(device, "proxy-token")[0].status, 401)
        resp, data = self.send(device, "device-token")
        sock = self.conn.sock
        self.assertFalse(resp.will_close)
        self.assertEqual(json.loads(data), {"schema": 1, "configured": False})
        self.assertEqual(self.send("/api/device/status", "device-token")[0].status, 200)
        self.assertIs(self.conn.sock, sock)
        self.hub.proxy = proxy.ProxyHub(EXAMPLE["hub"], "")
        self.assertEqual(self.send(report, "proxy-token", body)[0].status, 404)
        self.hub.proxy.token = "proxy-token"
        self.assertEqual(self.send(report, "device-token", body)[0].status, 401)
        for invalid in ("{}", "{", "0", " " * (16*1024) + body):
            self.assertEqual(self.send(report, "proxy-token", invalid)[0].status, 400)
        self.assertEqual(self.send(report, "proxy-token", body)[0].status, 200)
        resp, data = self.send(device, "device-token")
        self.assertEqual(resp.status, 200)
        self.assertFalse(resp.will_close)
        self.assertTrue(json.loads(data)["aws"]["online"])
        self.assertLessEqual(len(data), 8192)

    def test_status_appends_aws_and_uses_proxy_alerts(self):
        def status():
            resp, data = self.send("/api/device/status", "device-token")
            self.assertEqual(resp.status, 200)
            self.assertLessEqual(len(data), 8192)
            return json.loads(data)

        self.assertEqual([s["name"] for s in status()["servers"]], self.names)
        now = 1796041980
        config = {**EXAMPLE["hub"], "enabled": False}
        self.hub.proxy = proxy.ProxyHub(config, "proxy-token", lambda: now)
        self.assertEqual(len(status()["servers"]), 3)
        self.hub.proxy = proxy.ProxyHub(EXAMPLE["hub"], "proxy-token", lambda: now)
        pending = status()["servers"]
        self.assertEqual([s["name"] for s in pending], self.names + ["AWS-Oregon"])
        self.assertEqual(pending[-1], {"name": "AWS-Oregon", "reported_at": 0, "online": False,
                                      "services": [], "cpu_hist": []})
        for overrides, xray_ok in (({}, True), ({"xray_ok": False}, False), ({"listen_443": False}, False)):
            body = json.dumps({**REPORT, "name": "untrusted label", **overrides})
            self.assertEqual(self.send("/api/proxy/report", "proxy-token", body)[0].status, 200)
            aws = status()["servers"][-1]
            self.assertTrue(aws["online"])
            self.assertEqual(aws["name"], "AWS-Oregon")
            self.assertEqual(aws["reported_at"], now)
            self.assertEqual(aws["services"], [{"name": "Xray", "ok": xray_ok}])
            self.assertEqual(aws["cpu_hist"], [6])
            for key in ("cpu_pct", "mem_pct", "disk_pct", "uptime_s"):
                self.assertEqual(aws[key], REPORT[key])
            self.assertNotIn("exit_ip", aws)

        now += 90
        self.assertTrue(status()["servers"][-1]["online"])
        now += 1
        self.assertFalse(status()["servers"][-1]["online"])
        self.assertEqual(status()["events"], [])
        self.assertEqual(self.send("/api/proxy/report", "proxy-token", json.dumps(REPORT))[0].status, 200)
        recovered = status()
        self.assertTrue(recovered["servers"][-1]["online"])
        self.assertEqual(recovered["events"], [])
        _, data = self.send("/api/device/proxy", "device-token")
        kinds = [e["kind"] for e in json.loads(data)["events"]]
        self.assertEqual(kinds.count("aws_down"), 1)
        self.assertEqual(kinds.count("aws_up"), 1)

    def test_budget_over_http_preserves_newest(self):
        probe = proxy.ProxyHub(EXAMPLE["hub"], "proxy-token")
        self.hub.proxy = probe
        wire = probe.snapshot()
        wire["hub_probe"]["rtt_hist"] = [60000] * 60
        wire["events"] = [{"id": i, "detail": "澳"*1400} for i in range(3)]
        with patch.object(probe, "snapshot", side_effect=lambda: proxy.bounded_snapshot(copy.deepcopy(wire))):
            resp, data = self.send("/api/device/proxy", "device-token")
        self.assertEqual(resp.status, 200)
        self.assertLessEqual(len(data), 8192)
        obj = json.loads(data)
        self.assertEqual(len(obj["hub_probe"]["rtt_hist"]), 15)
        self.assertEqual([event["id"] for event in obj["events"]], [2])
        wire["events"][-1]["detail"] *= 3
        with self.assertRaisesRegex(ValueError, "wire budget exceeded"):
            proxy.bounded_snapshot(wire)


class SyncTest(unittest.TestCase):
    def test_profile_extracts_only_monitoring_fields(self):
        yaml = """
proxies:
- name: 🇺🇸 AWS-Oregon
  server: 203.0.113.10
  port: 443
  servername: aws.amazon.com
  uuid: ignored
  reality-opts:
    public-key: ignored
    short-id: ignored
    server: unused.example.com
- name: 'pro-香港-01'
  server: transit-hk.example.com # example
  port: 443
  password: ignored
proxy-providers:
  example:
    url: https://subscribe.example.com/config
"""
        hub, agent = sync_proxy_config.configurations(
            yaml, "AWS-Oregon", ["pro-香港-01"], 1024, 1, EXAMPLE["agent"]["hub_url"])
        self.assertEqual(hub["aws"]["host"], "203.0.113.10")
        self.assertEqual(hub["transits"][0]["host"], "transit-hk.example.com")
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            sync_proxy_config.write_configs(directory, hub, agent)
            token = (directory / "proxy_token").read_text()
            sync_proxy_config.write_configs(directory, hub, agent)
            self.assertEqual((directory / "proxy_token").read_text(), token)
            for path in directory.iterdir():
                self.assertEqual(path.stat().st_mode & 0o777, 0o600)
                self.assertNotIn("ignored", path.read_text())
                self.assertNotIn("subscribe.example.com", path.read_text())


if __name__ == "__main__":
    unittest.main()

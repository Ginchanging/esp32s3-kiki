"""Server-side TCP/TLS probes and AWS exit telemetry. No proxy client is involved."""

import calendar
import datetime
import http.client
import ipaddress
import json
import math
import os
import re
import socket
import ssl
import subprocess
import tempfile
import threading
import time
from collections import deque
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from urllib.parse import urlsplit

CN_TZ = datetime.timezone(datetime.timedelta(hours=8))
HUB_CN = "esp-dash.local"
REPORT_PATH = "/api/proxy/report"
WIRE_LIMIT = 8192
AWS_WINDOW_S = 90
HISTORY_MINUTES = 60

TARGETS = (
    ("OpenAI", "ai", "https://api.openai.com/v1/models", (200, 401), (429,)),
    ("ChatGPT", "ai", "https://chatgpt.com/", (200, 301, 302, 307, 308), ()),
    ("Claude", "ai", "https://api.anthropic.com/v1/models", (200, 400, 401), (429,)),
    ("Gemini", "ai", "https://generativelanguage.googleapis.com/", (200, 301, 302, 401, 404), (429,)),
    ("Netflix", "stream", "https://www.netflix.com/title/81280792", (200, 301, 302), (403, 404)),
    ("Disney+", "stream", "https://www.disneyplus.com/", (200, 301, 302), (403,)),
)
CORE_API = {"OpenAI", "Claude", "Gemini"}
TRANSITIONS = {
    "aws": (1, "aws_down", "aws_up", "err"),
    "xray": (2, "xray_down", "xray_up", "err"),
    "ip": (1, "ip_drift", "ip_ok", "err"),
    "link": (2, "link_down", "link_up", "err"),
    "ai": (2, "ai_down", "ai_up", "err"),
    "transit": (2, "transit_down", "transit_up", "warn"),
}


def checked_text(value, limit):
    if (not isinstance(value, str) or not value.strip() or
            any(ord(c) < 32 or ord(c) == 127 for c in value) or
            len(value.encode("utf-8")) > limit):
        raise ValueError("invalid text")
    return value


def checked_host(value):
    value = checked_text(value, 128)
    if not re.fullmatch(r"[A-Za-z0-9.:-]+", value):
        raise ValueError("invalid host")
    return value


def checked_ip(value):
    if not isinstance(value, str) or len(value) > 45 or "%" in value:
        raise ValueError("invalid IP")
    return str(ipaddress.ip_address(value))


def checked_int(value, low, high):
    if type(value) is not int or not low <= value <= high:
        raise ValueError("invalid integer")
    return value


def percent(value):
    if type(value) not in (int, float) or (type(value) is float and not math.isfinite(value)):
        raise ValueError("invalid percentage")
    return float(min(100, max(0, value)))


def check_hub_config(config):
    if not isinstance(config, dict) or type(config.get("enabled", True)) is not bool:
        raise ValueError("invalid proxy configuration")
    aws = config.get("aws")
    if not isinstance(aws, dict):
        raise ValueError("missing AWS node")
    transits = config.get("transits", [])
    if not isinstance(transits, list):
        raise ValueError("invalid transit list")
    entries = []
    for node in transits[:6]:
        if not isinstance(node, dict):
            raise ValueError("invalid transit region")
        region = checked_text(node.get("region"), 4)
        if not re.fullmatch(r"[A-Za-z0-9]{2,4}", region):
            raise ValueError("invalid transit region")
        entries.append({
            "name": checked_text(node.get("name"), 27), "region": region,
            "host": checked_host(node.get("host")), "port": checked_int(node.get("port"), 1, 65535),
        })
    period = config.get("probe_period_s", 30)
    if type(period) is not int:
        raise ValueError("invalid probe period")
    return {
        "enabled": config.get("enabled", True),
        "name": checked_text(config.get("name", "AWS-Oregon"), 23),
        "aws": {
            "host": checked_host(aws.get("host")), "port": checked_int(aws.get("port", 443), 1, 65535),
            "sni": checked_host(aws.get("sni")), "expected_ip": checked_ip(aws.get("expected_ip")),
            "quota_gb": checked_int(aws.get("quota_gb", 1024), 1, 1048576),
        },
        "probe_period_s": max(15, min(300, period)),
        "transits": entries,
    }


def hub_address(url):
    parts = urlsplit(url)
    if (parts.scheme != "https" or not parts.hostname or parts.username is not None or
            parts.path not in ("", "/") or parts.query or parts.fragment or parts.port == 0):
        raise ValueError("invalid hub HTTPS URL")
    return checked_host(parts.hostname), parts.port or 443


def check_agent_config(config):
    if not isinstance(config, dict):
        raise ValueError("invalid proxy agent configuration")
    url = checked_text(config.get("hub_url"), 180)
    hub_address(url)
    service = checked_text(config.get("xray_service", "xray"), 64)
    if not re.fullmatch(r"[A-Za-z0-9_.@][A-Za-z0-9_.@-]*", service):
        raise ValueError("invalid service name")
    return {
        "name": checked_text(config.get("name", "AWS-Oregon"), 23),
        "hub_url": url,
        "period_s": checked_int(config.get("period_s", 20), 5, 60),
        "target_period_s": checked_int(config.get("target_period_s", 300), 30, 3600),
        "ip_period_s": checked_int(config.get("ip_period_s", 300), 60, 3600),
        "expected_ip": checked_ip(config.get("expected_ip")),
        "xray_service": service,
        "xray_port": checked_int(config.get("xray_port", 443), 1, 65535),
        "iface": checked_text(config.get("iface", "auto"), 32),
        "quota_gb": checked_int(config.get("quota_gb", 1024), 1, 1048576),
        "reset_day": checked_int(config.get("reset_day", 1), 1, 31),
    }


def parse_proc_net_tcp(text, port=443, ipv6=False):
    listening, established, peers = False, 0, set()
    wanted = f"{port:04X}"
    for line in text.splitlines():
        fields = line.split()
        if len(fields) < 4 or fields[1].rpartition(":")[2] != wanted:
            continue
        if fields[3] == "0A":
            listening = True
        elif fields[3] == "01":
            remote, _, _ = fields[2].partition(":")
            if len(remote) != (32 if ipv6 else 8):
                continue
            try:
                # procfs prints each 32-bit word in native order. Lightsail uses little endian.
                packed = b"".join(bytes.fromhex(remote[i:i + 8])[::-1] for i in range(0, len(remote), 8))
                addr = ipaddress.ip_address(packed)
            except ValueError:
                continue
            if ipv6:
                addr = addr.ipv4_mapped or addr
            peers.add(str(addr))
            established += 1
    return listening, established, peers


def parse_proc_net_dev(text, iface="auto"):
    best = ("", 0, 0)
    for line in text.splitlines():
        name, colon, values = line.partition(":")
        name = name.strip()
        if not colon or (iface != "auto" and name != iface):
            continue
        if iface == "auto" and (name == "lo" or name.startswith(("docker", "veth", "br-"))):
            continue
        fields = values.split()
        if len(fields) < 16:
            continue
        try:
            rx, tx = int(fields[0]), int(fields[8])
        except ValueError:
            continue
        if min(rx, tx) >= 0 and (not best[0] or rx + tx > best[1] + best[2]):
            best = name, rx, tx
    return best


def write_private_json(path, data):
    """Replace atomically with a mode-0600 file, even if the destination already exists."""
    f = tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", dir=path.parent, delete=False)
    tmp = Path(f.name)
    try:
        with f:
            json.dump(data, f, ensure_ascii=False, separators=(",", ":"))
            f.write("\n")
        tmp.replace(path)
    finally:
        tmp.unlink(missing_ok=True)


def counter_delta(current, previous):
    return current - previous if current >= previous else current


class TrafficLedger:
    def __init__(self, path, quota_gb=1024, reset_day=1, clock=time.time):
        self.path = Path(path) if path is not None else None
        self.quota_gb, self.reset_day, self.clock = quota_gb, reset_day, clock
        self.data = None
        if self.path:
            try:
                saved = json.loads(self.path.read_text())
                if (isinstance(saved, dict) and re.fullmatch(r"[0-9]{4}-[0-9]{2}", str(saved.get("period"))) and
                        all(type(saved.get(key)) is int and saved[key] >= 0
                            for key in ("rx", "tx", "last_rx", "last_tx"))):
                    self.data = saved
            except (OSError, ValueError):
                pass

    def update(self, rx, tx, iface=""):
        date = datetime.datetime.fromtimestamp(self.clock(), CN_TZ).date()
        day = min(self.reset_day, calendar.monthrange(date.year, date.month)[1])
        if date.day < day:
            date = date.replace(day=1) - datetime.timedelta(days=1)
        period = date.strftime("%Y-%m")
        previous = self.data
        switched = previous and iface and previous.get("iface", iface) != iface
        if previous is None or switched:
            # Start at the first observed counter and keep the month's total across an interface change.
            rx_delta = tx_delta = 0
        else:
            rx_delta = counter_delta(rx, previous["last_rx"])
            tx_delta = counter_delta(tx, previous["last_tx"])
        same_period = previous is not None and previous["period"] == period
        next_data = {
            "period": period, "rx": previous["rx"] + rx_delta if same_period else 0,
            "tx": previous["tx"] + tx_delta if same_period else 0,
            "last_rx": rx, "last_tx": tx,
        }
        if iface:
            next_data["iface"] = iface
        if self.path and next_data != previous:
            write_private_json(self.path, next_data)
        self.data = next_data
        return self.month_mb

    @property
    def month_mb(self):
        if not self.data:
            return 0
        return (self.data["rx"] + self.data["tx"]) // (1024 * 1024)


def elapsed_ms(start):
    return max(1, min(60000, round((time.monotonic() - start) * 1000)))


def probe_tcp(host, port, timeout=3.0):
    start = time.monotonic()
    try:
        with socket.create_connection((host, port), timeout=timeout):
            return True, elapsed_ms(start)
    except OSError:
        return False, 0


def probe_aws(host, port, sni, timeout=4.0):
    result = {"tcp_ok": False, "tcp_ms": 0, "tls_ok": False, "tls_ms": 0, "tls_code": 0}
    start = time.monotonic()
    try:
        with socket.create_connection((host, port), timeout=timeout) as raw:
            result.update(tcp_ok=True, tcp_ms=elapsed_ms(start))
            tls_start = time.monotonic()
            with ssl.create_default_context().wrap_socket(raw, server_hostname=sni) as conn:
                conn.sendall(f"HEAD / HTTP/1.1\r\nHost: {sni}\r\nConnection: close\r\n\r\n".encode("ascii"))
                with conn.makefile("rb") as reply:
                    line = reply.readline(2048)
                match = re.fullmatch(rb"HTTP/1\.[01] ([1-5][0-9]{2})(?: [^\r\n]*)?\r?\n", line)
                code = int(match[1]) if match else 0
                result.update(tls_ok=200 <= code < 500, tls_ms=elapsed_ms(tls_start), tls_code=code)
    except OSError:
        pass
    return result


def check_report(payload):
    if not isinstance(payload, dict) or type(payload.get("schema")) is not int or payload["schema"] != 1:
        raise ValueError("invalid report schema")
    checked_int(payload.get("reported_at"), 0, (1 << 53) - 1)
    result = {"name": checked_text(payload.get("name"), 23)}
    exit_ip = payload.get("exit_ip")
    result["exit_ip"] = "" if exit_ip == "" else checked_ip(exit_ip)
    for key in ("xray_ok", "listen_443"):
        value = payload.get(key)
        if type(value) is not bool:
            raise ValueError("invalid Xray status")
        result[key] = value
    for key, low, high in (
        ("xray_err", -1, 9999), ("conns", 0, 65535), ("peers", 0, 65535),
        ("rx_bps", 0, 4294967295), ("tx_bps", 0, 4294967295), ("month_mb", 0, 4294967295),
        ("quota_gb", 1, 1048576), ("uptime_s", 0, 4102444800),
    ):
        result[key] = checked_int(payload.get(key), low, high)
    for key in ("cpu_pct", "mem_pct", "disk_pct"):
        result[key] = percent(payload.get(key))
    targets = payload.get("targets")
    if not isinstance(targets, list) or len(targets) > len(TARGETS):
        raise ValueError("invalid target list")
    result["targets"] = []
    seen = set()
    for row in targets:
        if not isinstance(row, dict) or row.get("group") not in ("ai", "stream") or row.get("st") not in ("ok", "warn", "fail"):
            raise ValueError("invalid target state")
        name = checked_text(row.get("name"), 15)
        if name in seen:
            raise ValueError("duplicate target")
        seen.add(name)
        code = checked_int(row.get("code"), 0, 599)
        if 0 < code < 100:
            raise ValueError("invalid HTTP status")
        result["targets"].append({
            "name": name, "group": row["group"], "st": row["st"], "code": code,
            "ms": checked_int(row.get("ms"), 0, 60000),
        })
    return result


def bounded_snapshot(wire):
    while len(json.dumps(wire, ensure_ascii=False, separators=(",", ":")).encode()) > WIRE_LIMIT:
        history, events = wire["hub_probe"]["rtt_hist"], wire["events"]
        if len(history) > 15:
            del history[:len(history) // 2]
        elif len(events) > 1:
            del events[0]
        else:
            raise ValueError("proxy wire budget exceeded")
    return wire


def keep_minute_peak(history, minute, value):
    if history and history[-1][0] == minute:
        history[-1] = (minute, max(history[-1][1], value))
    else:
        history.append((minute, value))


class ProxyHub:
    def __init__(self, config, token, clock=time.time, probe_aws_fn=None, probe_tcp_fn=None):
        config = check_hub_config(config)
        self.enabled = config["enabled"]
        self.name, self.aws, self.transits = config["name"], config["aws"], config["transits"]
        self.token, self.clock, self.period = token, clock, config["probe_period_s"]
        self.probe_aws = probe_aws_fn or probe_aws
        self.probe_tcp = probe_tcp_fn or probe_tcp
        self.lock = threading.Lock()
        self.report = None
        self.hub_probe = {"at": 0, "tcp_ok": False, "tcp_ms": 0, "tls_ok": False, "tls_ms": 0, "tls_code": 0}
        self.transit_results = [
            {"name": n["name"], "reg": n["region"], "ok": False, "ms": 0, "ok_pct": 0}
            for n in self.transits
        ]
        self.history = deque(maxlen=HISTORY_MINUTES)
        self.cpu_history = deque(maxlen=HISTORY_MINUTES)
        self.transit_samples = [deque(maxlen=20) for _ in self.transits]
        self.active = set()
        self.streak = dict.fromkeys(TRANSITIONS, 0)
        self.events = deque(maxlen=6)
        self.last_event_id = 0

    def _observe(self, key, bad, now, detail):
        threshold, down, up, level = TRANSITIONS[key]
        if bad:
            if key in self.active:
                return
            self.streak[key] += 1
            if self.streak[key] < threshold:
                return
            self.active.add(key)
        else:
            self.streak[key] = 0
            if key not in self.active:
                return  # establish a quiet healthy baseline
            self.active.remove(key)
        self.last_event_id = max(int(now * 1000), self.last_event_id + 1)
        # The two IPs also have full-length fields on the wire. Keep event text within its C field.
        detail = detail.encode("utf-8")[:63].decode("utf-8", "ignore")
        self.events.append({"id": self.last_event_id, "at": int(now), "kind": down if bad else up,
                            "lvl": level if bad else "ok", "detail": detail})

    def _check_timeouts(self, now):
        if self.report and int(now) - self.report["reported_at"] > AWS_WINDOW_S:
            self._observe("aws", True, now, self.name)
            self.streak["xray"] = self.streak["ai"] = 0

    def check_timeouts(self):
        with self.lock:
            self._check_timeouts(self.clock())

    def accept_report(self, payload):
        report = check_report(payload)
        with self.lock:
            now = self.clock()
            self._check_timeouts(now)
            report["reported_at"] = int(now)
            self.report = report
            keep_minute_peak(self.cpu_history, report["reported_at"] // 60, round(report["cpu_pct"]))
            self._observe("aws", False, now, self.name)
            self._observe("xray", not (report["xray_ok"] and report["listen_443"]),
                          now, f"xray/{self.aws['port']}")
            expected_ip = self.aws["expected_ip"]
            exit_ip = report["exit_ip"]
            if exit_ip:
                self._observe("ip", exit_ip != expected_ip, now, f"{expected_ip} -> {exit_ip}")
            core = {t["name"]: t["st"] for t in report["targets"] if t["group"] == "ai" and t["name"] in CORE_API}
            if core.keys() == CORE_API:
                self._observe("ai", all(state == "fail" for state in core.values()), now, "OpenAI/Claude/Gemini")
            else:
                self.streak["ai"] = 0
                if any(state != "fail" for state in core.values()):
                    self._observe("ai", False, now, "OpenAI/Claude/Gemini")

    def probe_once(self):
        with ThreadPoolExecutor(max_workers=8) as pool:
            aws = pool.submit(self.probe_aws, self.aws["host"], self.aws["port"], self.aws["sni"])
            transits = [pool.submit(self.probe_tcp, n["host"], n["port"]) for n in self.transits]
            probe = aws.result()
            results = [future.result() for future in transits]
        with self.lock:
            now = self.clock()
            self._check_timeouts(now)
            self.hub_probe = {**probe, "at": int(now)}
            minute = int(now) // 60
            rtt = probe["tcp_ms"] if probe["tcp_ok"] else 0
            keep_minute_peak(self.history, minute, rtt)
            for sample, node, (ok, ms) in zip(self.transit_samples, self.transit_results, results):
                sample.append(ok)
                node.update(ok=ok, ms=ms if ok else 0, ok_pct=round(100 * sum(sample) / len(sample)))
            self._observe("link", not (probe["tcp_ok"] and probe["tls_ok"]), now,
                          "TLS fail" if probe["tcp_ok"] else "TCP fail")
            if results:
                up = sum(ok for ok, _ in results)
                self._observe("transit", up == 0, now, f"{up}/{len(results)}")

    def server_status(self):
        """Project the validated AWS report onto the regular server-card fields."""
        with self.lock:
            now = self.clock()
            self._check_timeouts(now)
            report = self.report
            if report is None:
                return {"name": self.name, "reported_at": 0, "online": False, "services": [], "cpu_hist": []}
            cutoff = int(now) // 60 - HISTORY_MINUTES
            return {
                **{key: report[key] for key in ("reported_at", "cpu_pct", "mem_pct", "disk_pct", "uptime_s")},
                "name": self.name,
                "online": "aws" not in self.active,
                "services": [{"name": "Xray", "ok": report["xray_ok"] and report["listen_443"]}],
                "cpu_hist": [cpu for minute, cpu in self.cpu_history if minute > cutoff],
            }

    def snapshot(self):
        if not self.enabled:
            return {"schema": 1, "configured": False}
        with self.lock:
            now = self.clock()
            self._check_timeouts(now)
            report = self.report
            expected_ip = self.aws["expected_ip"]
            aws = {
                "reported_at": 0, "exit_ip": "", "xray_ok": False, "listen_443": False,
                "xray_err": -1, "conns": 0, "peers": 0, "rx_bps": 0, "tx_bps": 0, "month_mb": 0,
                "quota_gb": self.aws["quota_gb"], "cpu_pct": 0, "mem_pct": 0, "disk_pct": 0, "uptime_s": 0,
            }
            targets = []
            if report is not None:
                aws.update((key, report[key]) for key in aws)
                targets = [t.copy() for t in report["targets"]]
            aws.update(name=self.name, online=report is not None and "aws" not in self.active,
                       ever_reported=report is not None, expected_ip=expected_ip, ip_match=aws["exit_ip"] == expected_ip)
            health = "ok"
            if self.active - {"transit"}:
                health = "fail"
            elif ("transit" in self.active or aws["xray_err"] > 0 or
                  any(t["group"] == "ai" and t["st"] != "ok" for t in targets) or
                  (self.hub_probe["at"] and any(not t["ok"] for t in self.transit_results))):
                health = "warn"
            wire = {
                "schema": 1, "configured": True, "generated_at": int(now), "health": health,
                "hub_probe": {**self.hub_probe,
                              "rtt_hist": [ms for minute, ms in self.history
                                           if minute > int(now) // 60 - HISTORY_MINUTES]},
                "aws": aws, "targets": targets, "transits": [t.copy() for t in self.transit_results],
                "events": [e.copy() for e in self.events],
            }
        return bounded_snapshot(wire)

    def loop(self):
        while True:
            start = time.monotonic()
            self.probe_once()
            deadline = start + self.period
            while (remaining := deadline - time.monotonic()) > 0:
                time.sleep(min(5, remaining))
                self.check_timeouts()


class PinnedHTTPSConnection(http.client.HTTPSConnection):
    def __init__(self, url, ca_file):
        host, port = hub_address(url)
        super().__init__(host, port, timeout=10, context=ssl.create_default_context(cafile=str(ca_file)))

    def connect(self):
        sock = socket.create_connection((self.host, self.port), timeout=self.timeout)
        try:
            self.sock = self._context.wrap_socket(sock, server_hostname=HUB_CN)
        except OSError:
            sock.close()
            raise


def post_pinned(hub_url, ca_file, token, payload, path):
    conn = PinnedHTTPSConnection(hub_url, ca_file)
    try:
        body = json.dumps(payload, ensure_ascii=False, separators=(",", ":")).encode()
        conn.request("POST", path, body, {"Authorization": f"Bearer {token}", "Content-Type": "application/json"})
        with conn.getresponse() as response:
            return response.status
    finally:
        conn.close()


def https_sample(url, read=0):
    parts = urlsplit(url)
    conn = http.client.HTTPSConnection(parts.hostname, timeout=6)
    try:
        conn.request("GET", parts.path or "/", headers={"User-Agent": "esp-dash-proxy-monitor"})
        with conn.getresponse() as response:  # Observe redirects without making another request.
            return response.status, response.getheader("cf-mitigated"), response.read(read)
    finally:
        conn.close()


def sample_target(target):
    name, group, url, ok_codes, warn_codes = target
    start = time.monotonic()
    try:
        code, mitigated, _ = https_sample(url)
        status = "ok" if code in ok_codes else "fail"
        if code in warn_codes or (name == "ChatGPT" and code == 403 and mitigated is not None):
            status = "warn"
    except (OSError, http.client.HTTPException):
        code, status = 0, "fail"
    return {"name": name, "group": group, "st": status, "code": code, "ms": elapsed_ms(start)}


def xray_warnings(service):
    unit = service if service.endswith(".service") else service + ".service"
    try:
        proc = subprocess.run(
            ["journalctl", "--unit", unit, "--priority", "warning", "--since", "5 minutes ago",
             "--lines", "9999", "--no-pager", "--output", "json", "--output-fields", "PRIORITY"],
            timeout=3, capture_output=True, check=False,
        )
        return -1 if proc.returncode or proc.stderr else min(9999, proc.stdout.count(b"\n"))
    except (OSError, subprocess.TimeoutExpired):
        return -1


def proc_net(file):
    try:
        return (Path("/proc/net") / file).read_text()
    except OSError:
        return ""


class ProxyAgent:
    def __init__(self, config, hub_ca, token, state_dir=None, clock=time.time):
        self.config = check_agent_config(config)
        self.hub_ca, self.token, self.clock = hub_ca, token, clock
        self.lock = threading.Lock()
        self.exit_ip = ""
        self.targets = []
        self.previous_net = None
        path = Path(state_dir) / "proxy_net.json" if state_dir else None
        self.traffic = TrafficLedger(path, self.config["quota_gb"], self.config["reset_day"], clock)

    def probe_targets(self):
        with ThreadPoolExecutor(max_workers=len(TARGETS)) as pool:
            targets = list(pool.map(sample_target, TARGETS))
        with self.lock:
            self.targets = targets

    def check_exit_ip(self):
        try:
            status, _, body = https_sample("https://checkip.amazonaws.com/", read=128)
            ip = checked_ip(body.decode("ascii").strip()) if status == 200 else ""
        except (OSError, http.client.HTTPException, ValueError):
            ip = ""
        with self.lock:
            self.exit_ip = ip

    def collect(self, metrics):
        config = self.config
        result = metrics.collect(config["name"])
        status = result.pop("services")
        del result["load1"]
        l4, n4, p4 = parse_proc_net_tcp(proc_net("tcp"), config["xray_port"])
        l6, n6, p6 = parse_proc_net_tcp(proc_net("tcp6"), config["xray_port"], ipv6=True)
        rx_bps = tx_bps = 0
        iface, rx, tx = parse_proc_net_dev(proc_net("dev"), config["iface"])
        if iface:
            sampled = time.monotonic()
            if self.previous_net:
                before, old_iface, old_rx, old_tx = self.previous_net
                if old_iface == iface and sampled > before:
                    rx_bps = min(4294967295, int(counter_delta(rx, old_rx) * 8 / (sampled - before)))
                    tx_bps = min(4294967295, int(counter_delta(tx, old_tx) * 8 / (sampled - before)))
            self.previous_net = sampled, iface, rx, tx
            try:
                self.traffic.update(rx, tx, iface)
            except OSError:
                print("proxy-agent: could not persist traffic counters", flush=True)
        with self.lock:
            exit_ip, targets = self.exit_ip, self.targets
        return {
            **result, "schema": 1, "reported_at": int(self.clock()),
            "exit_ip": exit_ip, "xray_ok": status[0]["ok"], "listen_443": l4 or l6,
            "xray_err": xray_warnings(config["xray_service"]), "conns": min(65535, n4 + n6),
            "peers": min(65535, len(p4 | p6)), "rx_bps": rx_bps, "tx_bps": tx_bps,
            "month_mb": min(4294967295, self.traffic.month_mb), "quota_gb": self.traffic.quota_gb,
            "targets": targets,
        }

    @staticmethod
    def repeat(fn, period):
        while True:
            start = time.monotonic()
            fn()
            time.sleep(max(0, start + period - time.monotonic()))

    def loop(self, metrics):
        config = self.config
        for work, period in ((self.probe_targets, config["target_period_s"]), (self.check_exit_ip, config["ip_period_s"])):
            threading.Thread(target=self.repeat, args=(work, period), daemon=True).start()

        def report():
            try:
                status = post_pinned(config["hub_url"], self.hub_ca, self.token, self.collect(metrics), REPORT_PATH)
                if status != 200:
                    print(f"proxy-agent: hub answered HTTP {status}", flush=True)
            except (OSError, http.client.HTTPException, ValueError) as e:
                print(f"proxy-agent: report failed ({type(e).__name__})", flush=True)

        self.repeat(report, config["period_s"])


def run_proxy_agent(args, metrics_factory):
    directory = args.cred_dir or os.environ.get("CREDENTIALS_DIRECTORY")
    if not directory:
        raise SystemExit("proxy-agent: pass --cred-dir or use systemd credentials")
    creds = Path(directory)
    try:
        token = (creds / "proxy_token").read_text().strip()
        if not token:
            raise ValueError("empty token")
        config = json.loads((creds / "proxy_agent.json").read_text())
        state_dir = os.environ.get("STATE_DIRECTORY", "").split(":")[0]
        agent = ProxyAgent(config, creds / "hub.pem", token, state_dir)
    except (OSError, ValueError) as e:
        raise SystemExit(f"proxy-agent: invalid credentials or configuration ({type(e).__name__})") from None
    metrics = metrics_factory(f"xray=systemd:{agent.config['xray_service']}")
    agent.loop(metrics)

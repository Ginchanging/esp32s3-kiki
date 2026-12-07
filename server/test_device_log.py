import json
import os
from pathlib import Path
import stat
import tempfile
import unittest
from unittest.mock import patch

import dashd


def sample(at, uptime, **extra):
    return {"received_at": at, "heap_free": 30000, "heap_min": 15000, "uptime_s": uptime, **extra}


def boot(at, uptime, boots, reset="power_on", **counts):
    c = {"power_on": 0, "brownout": 0, "panic": 0, "wdt": 0, **counts}
    return sample(at, uptime, reset=reset, boots=boots, **c)


class DeviceLogTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.path = Path(self.dir.name) / "device_log.jsonl"

    def tearDown(self):
        self.dir.cleanup()

    def lines(self):
        return [json.loads(line) for line in self.path.read_text().splitlines()]

    def test_header_parsing_is_strict(self):
        full = "reason=brownout;boots=12;power_on=5;brownout=3;panic=0;wdt=1"
        self.assertEqual(dashd.parse_boot_header(full),
                         {"reset": "brownout", "boots": 12, "power_on": 5, "brownout": 3, "panic": 0, "wdt": 1})
        self.assertEqual(dashd.parse_boot_header("reason=power_on"), {"reset": "power_on"})
        # Counters larger than the boot count are dropped, the reason is kept.
        self.assertEqual(dashd.parse_boot_header("reason=sw;boots=1;power_on=5;brownout=0;panic=0;wdt=0"),
                         {"reset": "sw"})
        for bad in (None, "", "reason=melted", "reason=power_on;boots=x", "reason=power_on\n", "reason=POWER_ON"):
            self.assertEqual(dashd.parse_boot_header(bad), {}, bad)

    def test_timeline_records_boots_outages_and_samples(self):
        t0 = 1_800_000_000
        log = dashd.DeviceLog(self.path, now=t0)
        log.record(boot(t0, 100, boots=7, power_on=4))
        log.record(boot(t0 + 30, 130, boots=7, power_on=4))            # routine poll: nothing
        log.record(boot(t0 + 700, 800, boots=7, power_on=4))           # 10-minute sample
        log.check(t0 + 760)                                            # 60 s quiet: still online
        log.check(t0 + 830)                                            # 130 s quiet: offline
        log.check(t0 + 900)                                            # logged once
        log.record(boot(t0 + 1000, 1100, boots=7, power_on=4))         # back without a reboot
        log.record(boot(t0 + 2000, 40, boots=8, reset="brownout", power_on=4, brownout=1))
        events = [e["event"] for e in self.lines()]
        self.assertEqual(events, ["seen", "sample", "offline", "online", "boot"])
        offline, online, rebooted = self.lines()[2:]
        self.assertEqual((offline["seen"], offline["uptime_s"]), (t0 + 700, 800))
        self.assertEqual(online["gap_s"], 300)
        self.assertEqual((rebooted["reset"], rebooted["brownout"], rebooted["prev_seen"], rebooted["prev_uptime_s"]),
                         ("brownout", 1, t0 + 1000, 1100))
        self.assertEqual(stat.S_IMODE(os.stat(self.path).st_mode), 0o600)

    def test_reboot_without_counters_uses_boot_time(self):
        t0 = 1_800_000_000
        log = dashd.DeviceLog(self.path, now=t0)
        log.record(sample(t0, 5000))
        log.record(sample(t0 + 30, 5030))
        log.record(sample(t0 + 9000, 6000))  # longer uptime, but it booted at t0+3000, not t0-5000
        self.assertEqual([e["event"] for e in self.lines()], ["seen", "boot"])

    def test_hub_restart_keeps_history_without_false_outage(self):
        t0 = 1_800_000_000
        log = dashd.DeviceLog(self.path, now=t0)
        log.record(boot(t0, 100, boots=3))
        log.record(boot(t0 + 600, 700, boots=3))
        restarted = dashd.DeviceLog(self.path, now=t0 + 610)
        restarted.check(t0 + 620)                         # the board polled moments before the restart
        restarted.record(boot(t0 + 630, 730, boots=3))    # same boot: no new line
        restarted.check(t0 + 900)                         # then it stops polling
        self.assertEqual([e["event"] for e in self.lines()], ["seen", "sample", "offline"])
        again = dashd.DeviceLog(self.path, now=t0 + 1000)
        self.assertTrue(again.offline)
        again.record(boot(t0 + 1100, 20, boots=4))
        self.assertEqual(self.lines()[-1]["event"], "boot")
        self.assertEqual(self.lines()[-1]["prev_seen"], t0 + 630)

    def test_log_is_trimmed_to_whole_lines(self):
        t0 = 1_800_000_000
        log = dashd.DeviceLog(self.path, now=t0)
        log.MAX_BYTES = 2000
        for i in range(60):
            log.record(boot(t0 + i * 700, 100 + i * 700, boots=1))
        self.assertLessEqual(self.path.stat().st_size, 2200)
        entries = self.lines()
        self.assertEqual(entries[-1]["seen"], t0 + 59 * 700)
        self.assertEqual(stat.S_IMODE(os.stat(self.path).st_mode), 0o600)

    def test_hub_stores_boot_fields_and_writes_the_timeline(self):
        with patch.dict(os.environ, {"STATE_DIRECTORY": self.dir.name}):
            hub = dashd.Hub("test/repo", [], "")
        headers = {"X-Dash-Heap-Free": "33000", "X-Dash-Heap-Min": "14000", "X-Dash-Uptime": "12",
                   "X-Dash-Boot": "reason=brownout;boots=2;power_on=1;brownout=1;panic=0;wdt=0"}
        hub.record_device_diagnostics(headers)
        self.assertEqual(hub.device_diagnostics["reset"], "brownout")
        self.assertEqual(hub.device_diagnostics["boots"], 2)
        entry = self.lines()[0]
        self.assertEqual((entry["event"], entry["reset"], entry["brownout"]), ("seen", "brownout", 1))
        # Invalid boot headers keep the capacity counters but add nothing else.
        hub.record_device_diagnostics({**headers, "X-Dash-Boot": "reason=fire"})
        self.assertNotIn("reset", hub.device_diagnostics)


if __name__ == "__main__":
    unittest.main()

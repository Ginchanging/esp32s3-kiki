#!/usr/bin/env python3
"""Print the main board's timeline kept by the hub: reboots with their reset
reasons, when it stopped and resumed polling, and (with --all) the 10-minute
samples. Reads /var/lib/esp-dash/device_log.jsonl over the esp-hub SSH alias.

  ./esp.sh devlog [hours] [--all]      default: the last 72 hours"""
import argparse
import datetime
import json
from pathlib import Path
import subprocess
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from boot_reasons import CRASH, POWER, counters, describe  # noqa: E402

CST = datetime.timezone(datetime.timedelta(hours=8))
REMOTE = "/var/lib/esp-dash/device_log.jsonl"


def stamp(t):
    return datetime.datetime.fromtimestamp(t, CST).strftime("%m-%d %H:%M:%S")


def span(s):
    s = max(0, int(s))
    if s < 90:
        return f"{s} 秒"
    if s < 5400:
        return f"{s // 60} 分钟"
    if s < 172800:
        return f"{s // 3600} 小时 {s % 3600 // 60} 分"
    return f"{s // 86400} 天 {s % 86400 // 3600} 小时"


def describe_entry(e):
    event = e.get("event")
    if event == "seen":
        return f"开始记录 · 板子已运行 {span(e.get('uptime_s', 0))} · 启动原因：{describe(e.get('reset'))}"
    if event == "boot":
        boot_at = e["seen"] - e.get("uptime_s", 0)
        text = f"重新启动 · 原因：{describe(e.get('reset'))}"
        if e.get("prev_seen"):
            text += (f"\n    重启前最后上报 {stamp(e['prev_seen'])}（当时已运行 {span(e.get('prev_uptime_s') or 0)}），"
                     f"{span(boot_at - e['prev_seen'])} 后开机")
        if counters(e):
            text += f"\n    {counters(e)}"
        return text
    if event == "offline":
        return f"停止上报 · 最后一次 {stamp(e['seen'])}（当时已运行 {span(e.get('uptime_s', 0))}）"
    if event == "online":
        return f"恢复上报 · 中断 {span(e.get('gap_s', 0))}，期间没有重启（多半是网络问题，不是供电）"
    if event == "sample":
        return (f"正常 · 已运行 {span(e.get('uptime_s', 0))} · 内部堆 {e.get('heap_free', 0) // 1024} KB"
                f"（最低 {e.get('heap_min', 0) // 1024} KB）")
    return json.dumps(e, ensure_ascii=False)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("hours", nargs="?", type=float, default=72, help="how far back (default 72)")
    p.add_argument("--all", action="store_true", help="also list the 10-minute samples")
    a = p.parse_args()
    r = subprocess.run(["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=10", "esp-hub",
                        f"test -f {REMOTE} && tail -n 20000 {REMOTE} || true"],
                       capture_output=True, text=True)
    if r.returncode:
        print(f"读不到 hub 上的记录：{r.stderr.strip() or f'ssh 退出码 {r.returncode}'}", file=sys.stderr)
        return 1
    since = time.time() - a.hours * 3600
    entries = []
    for line in r.stdout.splitlines():
        try:
            e = json.loads(line)
        except ValueError:
            continue
        if isinstance(e, dict) and isinstance(e.get("at"), (int, float)) and isinstance(e.get("seen"), int):
            entries.append(e)
    if not entries:
        print("hub 上还没有主板记录（hub 部署新版、主板刷上新固件并联网后开始记录）。")
        return 0
    window = [e for e in entries if e["at"] >= since]
    print(f"主板时间线 · 最近 {a.hours:g} 小时 · 时间为北京时间")
    for e in window:
        if e.get("event") != "sample" or a.all:
            print(f"{stamp(e['at'])}  {describe_entry(e)}")
    boots = [e for e in window if e.get("event") == "boot"]
    power = sum(e.get("reset") in POWER for e in boots)
    crash = sum(e.get("reset") in CRASH for e in boots)
    print(f"\n小结 · 重启 {len(boots)} 次，其中电压跌落 {power} 次、程序崩溃或卡死 {crash} 次")
    if power:
        print("注意：有电压跌落重启，说明 3.3 V 供电不稳。先断电查接线、USB 线和电源，再看是不是外设太多。")
    if crash:
        print("注意：有程序崩溃或卡死，多半是固件问题。接上 USB 运行 ./esp.sh monitor 看日志。")
    last = entries[-1]
    if last.get("event") == "offline":
        print(f"目前：板子离线，最后一次上报在 {stamp(last['seen'])}。")
    else:
        print(f"目前：板子在线，最近一条记录 {stamp(last['at'])}（正常时每 10 分钟一条）。")
    return 0


if __name__ == "__main__":
    sys.exit(main())

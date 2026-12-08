import argparse
import getpass
import hashlib
import json
import re
import sys
import time
import warnings
from pathlib import Path

import serial
from serial.tools.list_ports import comports

from boot_reasons import counters, describe


PREFIX = "@sysu "
MAX_CREDENTIAL_BYTES = 127
ROOT = Path(__file__).resolve().parent
BUILD = ROOT / "build"
EXT_BUILD = ROOT / "build-ext"
BACKUPS = ROOT / ".flash-backup"
STAGES = {
    "idle": "等待配置",
    "scan": "扫描校园网",
    "scan_error": "扫描失败",
    "no_ap": "板子未扫到 SYSU-SECURE-2.4G",
    "ap_security": "扫到了同名网络，安全模式与 WPA2-Enterprise 不符",
    "needs_setup": "扫到可用的校园网信号",
    "clock": "板上时间需要校准，请运行 retry",
    "auth": "校园网认证",
    "dhcp": "获取 IPv4 地址",
    "https": "HTTPS 出站检查",
    "online": "校园网和 HTTPS 均已通过",
}
WIFI_REASONS = {
    "5": "接入点已满。连副板热点时，检查热点设备数（ext status）",
    "15": "四次握手超时，多半是 Wi-Fi 密码不对",
    "23": "802.1X 拒绝认证，检查账号、证书和在线设备数",
    "201": "尝试连接时找不到接入点（副板没开机或太远）",
    "202": "接入点认证失败",
    "203": "与接入点关联失败",
    "204": "Wi-Fi 握手超时，多半是 Wi-Fi 密码不对",
    "210": "找不到安全模式兼容的接入点",
}


def choose_port(port):
    if port:
        return port
    candidates = [info.device for info in comports() if info.vid == 0x303A]
    if len(candidates) == 1:
        return candidates[0]
    if not candidates:
        raise ValueError("没有找到乐鑫 USB 串口。请接回数据线，或用 --port 指定串口。")
    raise ValueError(f"找到多个乐鑫串口（{', '.join(candidates)}），请用 --port 指定。")


class CampusSerial:
    def __init__(self, port):
        self.connection = serial.Serial(baudrate=115200, timeout=0.3, write_timeout=2)
        self.connection.port = port
        # macOS raises DTR+RTS on open; dropping DTR while RTS is high is the
        # ESP32-S3 reset signal. Drop RTS first; pyserial sets DTR before RTS.
        vid = next((info.vid for info in comports() if info.device == port), None)
        self.uart_bridge = vid == 0x1A86
        self.connection.dtr = True
        self.connection.rts = False
        self.pending = bytearray()

    def __enter__(self):
        self.connection.open()
        if self.uart_bridge:
            self.connection.dtr = False  # WCH auto-program circuit: release GPIO0
        return self

    def __exit__(self, *_):
        self.connection.close()

    def write(self, text):
        self.connection.write((text + "\n").encode("ascii"))

    def read_message(self):
        self.pending.extend(self.connection.read_until(size=1024))
        if not self.pending.endswith(b"\n"):
            if len(self.pending) > 4096:
                self.pending.clear()
            return ""
        line = self.pending.decode("utf-8", errors="replace").strip()
        self.pending.clear()
        if line.startswith(PREFIX):
            return line[len(PREFIX):]
        return ""

    def wait_for_firmware(self):
        # A PC-powered boot may still be scanning or connecting before it reads commands.
        deadline = time.monotonic() + 65
        next_hello = 0.0
        while time.monotonic() < deadline:
            if time.monotonic() >= next_hello:
                self.write("\nHELLO")
                next_hello = time.monotonic() + 2
            if self.read_message() == "hello v=1":
                return
        raise ValueError("板子没有回应校园网固件。首次使用请先备份并烧录，再核对当前 COM 号。")

    def request(self, text, *, show=True, timeout=70):
        self.write(text)
        deadline = time.monotonic() + timeout
        messages = []
        while time.monotonic() < deadline:
            line = self.read_message()
            if line == "done":
                return messages
            if line and not line.startswith("hello "):
                messages.append(line)
                if show:
                    show_message(line)
        raise ValueError("等待板子回应超时。可运行 status 检查本次结果。")


def parse_message(line):
    label, *items = line.split()
    fields = dict(item.split("=", 1) for item in items if "=" in item)
    return label, fields


def show_message(line):
    label, fields = parse_message(line)
    stage = fields.get("stage")
    description = STAGES.get(stage, stage)
    if label == "ota":
        print(f"固件 · {fields.get('slot', '?')} · 槽位 {int(fields.get('size', 0)) // 1048576} MiB · "
              f"{'已确认' if fields.get('verified') == '1' else '待验证'} · "
              f"版本 {fields.get('elf', '?')[:12]} · OTA 状态 {fields.get('phase', '?')}", flush=True)
    elif label == "progress":
        print(f"正在检查 · {description}", flush=True)
    elif label == "status":
        saved = "已保存" if fields.get("profile") == "1" else "待配置"
        print(f"登录配置 · {saved}", flush=True)
        if fields.get("storage") == "0":
            print("板载配置分区读取失败。", flush=True)
        if fields.get("reset") == "9":
            print("本次启动前发生过低电压复位。", flush=True)
    elif label == "boot":
        extra = counters(fields)
        print(f"本次启动原因 · {describe(fields.get('reason'))}" + (f" · {extra}" if extra else ""), flush=True)
    elif label == "cold_boot" and not fields:
        print("独立供电 · 还没有这份登录配置的冷启动记录。", flush=True)
    elif label == "cold_power":
        if fields.get("reset") == "brownout":
            print("  独立供电记录来自低电压复位后的启动。", flush=True)
        else:
            print("  独立供电记录来自普通上电。", flush=True)
    elif label in ("current", "scan", "cold_boot"):
        title = {"current": "本次启动", "scan": "扫描结果", "cold_boot": "独立供电"}[label]
        print(f"{title} · {description} · 启动编号 {fields['boot']}", flush=True)
        if fields.get("channel", "0") != "0":
            print(f"  信道 {fields['channel']}，信号 {fields['rssi']} dBm")
        if fields.get("ip") not in (None, "0.0.0.0"):
            print(f"  DHCP 已分配 IPv4 {fields['ip']}")
        if int(fields.get("http", "0")) > 0:
            print(f"  HTTP {fields['http']}")
        if fields.get("reason", "0") != "0":
            reason = fields["reason"]
            print(f"  Wi-Fi 原因码 {reason} · {WIFI_REASONS.get(reason, '请查看串口诊断')}")
        if fields.get("err") not in (None, "ESP_OK"):
            print(f"  {fields['err']}")
        if fields.get("tls", "0") != "0" or fields.get("flags", "0x0") != "0x0":
            tls_error = int(fields.get("tls", "0"))
            print(f"  TLS {tls_error:#x}，证书标志 {fields['flags']}")
        sys.stdout.flush()
    elif label == "https_error":
        print(f"  HTTPS 传输错误 {fields['transport']}，套接字错误码 {fields['errno']}", flush=True)
    elif label == "setup" and fields.get("saved") == "1":
        print("NetID 登录配置已写入板载闪存。", flush=True)
    elif label == "setup" and fields.get("saved") == "0":
        print("这次未拿到 IPv4，已保留之前的板载配置。", flush=True)
    elif label == "clear" and fields.get("err") == "ESP_OK":
        print("板载登录配置已清除。", flush=True)
    elif label == "clock" and fields.get("ok") == "1":
        print("已用电脑时间校准板子。", flush=True)
    elif label == "muse" and "text" in fields:
        print(f"[Muse 提醒] {decode_hex(fields['text'])}", flush=True)
    elif label == "agent" and "text" in fields:
        print(f"[AI 推送] {decode_hex(fields['text'])}", flush=True)
    elif label == "dash":
        show_dash(fields)
    elif label == "lvgl_mem" and "internal" in fields:
        print(f"  LVGL 内存 · 内部 {int(fields['internal']) // 1024} KB · PSRAM {int(fields['psram']) // 1024} KB", flush=True)
    elif label == "stack" and "fetch_free" in fields:
        print(f"  任务栈 · fetch 最少剩余 {fields['fetch_free']} 字节", flush=True)
    elif label == "perf" and "hub_req" in fields:
        req = int(fields.get("hub_req", 0))
        print(f"  性能（开机以来）· Hub 请求 {req} 次，新建连接 {fields.get('hub_conn')} 次，"
              f"失败 {fields.get('hub_err')} 次，旧连接重发 {fields.get('hub_retry', 0)} 次，平均 {fields.get('hub_ms_avg')} ms，最长 {fields.get('hub_ms_max')} ms · "
              f"状态锁最长 {int(fields.get('lock_max_us', 0)) / 1000:.1f} ms（{fields.get('lock_task')}），"
              f"fetch 任务最长 {int(fields.get('fetch_lock_max_us', 0)) / 1000:.1f} ms", flush=True)
    elif label == "focus" and "mode" in fields:
        mode = {"0": "关", "1": "勿扰", "2": "睡眠"}.get(fields["mode"], fields["mode"])
        start, end = int(fields.get("from", 0)), int(fields.get("to", 0))
        window = "已关闭" if start == end else f"{start // 60:02d}:{start % 60:02d}-{end // 60:02d}:{end % 60:02d}"
        screen = " · 屏幕已关" if fields.get("screen_off") == "1" else ""
        print(f"  专注模式 {mode} · 自动睡眠 {window}{screen}", flush=True)
    elif label == "flights":
        status = {"0": "等待数据", "1": "实时", "2": "数据过期", "3": "连接中断", "4": "未配置"}.get(fields.get("status"), "未知")
        age = fields.get("age", "-1")
        updated = "尚未收到数据" if age == "-1" else f"数据 {age} 秒前更新"
        print(f"  航班 {status} · 雷达目标 {fields.get('count', '0')} 架 · {updated} · 连续失败 {fields.get('failures', '0')} 次", flush=True)
    elif label == "calendar":
        status = "实时" if fields.get("fresh") == "1" else "缓存或连接中断" if fields.get("configured") == "1" else "尚未接入"
        age = fields.get("age", "-1")
        updated = "尚未收到数据" if age == "-1" else f"数据 {age} 秒前更新"
        print(f"  日历 {status} · 所选日期 {fields.get('total', '0')} 条 · {updated} · 连续失败 {fields.get('failures', '0')} 次", flush=True)
    elif label == "health":
        status = "尚未接入" if fields.get("configured") != "1" else "缓存或连接中断" if fields.get("ok") != "1" or fields.get("error") == "1" else "已连接"
        print(f"  健康 {status} · 读取年龄 {fields.get('age', '-1')} 秒 · 数据模型 {fields.get('model_bytes', '?')} 字节", flush=True)
    elif label == "sensor":
        value = f"{fields.get('temp_c')} °C / {fields.get('humidity')}%" if fields.get("valid") == "1" else "暂无有效读数"
        age = fields.get("age", "-1")
        age_text = "尚无上报" if age == "-1" else f"{age} 秒前"
        source = "副板 Wi-Fi" if fields.get("source") == "extension" else (
            f"SDA {fields.get('sda')} / SCL {fields.get('scl')} · 地址 {fields.get('addr')}")
        print(f"  温湿度 {value} · {source} · {age_text} · 连续失败 {fields.get('failures')} 次 · "
              f"{fields.get('err')}", flush=True)
    elif label == "sit":
        if "error" in fields:
            print(f"久坐设置失败 · {fields['error']}", flush=True)
        elif fields.get("demo") == "queued":
            print("Kiki 久坐演示已排队。", flush=True)
        else:
            status = {"live": "已连接", "waiting": "等待数据", "stale": "数据中断", "error": "串口错误"}.get(fields.get("link"), "未知")
            phase = {"idle": "等待入座", "entering": "确认入区", "present": "在区", "away": "暂离"}.get(fields.get("phase"), "未知")
            if fields.get("enabled") == "0":
                phase = "计时已关闭"
            elif fields.get("reminded") == "1":
                phase += "，本轮已提醒"
            cm = fields.get("distance_cm", "-1")
            distance = "无人" if cm == "0" else "暂无读数" if cm == "-1" else f"{cm} cm"
            age = fields.get("age", "-1")
            updated = "尚无上报" if age == "-1" else f"最后上报 {age} 秒前"
            uart = fields.get("err") if fields.get("link") == "error" else f"{fields.get('baud', '0')} baud"
            source = "副板 Wi-Fi" if fields.get("source") == "extension" else f"RX GPIO{fields.get('rx')}"
            print(f"  LD2402 {status} · {source} / {uart} · {distance} · {updated} · "
                  f"范围 {fields.get('range_cm')} cm · {phase} · 已累计 {fields.get('elapsed')} 秒", flush=True)
    elif label == "rgb":
        status = "已就绪" if fields.get("ready") == "1" else "未就绪"
        print(f"  外置 RGB {status} · R/G/B 引脚 {fields.get('r')}/{fields.get('g')}/{fields.get('b')} · "
              f"PWM {fields.get('duty_r')}/{fields.get('duty_g')}/{fields.get('duty_b')}（0–255）", flush=True)
    elif label in ("token", "bemfa") and "saved" in fields:
        name = "Hub 设备令牌" if label == "token" else "巴法云 UID"
        print(f"{name}{'已写入板载闪存' if fields['saved'] == '1' else '写入失败 ' + fields.get('err', '')}。", flush=True)
    elif label in ("token", "bemfa") and "cleared" in fields:
        print("已从板子清除。" if fields["cleared"] == "1" else "清除失败。", flush=True)
    elif label == "ext" and fields.get("role") == "extension":
        ap = f"已开启，{fields.get('clients')} 台设备" if fields.get("ap") == "1" else "待设置密码"
        routing = "已启用" if fields.get("napt") == "1" else "等待上游"
        if fields.get("overlap") == "1":
            routing = "校园网与热点子网重叠"
        print(f"副板热点 {fields.get('ssid')} · {ap} · 网关 {fields.get('ip')} · IPv4 转发 {routing}", flush=True)
        if "max" in fields:
            reserved = "已为主板预留 1 个" if fields.get("main") == "1" else "等主板连上一次后预留"
            away = int(fields.get("away", "0"))
            note = f" · 本次开机已拦下 {away} 次占用主板名额的连接" if away else ""
            print(f"  名额 {fields.get('clients')}/{fields['max']} · {reserved}{note}", flush=True)
        if "held" in fields:
            upstream = "在线" if fields.get("upstream") == "1" else "离线"
            if fields.get("stopped") == "1":
                upstream = "已断开并暂停重连"
            elif fields.get("held") == "1" or fields.get("pending") == "1":
                upstream = "交接中"
            print(f"  校园网上游 {upstream}", flush=True)
        if "udp" in fields:
            service = "已监听" if fields["udp"] == "1" else f"未监听，错误码 {fields.get('udp_err')}"
            print(f"  外设服务 {service} · 已回包 {fields.get('replies', '0')} 次", flush=True)
        if "volume" in fields:
            print(f"  喇叭音量 {fields['volume']}%（50% = 原来的音量）", flush=True)
        if fields.get("temp_age_ms") == "4294967295":
            print("  SHT30 暂无有效读数", flush=True)
        else:
            temp = int(fields["temp_centi"]) / 100
            humidity = int(fields["humidity_centi"]) / 100
            print(f"  SHT30 {temp:.2f} °C / {humidity:.2f}%", flush=True)
        cm = fields.get("radar_cm")
        radar = "暂无报告" if cm == "-1" else "无人" if cm == "0" else f"{cm} cm"
        print(f"  LD2402 {radar} · {fields.get('radar_baud')} baud", flush=True)
    elif label == "ext_fw":
        state = {"0": "暂未读到", "1": "与主板一致", "2": "与主板不一致，待更新",
                 "3": "太旧，需要 USB 更新一次"}.get(fields.get("state"), "未知")
        phase = {"1": "下载中", "2": "发送给副板中", "3": "副板重启自检中", "4": "已更新",
                 "5": "失败", "6": "已回滚"}.get(fields.get("ota"), "")
        line = f"  副板固件 {fields.get('version', '-')} · {state}"
        if phase:
            line += f" · 最近一次无线升级{phase}"
            if fields.get("ota") in ("1", "2"):
                line += f" {fields.get('pct', '0')}%"
            if fields.get("error", "-") != "-":
                line += f"（{fields['error']}）"
        print(line, flush=True)
    elif label == "ext" and fields.get("role") == "dashboard":
        selected = "热点" if fields.get("selected") == "1" else "校园网直连"
        if fields.get("selected") == fields.get("direct") == "0":
            selected = "等待配对"
        print(f"主板 · {selected} · 副板响应 {fields.get('replies')} 次 · 超时 {fields.get('timeouts')} 次 · "
              f"最大往返 {fields.get('max_rtt_ms')} ms", flush=True)
        if "volume" in fields:
            volume = "未设置" if fields["volume"] == "-1" else f"{fields['volume']}%"
            print(f"  喇叭音量 {volume} · 音量包已发 {fields.get('volume_sent')} 次 · "
                  f"音效已发 {fields.get('sfx_sent')} 次", flush=True)
    else:
        print(line, flush=True)


def decode_hex(text):
    try:
        return bytes.fromhex(text).decode("utf-8", errors="replace")
    except ValueError:
        return text


FRESH = {"live": "实时", "stale": "数据过期", "offline": "离线", "none": "暂无数据"}


def show_dash(f):
    yes = lambda k: "有" if f.get(k) == "1" else "无"
    print(f"仪表盘 · Hub 令牌{yes('token')} · 巴法云 UID{yes('bemfa')} · "
          f"MQTT {'已连接' if f.get('mqtt') == '1' else '未连接'} · 演示模式{yes('demo')}", flush=True)
    ago = f.get("last_ok_ago", "-1")
    last = "从未成功" if ago == "-1" else f"{ago} 秒前"
    print(f"  Hub 数据 {FRESH.get(f.get('fresh'), f.get('fresh'))}，上次成功 {last}，"
          f"连续失败 {f.get('failures')} 次；运行记录 {f.get('runs')} 条，服务器 {f.get('servers')} 台", flush=True)
    print(f"  Muse 提醒 {f.get('muse')} 条 · LED GPIO {f.get('led')} · "
          f"内部堆剩余 {int(f.get('heap', 0)) // 1024} KB（最低 {int(f.get('min_heap', 0)) // 1024} KB）· "
          f"PSRAM 剩余 {int(f.get('psram', 0)) // 1024} KB · 已运行 {f.get('uptime', '?')} 秒", flush=True)
    if "mi" in f:
        mi = "hub 未配置" if f["mi"] == "-1" else f"{f['mi']} 台设备，" + ("已连接" if f.get("mi_ok") == "1" else "连接中断")
        print(f"  米家 {mi}", flush=True)


def encode_credential(text, name):
    encoded = text.encode("utf-8")
    if not 1 <= len(encoded) <= MAX_CREDENTIAL_BYTES or any(b < 32 or b == 127 for b in encoded):
        raise ValueError(f"{name}需要 1 到 {MAX_CREDENTIAL_BYTES} 个 UTF-8 字节，且不能含控制字符。")
    return encoded.hex()


def setup(device):
    scans = map(parse_message, device.request("SCAN"))
    if not any(label == "scan" and fields.get("stage") == "needs_setup"
               for label, fields in scans):
        return 1
    netid = encode_credential(input("NetID：").strip(), "NetID")
    with warnings.catch_warnings():
        warnings.simplefilter("error", getpass.GetPassWarning)
        password = encode_credential(getpass.getpass("NetID 密码（隐藏输入）："), "密码")
    replies = device.request(f"SETUP {int(time.time())} {netid} {password}")
    if "setup saved=1" not in replies:
        return 1
    results = map(parse_message, replies)
    return 0 if any(label == "current" and fields.get("stage") == "online"
                    for label, fields in results) else 1


def read_secret(args, prompt):
    if args.value_file:
        return Path(args.value_file).read_text(encoding="utf-8").strip()
    with warnings.catch_warnings():
        warnings.simplefilter("error", getpass.GetPassWarning)
        return getpass.getpass(prompt).strip()


def hotspot_password(args):
    password = read_secret(args, "副板热点密码（隐藏输入）：")
    if not 8 <= len(password) <= 63 or not password.isascii() or not password.isprintable():
        raise ValueError("热点密码需要 8 到 63 个可打印 ASCII 字符。")
    return password.encode("ascii").hex()


def extension_command(args, device):
    snapshots = device.request("EXT STATUS", show=False, timeout=5)
    role = next((parse_message(line)[1] for line in snapshots if line.startswith("ext role=")), {})
    if args.action == "ext-status":
        for line in snapshots:
            show_message(line)
        if role.get("role") == "extension":
            device.request("STATUS", timeout=5)
        return 0 if role else 1
    expected = "extension" if args.action in ("ext-ap", "ext-setup", "ext-resume") else "dashboard"
    if role.get("role") != expected:
        raise ValueError("请连接副板。" if expected == "extension" else "请连接已更新固件的 Kiki 主板。")
    if args.action in ("ext-ap", "ext-setup"):
        if args.action == "ext-ap" or role.get("ap") == "0":
            replies = device.request("EXT AP " + hotspot_password(args))
            if not any(r.startswith("ext_ap saved=1") for r in replies):
                return 1
            device.request("EXT REBOOT", show=False, timeout=5)
            time.sleep(1)
            device.wait_for_firmware()
            device.request("EXT STATUS")
        return setup(device) if args.action == "ext-setup" else 0
    if args.action == "ext-tone":
        return 0 if any(r.startswith("ext_tone ok=1") for r in device.request("EXT TONE")) else 1
    if args.action == "ext-song":
        return 0 if any(r.startswith("ext_song ok=1") for r in device.request("EXT SONG")) else 1
    if args.action == "ext-sfx":
        if args.value not in ("1", "2", "3", "4", "5", "6", "7"):
            raise ValueError("用法：ext sfx 1..7（1 转盘过格、2 接鱼、3 金鱼、4 失误、5 停盘或破纪录、6 摸头、7 专注结束）")
        return 0 if any(r.startswith("ext_sfx queued=1") for r in device.request(f"EXT SFX {args.value}")) else 1
    if args.action == "ext-resume":
        replies = device.request("EXT UPSTREAM RESUME", timeout=5)
        return 0 if "ext_upstream queued=1" in replies else 1
    if args.action in ("ext-campus", "ext-hotspot"):
        command = "EXT_WIFI " + args.action.removeprefix("ext-")
    else:
        ssid = args.value or input("副板热点名（Kiki-Ext-xxxx）：").strip()
        if not re.fullmatch(r"Kiki-Ext-[0-9a-f]{4}", ssid):
            raise ValueError("请用 ext status 查看准确的副板热点名。")
        command = f"EXT_WIFI {ssid} {hotspot_password(args)}"
    return 0 if any(r.startswith("ext_wifi saved=1")
                    for r in device.request(command, timeout=120)) else 1


def monitor(port):
    print("串口监视中（Ctrl-C 退出）。Muse 提醒会自动解码成中文。", flush=True)
    conn = serial.Serial(baudrate=115200, timeout=0.5)
    conn.port = port
    conn.dtr = True  # see CampusSerial: avoids the DTR=0/RTS=1 reset pattern on open
    conn.rts = False
    with conn:
        pending = b""
        while True:
            pending += conn.read(1024)
            while b"\n" in pending:
                raw, pending = pending.split(b"\n", 1)
                line = raw.decode("utf-8", errors="replace").rstrip("\r")
                if line.startswith(PREFIX):
                    show_message(line[len(PREFIX):])
                elif line:
                    print(line, flush=True)


def flash_size_in_bytes(size):
    if size and size.endswith("MB"):
        return int(size[:-2]) * 1024 * 1024
    raise ValueError("无法确定板载 Flash 容量。")


def backup_original(esp, size, read_flash):
    mac = bytes(esp.read_mac()).hex()
    matching = list(BACKUPS.glob(f"original-{mac}-*.bin"))
    if len(matching) > 1:
        raise ValueError("这块板已有多份原始 Flash 备份，请先核对 .flash-backup。")
    if matching:
        path = matching[0]
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        if path.stat().st_size != size or path.stem.rsplit("-", 1)[1] != digest:
            raise ValueError("原始 Flash 备份的容量或 SHA-256 不匹配。")
    else:
        print("正在读取原始 Flash 全盘备份…", flush=True)
        data = read_flash(esp, 0, size)
        if len(data) != size or hashlib.md5(data).hexdigest() != esp.flash_md5sum(0, size):
            raise ValueError("读取的备份与板上 Flash 校验不一致。")
        digest = hashlib.sha256(data).hexdigest()
        BACKUPS.mkdir(exist_ok=True)
        path = BACKUPS / f"original-{mac}-{digest}.bin"
        partial = path.with_suffix(".partial")
        partial.write_bytes(data)
        if hashlib.sha256(partial.read_bytes()).hexdigest() != digest:
            raise ValueError("备份写入电脑后校验不一致。")
        partial.replace(path)
    print(f"原始 Flash 备份已校验 · {path}", flush=True)


def flash(port, already_in_bootloader, recover=False, *, extension_mac=None, adopt_vendor=False):
    from esptool import FatalError
    from esptool.cmds import (
        attach_flash, connect_esp, detect_flash_size, read_flash,
        reset_chip, run_stub, write_flash,
    )

    build = EXT_BUILD if extension_mac else BUILD
    metadata_path = build / "flasher_args.json"
    if not metadata_path.is_file():
        command = "./esp.sh ext build" if extension_mac else "./esp.sh build"
        raise ValueError(f"找不到编译产物。请先运行 {command}。")
    metadata = json.loads(metadata_path.read_text(encoding="utf-8"))
    if metadata["extra_esptool_args"]["chip"] != "esp32s3":
        raise ValueError("编译产物的目标芯片应为 ESP32-S3。")
    images = {int(offset, 0): (build / name).read_bytes()
              for offset, name in metadata["flash_files"].items()}
    from flash_layout import plan_flash, COMMON
    from server.ota import extension_firmware_info, firmware_info
    validate = extension_firmware_info if extension_mac else firmware_info
    validate(build / metadata["app"]["file"])
    partition_table = images[0x8000]
    try:
        mode = "no-reset" if already_in_bootloader else "default-reset"
        with connect_esp(port=port, before=mode, connect_attempts=2) as rom:
            if rom.CHIP_NAME != "ESP32-S3":
                raise ValueError(f"串口上的芯片是 {rom.CHIP_NAME}，当前固件目标为 ESP32-S3。")
            if extension_mac and bytes(rom.read_mac()).hex(":") != extension_mac:
                raise ValueError("当前串口的 ESP32 MAC 与指定副板不符，未写入。")
            if rom.secure_download_mode or rom.get_secure_boot_enabled() or rom.get_flash_encryption_enabled():
                raise ValueError("板子启用了安全烧录、Secure Boot 或 Flash 加密，需要匹配的固件。")
            if rom.flash_type():
                raise ValueError("板子使用 Octal Flash，需要匹配的 Flash 模式重新编译。")
            esp = run_stub(rom)
            attach_flash(esp)
            flash_size = detect_flash_size(esp)
            size = flash_size_in_bytes(flash_size)
            print(f"已确认 {rom.get_chip_description()} · Flash {flash_size}", flush=True)
            previous_table = read_flash(esp, 0x8000, len(partition_table), no_progress=True)
            ota_data = read_flash(esp, 0x216000, 0x2000, no_progress=True) if size >= 0x1000000 else b""
            writes, migration, target = plan_flash(images, previous_table, size, ota_data,
                                                  recover=recover, adopt_vendor=adopt_vendor)
            protected = {}
            for name, (_, _, start, length, _) in COMMON.items():
                protected[name] = read_flash(esp, start, length, no_progress=True)
            if adopt_vendor and protected["campus_nvs"] != b"\xff" * COMMON["campus_nvs"][3]:
                raise ValueError("新配置区所在的出厂数据扇区含有数据，未写入。")
            if (migration or recover) and not adopt_vendor:
                print("正在备份本次迁移前的完整 Flash（包含配置，不显示内容）…", flush=True)
                snapshot = read_flash(esp, 0, size)
                if len(snapshot) != size or hashlib.md5(snapshot).hexdigest() != esp.flash_md5sum(0, size):
                    raise ValueError("迁移快照校验失败，未写入。")
                BACKUPS.mkdir(exist_ok=True, mode=0o700)
                path = BACKUPS / f"before-ota-{time.time_ns()}.bin"
                import os
                fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
                with os.fdopen(fd, "wb") as f:
                    f.write(snapshot)
                    f.flush()
                    os.fsync(f.fileno())
                if hashlib.sha256(path.read_bytes()).digest() != hashlib.sha256(snapshot).digest():
                    raise ValueError("迁移快照落盘校验失败，未写入。")
                print(f"当前 Flash 快照已校验 · {path.name}", flush=True)
                del snapshot
            settings = metadata["flash_settings"]
            print(f"{'迁移至' if migration else '烧录'} dual6-v1 · ota_{target} · 配置分区原地保留", flush=True)
            for offset, data in writes:
                write_flash(esp, [(offset, data)], flash_freq=settings["flash_freq"],
                            flash_mode=settings["flash_mode"], flash_size=flash_size, compress=True)
                # Abort before changing boot selection/table if any protected byte changed.
                for name, before in protected.items():
                    _, _, start, length, _ = COMMON[name]
                    if read_flash(esp, start, length, no_progress=True) != before:
                        raise ValueError(f"{name} 校验不一致，停止后续写入。")
            print("固件及原有配置分区字节均已校验。若仍在下载模式，松开 BOOT 后短按 EN / RST。", flush=True)
            reset_chip(esp)
    except FatalError as error:
        raise ValueError(str(error)) from None
    return 0


def main():
    parser = argparse.ArgumentParser(description="ESP32 校园网 USB 串口工具")
    parser.add_argument("action", choices=("flash", "setup", "status", "scan", "retry", "clear",
                                           "dash", "token", "bemfa", "lang", "demo", "muse",
                                           "led", "monitor", "cat", "agent", "mi", "knob", "lcd", "wifips", "sit", "spectrum",
                                           "music", "cover", "play", "sign", "wheel", "vol", "cc", "focus", "sleep", "clock",
                                           "ext-flash", "ext-setup", "ext-ap", "ext-status", "ext-pair",
                                           "ext-campus", "ext-hotspot", "ext-resume", "ext-tone",
                                           "ext-song", "ext-sfx"))
    parser.add_argument("value", nargs="?",
                        help="lang: zh/en；demo: ok/gh_failed/gh_running/server_down/flight/health/off；"
                             "muse: 提醒文字；led: GPIO 号或 off；token/bemfa: clear；"
                             "sit: status/on/off/range <cm>/demo；spectrum: on/off")
    parser.add_argument("--port", help="指定串口，例如 COM5 或 /dev/cu.usbmodem1101")
    parser.add_argument("--bootloader", action="store_true", help="已手动进入下载模式")
    parser.add_argument("--recover", action="store_true", help="USB 恢复到 ota_0（保留配置和另一固件槽）")
    parser.add_argument("--value-file", help="token/bemfa：从文件读取，而不是隐藏输入")
    parser.add_argument("--mac", help="副板 ROM 显示的 MAC 地址")
    parser.add_argument("--adopt-factory", action="store_true",
                        help="仅首次安装：覆盖已识别的 N16R8 出厂布局且跳过整片备份（主板需同时指定 --port）")
    args = parser.parse_args()
    try:
        if args.action == "ext-flash":
            if not args.port or not re.fullmatch(r"(?:[0-9a-f]{2}:){5}[0-9a-f]{2}", (args.mac or "").lower()):
                raise ValueError("副板烧录需要显式指定 --port 和 --mac。")
        elif args.mac:
            raise ValueError("--mac 仅用于 ext flash。")
        elif args.adopt_factory and (args.action != "flash" or not args.port):
            raise ValueError("--adopt-factory 仅用于首次 flash / ext flash，并且要用 --port 指定这块新板的串口。")
        port = choose_port(args.port)
        print(f"正在连接 {port}…", flush=True)
        if args.action == "flash":
            return flash(port, args.bootloader, args.recover, adopt_vendor=args.adopt_factory)
        if args.action == "ext-flash":
            return flash(port, args.bootloader, args.recover, extension_mac=args.mac.lower(),
                         adopt_vendor=args.adopt_factory)
        if args.action == "monitor":
            return monitor(port)
        with CampusSerial(port) as device:
            device.wait_for_firmware()
            if args.action.startswith("ext-"):
                return extension_command(args, device)
            if args.action == "setup":
                return setup(device)
            if args.action == "clear" and input("清除板载 NetID 登录配置？输入 YES 确认：") != "YES":
                return 1
            if args.action in ("token", "bemfa"):
                if args.value == "clear":
                    command = "clear"
                else:
                    prompt = "Hub 设备令牌（隐藏输入）：" if args.action == "token" else "巴法云私钥 UID（隐藏输入）："
                    command = read_secret(args, prompt).encode("utf-8").hex()
                replies = device.request(f"{args.action.upper()} {command}")
                return 0 if any("saved=1" in r or "cleared=1" in r for r in replies) else 1
            if args.action == "mi":
                if not args.value:
                    raise ValueError("用法：mi lamp on|off|bri 60")
                device.request("MI " + " ".join(args.value.split()))
                return 0
            if args.action == "knob":
                if not args.value:
                    raise ValueError("用法：knob cw|ccw [n] | hold cw|ccw [n] | press | long | rev")
                device.request("KNOB " + " ".join(args.value.split()))
                return 0
            if args.action == "lcd":
                device.request("LCD " + " ".join(args.value.split()) if args.value else "LCD")
                return 0
            if args.action == "cat":
                device.request("CAT " + " ".join(args.value.split()) if args.value else "CAT auto")
                return 0
            if args.action == "sit":
                command = " ".join((args.value or "status").split())
                replies = device.request(f"SIT {command}")
                return 0 if any(r.startswith(("sit enabled=", "sit demo=")) for r in replies) else 1
            if args.action == "spectrum":
                command = (args.value or "").strip()
                if command not in ("", "on", "off"):
                    raise ValueError("用法：spectrum [on|off]")
                replies = device.request("SPECTRUM" + (f" {command}" if command else ""))
                return 0 if any(r.startswith("spectrum on=") for r in replies) else 1
            if args.action in ("lang", "demo", "led", "wifips"):
                if not args.value:
                    raise ValueError(f"{args.action} 需要一个参数。")
                device.request(f"{args.action.upper()} {args.value}")
                return 0
            if args.action == "agent":
                kind, _, text = (args.value or "done").partition(" ")
                payload = json.dumps({"v": 1, "s": "claude", "k": kind, "p": "ESPdev", "h": "test",
                                      "m": text or "这是一条测试推送"}, ensure_ascii=False)
                device.request("AGENT " + payload.encode("utf-8").hex())
                return 0
            if args.action == "music":
                value = (args.value or "off").strip()
                if value == "off":
                    payload = "off"
                else:
                    title, sep, artist = value.rpartition(" - ")
                    if not sep:
                        title, artist = value, ""
                    payload = json.dumps({"v": 1, "p": 1, "t": title, "a": artist, "s": "usb",
                                          "ts": int(time.time())}, ensure_ascii=False)
                data = payload.encode("utf-8")
                if len(data) > 256:
                    raise ValueError("歌名太长：巴法云单条消息最多 256 字节。")
                replies = device.request("MUSIC " + (payload if payload == "off" else data.hex()))
                return 0 if any(r.startswith("music injected=1") for r in replies) else 1
            if args.action == "play":
                value = (args.value or "").strip()
                if value and value not in ("toggle", "pause", "resume", "next", "prev", "stop", "lib") and \
                        not re.fullmatch(r"[1-8]", value):
                    raise ValueError("用法：play [1..8|toggle|pause|resume|next|prev|stop|lib]（副板喇叭放 Kiki 唱片）")
                replies = device.request(("PLAY " + value).strip())
                return 0 if any(r.startswith("player link=") for r in replies) else 1
            if args.action == "cover":
                value = (args.value or "").strip()
                if value not in ("demo", "off"):
                    raise ValueError("用法：cover demo|off（带 DEMO 标记的演示封面）")
                return 0 if any(r.startswith("cover ") for r in device.request("COVER " + value)) else 1
            if args.action == "vol":
                value = (args.value or "").strip()
                if not (value in ("mute", "unmute") or (value.isdigit() and 0 <= int(value) <= 100)):
                    raise ValueError("用法：vol 0..100|mute|unmute（50 = 原来的音量）")
                return 0 if any(r.startswith("vol request=") for r in device.request("VOL " + value)) else 1
            if args.action == "focus":
                value = (args.value or "").strip()
                if value not in ("off", "quiet", "sleep"):
                    raise ValueError("用法：focus quiet|sleep|off（quiet = 勿扰，sleep = 睡眠关屏）")
                return 0 if any(r.startswith("focus request=") for r in device.request("FOCUS " + value)) else 1
            if args.action == "sleep":
                value = (args.value or "").strip()
                if not (value == "off" or re.fullmatch(r"([01]?\d|2[0-3]):[0-5]\d-([01]?\d|2[0-3]):[0-5]\d", value)):
                    raise ValueError("用法：sleep 02:00-06:00|off（每天自动睡眠的时间）")
                return 0 if any(r.startswith("sleep window=") for r in device.request("SLEEP " + value)) else 1
            if args.action == "cc":
                value = (args.value or "open").strip()
                if value not in ("open", "close"):
                    raise ValueError("用法：cc open|close（首页下拉的控制中心）")
                return 0 if any(r.startswith("cc ") for r in device.request("CC " + value)) else 1
            if args.action == "clock":
                value = (args.value or "on").strip()
                if value not in ("on", "off", "next", "prev", "0", "1", "2", "3", "4", "5", "6"):
                    raise ValueError("用法：clock on|off|next|prev|0..6（全屏时钟模式与样式）")
                return 0 if any(r.startswith("clkface request=") for r in device.request("CLKFACE " + value)) else 1
            if args.action == "sign":
                mode, _, text = (args.value or "").strip().partition(" ")
                if mode == "custom":
                    data = text.strip().encode("utf-8")
                    if not data or len(data) > 95:
                        raise ValueError("自定义状态牌文字 1–95 字节（约 30 个汉字）。")
                    command = "SIGN custom " + data.hex()
                elif mode in ("off", "dnd", "onair", "brb", "sleep"):
                    command = "SIGN " + mode
                else:
                    raise ValueError("用法：sign dnd|onair|brb|sleep|off | custom 文字")
                return 0 if any(r.startswith("sign mode=") for r in device.request(command)) else 1
            if args.action == "wheel":
                value = (args.value or "").strip()
                if not value:
                    raise ValueError("用法：wheel \"猪脚饭,麻辣烫,拉面\" | reset")
                if value == "reset":
                    command = "WHEEL reset"
                else:
                    options = [o.strip() for o in value.replace("，", ",").split(",") if o.strip()]
                    if not 2 <= len(options) <= 8 or any(len(o.encode("utf-8")) > 23 for o in options):
                        raise ValueError("转盘需要 2–8 个选项，每项最多 23 字节（约 7 个汉字）。")
                    data = ",".join(options).encode("utf-8")
                    if len(data) > 199:
                        raise ValueError("选项总长最多 199 字节。")
                    command = "WHEEL " + data.hex()
                return 0 if any(r.startswith("wheel ") and "saved=1" in r for r in device.request(command)) else 1
            if args.action == "muse":
                text = (args.value or "这是一条测试提醒。").encode("utf-8")
                if len(text) > 256:
                    raise ValueError("Muse 提醒最多 256 字节。")
                device.request(f"MUSE {text.hex()}")
                return 0
            if args.action == "retry":
                device.request(f"CLOCK {int(time.time())}")
                device.request("STATUS")
            elif args.action == "clear":
                return 0 if "clear err=ESP_OK" in device.request("CLEAR") else 1
            else:
                device.request(args.action.upper())
            return 0
    except getpass.GetPassWarning:
        print("请在本机 PowerShell 或 Windows Terminal 运行 setup，以便隐藏输入密码。", file=sys.stderr)
    except (ValueError, OSError, EOFError, serial.SerialException) as error:
        print(str(error), file=sys.stderr)
    except KeyboardInterrupt:
        print("\n已退出。", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())

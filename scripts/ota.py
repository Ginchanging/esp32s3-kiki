#!/usr/bin/env python3
"""Build/publish/observe Kiki OTA through the existing SSH hub alias.

--ext publishes an extension image instead: the main board downloads it from
the hub and relays it over the hotspot. "all" updates the extension first,
then the main board, so a main board never waits on a protocol its extension
does not speak yet."""
import argparse
import json
from pathlib import Path
import shlex
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "server"))
from ota import firmware_info, TERMINAL, LAYOUT

BUILDS = {
    "main": {"build": ["build"], "dir": "build", "image": "esp_dash.bin", "sdkconfig": "sdkconfig"},
    "ext": {"build": ["ext", "build"], "dir": "build-ext", "image": "kiki_extension.bin",
            "sdkconfig": "build-ext/sdkconfig"},
}


def remote(action, *args, kind="main"):
    command = shlex.join(["python3", "-I", "/opt/esp-dash/ota.py", action, "--kind", kind, *args])
    r = subprocess.run(["ssh", "esp-hub", command], text=True, stdout=subprocess.PIPE, check=True)
    return json.loads(r.stdout)


def verify_build(kind="main"):
    sys.path.insert(0, str(ROOT))
    from flash_layout import parse_table, NEW_LAYOUT
    build = BUILDS[kind]
    if parse_table((ROOT / build["dir"] / "partition_table/partition-table.bin").read_bytes()) != NEW_LAYOUT:
        raise ValueError("build has an incompatible partition layout")
    config = (ROOT / build["sdkconfig"]).read_text()
    if "CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y" not in config or 'CONFIG_ESPTOOLPY_FLASHSIZE="16MB"' not in config:
        raise ValueError("build must enable 16 MiB flash and boot rollback")


def install(image, allow_test=False, baseline=False, kind="main"):
    firmware_info(image, allow_test, kind)
    staging = subprocess.check_output(["ssh", "esp-hub", "mktemp -d /tmp/kiki-ota.XXXXXXXX"], text=True).strip()
    if not staging.startswith("/tmp/kiki-ota.") or any(c not in "/.-_abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789" for c in staging):
        raise ValueError("invalid remote staging directory")
    try:
        subprocess.run(["scp", "-q", str(image), f"esp-hub:{staging}/firmware.bin"], check=True)
        args = ["--image", staging + "/firmware.bin"]
        if allow_test:
            args.append("--allow-test")
        if baseline:
            args.append("--baseline")
        return remote("install", *args, kind=kind)
    finally:
        subprocess.run(["ssh", "esp-hub", shlex.join(["rm", "-rf", "--", staging])], check=False)


def display(status, kind="main"):
    job = status.get("job", {})
    phase = job.get("stage", "idle")
    reason = job.get("error", "")
    devices = status.get("devices", {})
    current = next(iter(devices.values()), {}) if len(devices) == 1 else {}
    label = "副板 OTA" if kind == "ext" else "OTA"
    print(f"{label} {phase} · {current.get('slot', '?')} · {current.get('elf_sha256', '?')[:12]}"
          + (f" · {reason}" if reason else ""), flush=True)
    return phase


def release(a, kind):
    """Build (unless --image), install, publish and follow one board's update."""
    if a.action == "rollback":
        job = remote("rollback", kind=kind)
    else:
        if not a.image and a.action != "baseline":
            subprocess.run([str(ROOT / "esp.sh"), *BUILDS[kind]["build"]], cwd=ROOT, check=True)
        verify_build(kind)
        image = a.image or ROOT / BUILDS[kind]["dir"] / BUILDS[kind]["image"]
        m = install(image, a.allow_test, a.action == "baseline", kind)
        print(f"发布 {m['version']} · {m['size']} bytes · {m['sha256'][:12]}", flush=True)
        if a.action == "baseline":
            return 0
        job = remote("publish", "--sha256", m["sha256"], kind=kind)
    who = "主板转发给副板" if kind == "ext" else "板子主动获取"
    print(f"任务 {job['job_id']} · 等待{who}（无需 USB）", flush=True)
    deadline, last = time.monotonic() + a.timeout, None
    while time.monotonic() < deadline:
        s = remote("status", kind=kind)
        if s.get("active", {}).get("job_id") != job["job_id"]:
            raise ValueError("task was superseded; inspect ota status")
        signature = json.dumps(s, sort_keys=True)
        if signature != last:
            phase = display(s, kind)
            last = signature
            if phase in TERMINAL:
                return 0 if phase in ("succeeded", "already_current") else 1
        time.sleep(3)
    print("等待超时，结果尚未确定；运行 ./esp.sh ota status 继续查询。", file=sys.stderr)
    return 2


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("action", nargs="?", default="publish",
                   choices=("publish", "status", "cancel", "rollback", "baseline", "all"))
    p.add_argument("--ext", action="store_true", help="the extension board (relayed by the main board)")
    p.add_argument("--image", type=Path, help="publish an already-built image")
    p.add_argument("--allow-test", action="store_true", help="explicit rollback-test release")
    p.add_argument("--timeout", type=int, default=600)
    a = p.parse_args()
    if a.timeout < 1:
        p.error("timeout must be positive")
    if a.action == "all" and (a.ext or a.image):
        p.error("all builds both boards itself")
    kind = "ext" if a.ext else "main"
    if a.action == "status":
        display(remote("status", kind=kind), kind)
        return 0
    if a.action == "cancel":
        print(json.dumps(remote("cancel", kind=kind)))
        return 0
    if a.action == "all":
        a.action = "publish"
        result = release(a, "ext")
        if result:
            print("副板没有更新成功，主板保持原版本。", file=sys.stderr)
            return result
        return release(a, "main")
    return release(a, kind)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (ValueError, OSError, subprocess.CalledProcessError) as e:
        print(f"OTA: {e}", file=sys.stderr)
        sys.exit(1)

"""Chinese names for the reset reasons the firmware reports (main/app_boot.c, X-Dash-Boot)."""

REASONS = {
    "power_on": "上电（插电，或按了 RST 键）",
    "brownout": "电压跌落（3.3 V 低于检测线）",
    "pwr_glitch": "电源毛刺",
    "panic": "程序崩溃",
    "cpu_lockup": "CPU 锁死",
    "int_wdt": "中断看门狗（程序卡死）",
    "task_wdt": "任务看门狗（程序卡死）",
    "wdt": "看门狗（程序卡死）",
    "sw": "软件重启（OTA、命令或自动恢复）",
    "usb": "USB 复位（烧录或串口工具）",
    "jtag": "JTAG 复位",
    "ext": "外部复位脚",
    "deepsleep": "深度睡眠唤醒",
    "sdio": "SDIO 复位",
    "efuse": "eFuse 错误",
    "unknown": "未知",
}
POWER = frozenset(("brownout", "pwr_glitch"))
CRASH = frozenset(("panic", "cpu_lockup", "int_wdt", "task_wdt", "wdt"))


def describe(reason):
    return REASONS.get(reason, reason) if reason else "旧固件未上报"


def counters(fields):
    """'累计启动 N 次（…）' from boots/power_on/brownout/panic/wdt, or '' without them."""
    if "boots" not in fields:
        return ""
    return (f"累计启动 {fields['boots']} 次（上电 {fields['power_on']}、电压跌落 {fields['brownout']}、"
            f"崩溃 {fields['panic']}、看门狗 {fields['wdt']}）")

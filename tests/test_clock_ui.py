"""Full-screen clock mode (Control Center > Focus > Clock):
open from the 4th row of Focus, tap exits, left/right swipes cycle 7 styles with wrap,
vertical swipes stay put, knob turns cycle and clicks close, language switches keep it open,
and all 7 faces render distinct non-black frames in both zh and en."""

import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

OPEN = "120,60,120,250"    # swipe down on room -> control center
FOCUS = "tap:70,290,1"     # Focus tile (bottom-left of CC)
CLOCK = "tap:120,276,1"    # 4th row of Focus list (y = 24 + 226 + 26)
SWIPE_LEFT = "200,160,40,160"
SWIPE_RIGHT = "40,160,200,160"
SWIPE_UP = "120,240,120,60"
SWIPE_DOWN = "120,60,120,240"


def pixels(bmp):
    return bmp[54:]


def avg_luma(bmp):
    raw = pixels(bmp)
    return sum(raw) / max(1, len(raw))


def main():
    sim, fixture = sys.argv[1:]
    boot_fx = str(Path(fixture).with_name("7_boot.json"))
    sensor_fx = str(Path(fixture).with_name("8_muse_sensor.json"))
    with TemporaryDirectory() as tmp:
        bmp = Path(tmp) / "frame.bmp"

        def run(*args, fx=fixture):
            res = subprocess.run([sim, "--shot", str(bmp), "--scale", "1", "--fixture", fx, *args],
                                 check=True, capture_output=True, text=True)
            return bmp.read_bytes(), res.stdout

        # Open from Control Center -> Focus -> Clock (4th row), then single tap exits.
        _, out = run("--swipe", f"{OPEN};{FOCUS};{CLOCK};wait:100;tap:120,160,1")
        assert "cc 1 -> 0  clock 0 -> 1 style=0" in out, out
        assert "tap x1 at 120,160  page 0 -> 0  tool none -> none  cc 0 -> 0  clock 1 -> 0 style=0" in out, out

        # Horizontal swipes cycle styles (with wrap), vertical swipes are ignored (no exit/page/CC).
        _, out = run("--clock", "0", "--swipe",
                     f"{SWIPE_LEFT};{SWIPE_RIGHT};{SWIPE_RIGHT};{SWIPE_LEFT};{SWIPE_UP};{SWIPE_DOWN}")
        lines = [l for l in out.splitlines() if l.startswith("swipe ")]
        assert len(lines) == 6, out
        assert "page 0 -> 0" in lines[0] and "clock 1 -> 1 style=1" in lines[0], lines[0]
        assert "page 0 -> 0" in lines[1] and "clock 1 -> 1 style=0" in lines[1], lines[1]
        assert "page 0 -> 0" in lines[2] and "clock 1 -> 1 style=6" in lines[2], lines[2]
        assert "page 0 -> 0" in lines[3] and "clock 1 -> 1 style=0" in lines[3], lines[3]
        assert "page 0 -> 0" in lines[4] and "cc 0 -> 0  clock 1 -> 1 style=0" in lines[4], lines[4]
        assert "page 0 -> 0" in lines[5] and "cc 0 -> 0  clock 1 -> 1 style=0" in lines[5], lines[5]
        assert "[sim] clock_style=1" in out and "[sim] clock_style=6" in out, out

        # Knob turns cycle styles, hold-turn does not page, click exits.
        _, out = run("--clock", "1", "--knob", "turn:2;hold:1;wait:100", "--swipe", "wait:10")
        assert "[sim] clock_style=3" in out and "page=0" in out and "clock=1 style=3" in out, out
        _, out = run("--clock", "2", "--knob", "click;wait:600", "--swipe", "wait:10")
        assert "clock=0 style=2" in out, out

        # Language switch keeps clock open on the same style.
        _, out = run("--clock", "6", "--swipe", "lang;wait:100")
        assert "clock=1 style=6" in out, out

        # All 7 styles render non-black, mutually distinct images in both zh and en.
        for lang in ("zh", "en"):
            frames = []
            for s in range(7):
                raw, _ = run("--clock", str(s), "--lang", lang, "--now", "1796042006", fx=sensor_fx)
                px = pixels(raw)
                assert any(px), f"style {s} ({lang}) is all black"
                frames.append(px)
            assert len(set(frames)) == 7, f"expected 7 distinct faces in {lang}"

        # Flip animation advances cleanly across a minute boundary (no crash).
        raw_flip, _ = run("--clock", "1", "--now", "1796042039", "--swipe", "wait:1150")
        assert any(pixels(raw_flip))

        # No-time (boot fixture) renders safely across all styles.
        for s in range(7):
            raw_nt, _ = run("--clock", str(s), fx=boot_fx)
            assert any(pixels(raw_nt)), f"style {s} blank without clock"

        # Night dimming darkens the clock.
        day_bmp, _ = run("--clock", "0", "--now", "1796013206")
        night_bmp, _ = run("--clock", "0", "--now", "1796013206", "--night")
        assert avg_luma(night_bmp) < avg_luma(day_bmp) * 0.75, (avg_luma(day_bmp), avg_luma(night_bmp))


if __name__ == "__main__":
    main()

"""The control center: a swipe down on Kiki's room, brightness and volume bars, the global mute."""

import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

OPEN = "120,60,120,250"  # a swipe down on the room
VOLUME = 170  # x of the volume bar; the brightness bar is at x 70
CARD = "tap:170,284,1"  # the mute card at the bottom


def main():
    sim, fixture = sys.argv[1:]
    with TemporaryDirectory() as tmp:
        bmp = Path(tmp) / "frame.bmp"

        def run(*args, fx=fixture):
            result = subprocess.run([sim, "--shot", str(bmp), "--scale", "1", "--fixture", fx, *args],
                                    check=True, capture_output=True, text=True)
            return bmp.read_bytes(), result.stdout

        # A swipe down on the room or on the top bar above it opens it; other pages do not.
        _, out = run("--swipe", OPEN)
        assert "page 0 -> 0  tool none -> none  cc 0 -> 1" in out, out
        _, out = run("--swipe", "120,8,120,200")
        assert "cc 0 -> 1" in out, out
        _, out = run("--page", "1", "--swipe", OPEN)
        assert "cc 0 -> 0" in out, out
        # The vertical shortcuts to Tools and back still work while it is closed.
        _, out = run("--swipe", "120,250,120,90;120,100,120,250")
        assert "page 0 -> 3" in out and "page 3 -> 0" in out and "cc 1" not in out, out

        # It closes with a swipe up (on the panel or the top bar), a tap on an empty spot,
        # a knob click, or after 15 s alone. Swiping up never reaches Tools.
        for close in ("120,250,120,80", "120,40,120,4", "tap:20,150,1"):
            _, out = run("--swipe", f"{OPEN};{close}")
            assert "page 0 -> 0  tool none -> none  cc 1 -> 0" in out, (close, out)
        _, out = run("--cc", "--knob", "click;wait:600", "--swipe", "wait:10")
        assert "cc=0" in out, out
        _, out = run("--cc", "--swipe", "wait:14000;wait:2000")
        assert "wait 14000 ms page=0 tool=none cc=1" in out and "wait 2000 ms page=0 tool=none cc=0" in out, out
        # A language switch keeps it open.
        _, out = run("--swipe", f"{OPEN};lang;wait:100")
        assert "cc=1" in out, out

        # Dragging a bar is relative: a tap alone changes nothing, a drag moves 5 % steps,
        # and the level is committed once, on release.
        _, out = run("--swipe", f"{OPEN};tap:{VOLUME},150,1")
        assert "[sim] volume=" not in out and "cc 1 -> 1" in out, out
        _, out = run("--swipe", f"{OPEN};{VOLUME},200,{VOLUME},120")
        assert "[sim] volume=55 muted=0 commit=0" in out and out.count("commit=1") == 1, out
        _, out = run("--swipe", f"{OPEN};70,60,70,300")
        assert "[sim] brightness=10 commit=1" in out and "brightness=5 " not in out, out
        _, out = run("--volume", "10", "--swipe", f"{OPEN};{VOLUME},120,{VOLUME},300")
        assert "[sim] volume=0 muted=0 commit=1" in out, out

        # The knob: turn = volume, press + turn = brightness (no paging), click = close.
        _, out = run("--cc", "--knob", "turn:2;wait:600;hold:-3;wait:600", "--swipe", "wait:10")
        assert "[sim] volume=60 muted=0 commit=1" in out and "[sim] brightness=85 commit=1" in out, out
        assert "page=0" in out and "cc=1" in out, out
        _, out = run("--cc", "--muted", "--knob", "turn:-1;wait:600", "--swipe", "wait:10")
        assert "[sim] volume=" not in out, out  # muted: turning down stays silent
        _, out = run("--cc", "--muted", "--knob", "turn:1;wait:600", "--swipe", "wait:10")
        assert "[sim] volume=55 muted=0 commit=1" in out, out
        loud_muted, out = run("--cc", "--muted", "--volume", "100", "--knob", "turn:1;wait:600")
        assert "[sim] volume=100 muted=0 commit=1" in out, out
        assert loud_muted == run("--cc", "--volume", "100", "--knob", "turn:1;wait:600")[0]

        # The mute card toggles; unmuting at 0 % comes back at 50 %. A drag also unmutes.
        _, out = run("--swipe", f"{OPEN};{CARD};{CARD}")
        assert "[sim] volume=50 muted=1 commit=1" in out and "[sim] volume=50 muted=0 commit=1" in out, out
        _, out = run("--volume", "0", "--swipe", f"{OPEN};{CARD}")
        assert "[sim] volume=50 muted=0 commit=1" in out, out
        _, out = run("--muted", "--swipe", f"{OPEN};{VOLUME},200,{VOLUME},160")
        assert "muted=0 commit=1" in out, out

        # What it shows: levels, the mute, the language and the speaker link all change the frame.
        base, _ = run("--cc")
        frames = {base}
        for args in (("--volume", "80"), ("--brightness", "30"), ("--muted",), ("--lang", "en")):
            frame, _ = run("--cc", *args)
            assert frame not in frames, args
            frames.add(frame)
        data = json.loads(Path(fixture).read_text())
        data.setdefault("_sim", {})["ext_link"] = False
        offline = Path(tmp) / "offline.json"
        offline.write_text(json.dumps(data))
        frame, _ = run("--cc", fx=str(offline))
        assert frame not in frames
        closed, _ = run()
        assert closed != base


if __name__ == "__main__":
    main()

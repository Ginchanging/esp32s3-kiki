"""The 2x4 toolbox, the status sign, Now Playing and the knob arcade on the shared UI."""

import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

# Screen coordinates of the eight menu cards (tile y + the 24 px top bar).
CARDS = {
    "pomodoro": (63, 84), "calendar": (177, 84), "sit": (63, 144), "health": (177, 144),
    "arcade": (63, 204), "sign": (177, 204), "music": (63, 264), "wifi": (177, 264),
}
BACK = "tap:26,37,1"
WHEEL = "turn:1;wait:400;click;wait:500"  # arcade menu: focus the wheel, open it


def main():
    sim, fixture = sys.argv[1:]
    with TemporaryDirectory() as tmp:
        bmp = Path(tmp) / "frame.bmp"

        def run(*args):
            result = subprocess.run([sim, "--shot", str(bmp), "--scale", "1", "--fixture", fixture, *args],
                                    check=True, capture_output=True, text=True)
            return bmp.read_bytes(), result.stdout

        def frame(*args):
            return run(*args)[0]

        # Every card opens its tool, and the back button returns to the menu.
        for tool, (x, y) in CARDS.items():
            _, out = run("--page", "3", "--swipe", f"tap:{x},{y},1;{BACK}")
            assert f"page 3 -> 3  tool none -> {tool}" in out, out
            assert f"page 3 -> 3  tool {tool} -> none" in out, out

        # Nothing scrolls on the menu or the room, so the vertical shortcut still works.
        _, out = run("--page", "3", "--swipe", "120,100,120,250")
        assert "page 3 -> 0" in out, out
        _, out = run("--page", "0", "--swipe", "120,250,120,90")
        assert "page 0 -> 3" in out, out
        # The knob walks the eight cards and opens the focused one.
        _, out = run("--page", "3", "--knob", "turn:5;click;wait:500", "--swipe", "wait:10")
        assert "tool=sign" in out, out
        assert frame("--page", "3", "--knob", "turn:2") != frame("--page", "3"), "knob focus must show"

        # Status sign: tapping a card hangs it full screen, any tap takes it down.
        for lang in ("zh", "en"):
            assert frame("--tool", "sign", "--lang", lang, "--swipe", "tap:63,113,1") == \
                frame("--sign", "dnd", "--lang", lang)
            assert frame("--sign", "dnd", "--lang", lang, "--swipe", "tap:120,160,1") == \
                frame("--tool", "sign", "--lang", lang)
        assert frame("--tool", "sign", "--knob", "turn:1;click;wait:500") == frame("--sign", "onair")
        assert frame("--sign", "onair", "--knob", "click;wait:500") == frame("--tool", "sign", "--knob", "turn:1")
        signs = {frame("--sign", s) for s in ("dnd", "onair", "brb", "sleep", "custom:午饭去啦")}
        assert len(signs) == 5
        # A language rebuild keeps the sign up; leaving Tools takes it down.
        assert frame("--sign", "dnd", "--swipe", "lang") == frame("--sign", "dnd", "--lang", "en")
        _, out = run("--sign", "brb", "--knob", "click;click;click")
        assert frame("--sign", "brb", "--knob", "click;click;click") == frame("--knob", "click;click;click")

        # Now Playing: the room bubble opens the music page; stop and garbage change nothing else.
        song = "夜曲 - 周杰伦"
        assert frame("--music", song, "--ms", "300") != frame("--ms", "300")
        _, out = run("--music", song, "--swipe", "tap:120,228,1")
        assert "page 0 -> 3  tool none -> music" in out, out
        _, out = run("--swipe", "tap:120,228,1")
        assert "tool none -> music" not in out, out
        assert frame("--music", "stop", "--ms", "300") == frame("--ms", "300")
        assert frame("--tool", "music", "--music", song) != frame("--tool", "music")
        paused = '{"v":1,"p":0,"t":"晴天","a":"周杰伦","s":"mac","d":269,"e":42}'
        assert frame("--tool", "music", "--music", paused) != frame("--tool", "music", "--music", song)

        # Arcade: the wheel clicks past its pegs and settles; the fish game ends by itself.
        _, out = run("--tool", "arcade", "--knob", WHEEL + ";turn:8;wait:6000")
        assert out.count("[sim] sfx=tick") >= 6 and "[sim] sfx=win" in out, out
        _, out = run("--tool", "arcade", "--knob", "click;wait:500;click;wait:60000")
        assert "[sim] sfx=miss" in out, out
        # The mute switch silences the speaker and is saved.
        # (--knob runs before --swipe, so this one is all touch: mute, wheel card, Spin.)
        _, out = run("--tool", "arcade", "--swipe", "tap:212,39,1;tap:120,225,1;wait:300;tap:194,273,1;wait:6000")
        assert "tool=arcade" in out and "[sim] sfx=" not in out and "[sim] arcade best=0 muted=1" in out, out
        _, out = run("--tool", "arcade", "--swipe", "tap:120,225,1;wait:300;tap:194,273,1;wait:6000")
        assert "[sim] sfx=win" in out, out
        # The back button leaves a game for the arcade menu, then the arcade for Tools.
        _, out = run("--tool", "arcade", "--knob", "click;wait:500", "--swipe", f"{BACK};{BACK}")
        assert "tool arcade -> arcade" in out and "tool arcade -> none" in out, out
        # Sideways drags on the fish field steer Kiki instead of changing pages.
        _, out = run("--tool", "arcade", "--knob", "click;wait:500", "--swipe", "60,150,200,150")
        assert "page 3 -> 3" in out, out
        for lang in ("zh", "en"):
            assert frame("--tool", "arcade", "--lang", lang, "--knob", WHEEL) != \
                frame("--tool", "arcade", "--lang", lang)


if __name__ == "__main__":
    main()

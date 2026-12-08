"""The 2x4 toolbox and its status sign, music, arcade and spectrum views."""

import subprocess
import sys
from pathlib import Path
from struct import unpack_from
from tempfile import TemporaryDirectory

# Screen coordinates of the eight menu cards (tile y + the 24 px top bar).
CARDS = {
    "pomodoro": (63, 84), "calendar": (177, 84), "sit": (63, 144), "health": (177, 144),
    "arcade": (63, 204), "sign": (177, 204), "music": (63, 264), "wifi": (177, 264),
}
BACK = "tap:26,37,1"
WHEEL = "turn:1;wait:400;click;wait:500"  # arcade menu: focus the wheel, open it
YELLOW = (255, 210, 98)  # T_WARN after the simulator's RGB565 conversion


def pixel(bmp, x, y):
    width, height = unpack_from("<II", bmp, 18)
    stride = (width * 3 + 3) & ~3
    pos = 54 + (height - 1 - y) * stride + x * 3
    return tuple(reversed(bmp[pos:pos + 3]))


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

        x, y = CARDS["wifi"]
        # x=234 is inside the entry's extra hit area, outside the visible button.
        open_spectrum = f"tap:{x},{y},1;tap:234,39,1"
        for lang in ("zh", "en"):
            args = ("--lang", lang)
            chart = frame("--page", "3", *args, "--swipe", f"{open_spectrum};wait:3100")
            greens = [sum(g > 80 and g > 2 * r and g > b + 30
                          for r, g, b in (pixel(chart, x, y) for x in range(20, 220)))
                      for y in range(145, 152)]
            assert max(greens) > 80, greens
            assert frame("--page", "3", *args, "--swipe", f"{open_spectrum};{BACK}") == frame("--tool", "wifi", *args)
            assert frame("--page", "3", *args, "--swipe", f"{open_spectrum};{BACK};{BACK}") == frame("--page", "3", *args)
        filled = frame("--spectrum")
        selected = frame("--spectrum", "--swipe", "tap:107,201,1")
        assert pixel(filled, 81, 201) != pixel(selected, 81, 201)  # CH6's left edge
        assert frame("--spectrum", "--knob", "turn:1") != filled
        assert frame("--tool", "wifi", "--knob", "turn:1") != frame("--tool", "wifi")
        assert frame("--spectrum", "--knob", "click;wait:500") == frame("--tool", "wifi")
        assert frame("--spectrum", "--swipe", "lang") == frame("--tool", "wifi", "--lang", "en")
        paused = ("--spectrum", "--ext-ota", "42")
        assert frame(*paused, "--ms", "4000") == frame(*paused) != filled

        # Nothing scrolls on the menu or the room, so the vertical shortcut still works.
        _, out = run("--page", "3", "--swipe", "120,100,120,250")
        assert "page 3 -> 0" in out, out
        _, out = run("--page", "0", "--swipe", "120,250,120,90")
        assert "page 0 -> 3" in out, out
        # The knob walks the eight cards and opens the focused one.
        _, out = run("--page", "3", "--knob", "turn:5;click;wait:500", "--swipe", "wait:10")
        assert "tool=sign" in out, out
        menus = (
            (("--page", "3"), (63, 58), (177, 58)),
            (("--tool", "arcade"), (120, 62), (120, 174)),
            (("--tool", "sign"), (63, 62), (177, 62)),
        )
        for args, first, second in menus:
            default = frame(*args)
            assert pixel(default, *first) != YELLOW and pixel(default, *second) != YELLOW, args
            # The simulator takes a final 150 ms to settle the layout.
            before = frame(*args, "--knob", "turn:1;wait:9840")
            assert pixel(before, *first) != YELLOW and pixel(before, *second) == YELLOW, args
            assert frame(*args, "--knob", "turn:1;wait:9850") == default, args
            resumed = frame(*args, "--knob", "turn:1;wait:9000;turn:-1;wait:1200")
            assert pixel(resumed, *first) == YELLOW and pixel(resumed, *second) != YELLOW, args
            assert frame(*args, "--knob", "turn:1;wait:9000;turn:-1;wait:9850") == default, args
            assert frame(*args, "--knob", "turn:1", "--swipe", "lang") == frame(*args, "--lang", "en"), args
        assert frame("--page", "3", "--knob", "turn:1;hold:1;wait:500;hold:-1;wait:500") == frame("--page", "3")
        assert frame("--page", "3", "--knob", "turn:1;click;wait:500", "--swipe", BACK) == frame("--page", "3")
        expired_click = "turn:1;wait:10000;click;wait:500"
        _, out = run("--page", "3", "--knob", expired_click, "--swipe", "wait:10")
        assert "tool=calendar" in out, out
        assert frame("--tool", "arcade", "--knob", expired_click) == frame("--tool", "arcade", "--knob", WHEEL)
        assert frame("--tool", "arcade", "--knob", WHEEL, "--swipe", BACK) == frame("--tool", "arcade")
        assert frame("--tool", "sign", "--knob", expired_click) == frame("--sign", "onair")

        # Status sign: tapping a card hangs it full screen, any tap takes it down.
        for lang in ("zh", "en"):
            assert frame("--tool", "sign", "--lang", lang, "--swipe", "tap:63,113,1") == \
                frame("--sign", "dnd", "--lang", lang)
            assert frame("--sign", "dnd", "--lang", lang, "--swipe", "tap:120,160,1") == \
                frame("--tool", "sign", "--lang", lang)
        assert frame("--tool", "sign", "--knob", "turn:1;click;wait:500") == frame("--sign", "onair")
        assert frame("--sign", "onair", "--knob", "click;wait:500") == frame("--tool", "sign")
        signs = {frame("--sign", s) for s in ("dnd", "onair", "brb", "sleep", "custom:午饭去啦")}
        assert len(signs) == 5
        # A language rebuild keeps the sign up; leaving Tools takes it down.
        assert frame("--sign", "dnd", "--swipe", "lang") == frame("--sign", "dnd", "--lang", "en")
        _, out = run("--sign", "brb", "--knob", "click;click;click")
        # (On the room itself single clicks act at once and pet Kiki, so compare with the plain room.)
        assert frame("--sign", "brb", "--knob", "click;click;click") == frame()
        assert frame("--knob", "click") != frame()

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

        # Full screen: a tap on the stage (or a knob click) opens it over the whole screen, any tap
        # or a second click closes it, a swipe never turns the page. Paused songs keep frames still.
        music = ("--tool", "music", "--music", paused)
        stage = "tap:120,110,1"
        normal, full = frame(*music), frame(*music, "--swipe", stage)
        assert full != normal and pixel(full, 4, 4) != pixel(normal, 4, 4)  # the top bar is covered
        assert frame(*music, "--swipe", stage + ";tap:120,300,1") == normal
        assert frame(*music, "--knob", "click;wait:600") == full
        assert frame(*music, "--knob", "click;wait:600;click;wait:600") == normal
        _, out = run(*music, "--swipe", stage + ";200,160,30,160")
        assert "page 3 -> 3  tool music -> music" in out.splitlines()[-2], out
        assert frame(*music, "--swipe", stage + ";200,160,30,160") == normal
        empty = ("--tool", "music", "--player", "empty")
        assert frame(*empty, "--swipe", stage) == frame(*empty)  # nothing playing, no records: no full screen
        # Nothing playing: the music tool is Kiki's record list; a tap on a song plays it on the speaker.
        _, out = run("--tool", "music", "--swipe", stage + ";wait:300")
        assert "[sim] player action=1 track=1" in out, out  # the second card sits under the old stage
        started = frame("--tool", "music", "--swipe", stage + ";wait:300")
        assert started != frame("--tool", "music") and started != frame("--tool", "music", "--player", "paused:2")
        _, out = run("--tool", "music", "--player", "demo", "--swipe", "tap:120,273,1;wait:300")
        assert "[sim] player action=2 track=-1" in out, out
        _, out = run("--tool", "music", "--player", "playing:1", "--swipe", "tap:192,273,1;wait:300")
        assert "[sim] player action=3 track=-1" in out, out
        _, out = run("--tool", "music", "--player", "playing:1", "--focus", "sleep")
        assert "[sim] player action=5 track=-1" in out, out
        _, out = run(*music, "--knob", "click;wait:600", "--swipe", BACK)
        assert "tool music -> music" in out, out  # the back button is covered too
        # With a cover: the sleeve on the stage, the cover full screen, the vinyl without one.
        covered = frame(*music, "--cover", "demo")
        assert covered != normal
        full_cover = frame(*music, "--cover", "demo", "--swipe", stage)
        assert full_cover not in (full, covered)
        assert frame(*music, "--cover", "demo", "--swipe", stage + ";tap:120,300,1") == covered
        assert frame(*music, "--cover", "demo", "--lang", "en", "--swipe", stage) != full_cover

        # Arcade: the wheel clicks past its pegs and settles; the fish game ends by itself.
        _, out = run("--tool", "arcade", "--knob", WHEEL + ";turn:8;wait:6000")
        assert out.count("[sim] sfx=tick") >= 6 and "[sim] sfx=win" in out, out
        _, out = run("--tool", "arcade", "--knob", "click;wait:500;click;wait:60000")
        assert "[sim] sfx=miss" in out, out
        # The speaker button is the control center's global mute: it silences the speaker and is saved.
        # (--knob runs before --swipe, so this one is all touch: mute, wheel card, Spin.)
        _, out = run("--tool", "arcade", "--swipe", "tap:212,39,1;tap:120,225,1;wait:300;tap:194,273,1;wait:6000")
        assert "tool=arcade" in out and "[sim] sfx=" not in out and "[sim] volume=50 muted=1 commit=1" in out, out
        # Muted (or at 0 %) from the control center, the arcade stays silent too; a tap unmutes it.
        for level in (("--muted",), ("--volume", "0")):
            _, out = run("--tool", "arcade", *level, "--swipe", "tap:120,225,1;wait:300;tap:194,273,1;wait:6000")
            assert "[sim] sfx=" not in out, (level, out)
        _, out = run("--tool", "arcade", "--muted", "--swipe", "tap:212,39,1")
        assert "[sim] volume=50 muted=0 commit=1" in out, out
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

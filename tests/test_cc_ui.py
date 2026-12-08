"""The control center: a swipe down on Kiki's room, Now Playing, brightness and volume bars,
the global mute, and Focus (quiet / sleep / status sign)."""

import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

OPEN = "120,60,120,250"  # a swipe down on the room
VOLUME = 170  # x of the volume bar (screen y 96-240); the brightness bar is at x 70
CARD = "tap:170,284,1"  # the mute tile at the bottom right
FOCUS = "tap:70,290,1"  # the focus tile at the bottom left
QUIET, SLEEP, SIGN = "tap:120,102,1", "tap:120,160,1", "tap:120,218,1"  # rows of the focus list
BACK = "tap:60,49,1"  # the list's back arrow
MUSIC = "tap:120,60,1"  # the Now Playing card at the top


def black(bmp):
    return not any(bmp[54:])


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
        for close in ("120,250,120,80", "120,80,120,4", "tap:20,150,1"):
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
        steps = [line for line in out.splitlines() if line.startswith("[sim] volume=")]
        assert steps[0] in ("[sim] volume=55 muted=0 commit=0", "[sim] volume=60 muted=0 commit=0"), out
        assert out.count("commit=1") == 1 and steps[-1].endswith("commit=1"), out
        _, out = run("--swipe", f"{OPEN};70,110,70,300")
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

        # Now Playing: the card opens the music tool; without a song it does nothing.
        song = ("--music", "晴天 - 周杰伦")
        playing, out = run(*song, "--swipe", f"{OPEN};wait:10")
        assert playing != run("--swipe", f"{OPEN};wait:10")[0]
        _, out = run(*song, "--swipe", f"{OPEN};{MUSIC};wait:100")
        assert "wait 100 ms page=3 tool=music cc=0" in out, out
        _, out = run("--swipe", f"{OPEN};{MUSIC};wait:100")
        assert "wait 100 ms page=0 tool=none cc=1" in out, out

        record = ("--cc", "--player", "playing:1")
        paused, out = run(*record, "--swipe", "wait:300;tap:185,60,1;wait:100")
        assert "[sim] player action=2 track=-1" in out and "page=0 tool=none cc=1" in out, out
        assert paused == run("--cc", "--player", "paused:1")[0]
        _, out = run(*record, "--swipe", f"wait:300;{MUSIC};wait:100")
        assert "wait 100 ms page=3 tool=music cc=0" in out, out

        # Focus: the tile opens the list, the arrow comes back, the knob walks and picks rows.
        listed, out = run("--swipe", f"{OPEN};{FOCUS}")
        assert "cc 1 -> 1" in out and listed not in frames, out
        assert run("--swipe", f"{OPEN};{FOCUS};{BACK}")[0] == run("--swipe", f"{OPEN};wait:10")[0]
        _, out = run("--swipe", f"{OPEN};{FOCUS};{QUIET};{QUIET}")
        assert out.count("[sim] focus manual=quiet") == 1 and "[sim] focus manual=off" in out, out
        _, out = run("--cc", "--knob", "click;wait:400", "--swipe", "wait:10")
        assert "cc=0" in out, out  # a click on the levels still closes the panel
        _, out = run("--swipe", f"{OPEN};{FOCUS};{SIGN};wait:100")
        assert "wait 100 ms page=3 tool=sign cc=0" in out, out
        quiet, out = run("--focus", "quiet", "--cc")
        assert quiet != base and "[sim] focus manual=quiet" in out, out
        # Quiet: no popup for a Muse alert (the top bar keeps its colour), an agent that needs you
        # still pops up. Sleep: dark and nothing at all, except that agent, which lights it.
        top = lambda bmp: bmp[54 + (320 - 1 - 5) * 720 + 5 * 3: 54 + (320 - 1 - 5) * 720 + 5 * 3 + 3]
        plain, _ = run("--swipe", "wait:10")
        assert top(run("--muse", "hello")[0]) != top(plain)  # the popup dims the screen
        assert top(run("--focus", "quiet", "--muse", "hello")[0]) == top(plain)
        assert top(run("--focus", "quiet", "--agent", "attention")[0]) != top(plain)
        assert black(run("--focus", "sleep")[0])
        assert black(run("--focus", "sleep", "--muse", "hello")[0])
        assert black(run("--focus", "sleep", "--agent", "done")[0])
        assert not black(run("--focus", "sleep", "--agent", "attention")[0])
        # Flyovers wait while quiet is on (the outdoor scene never starts).
        assert run("--flyover", "--ms", "2400")[0] != run("--ms", "2400")[0]
        assert run("--focus", "quiet", "--flyover", "--ms", "2400")[0] == run("--focus", "quiet", "--ms", "2400")[0]

        # Sleep from the list: the panel goes and the screen is dark at once. The first touch only
        # lights it (the GitHub chip under it is not pressed); 30 s later it is dark again.
        dark, out = run("--swipe", f"{OPEN};{FOCUS};{SLEEP};wait:100")
        assert black(dark) and "[sim] focus manual=sleep" in out and "cc=0" in out, out
        lit, out = run("--focus", "sleep", "--swipe", "tap:30,290,1")
        assert not black(lit) and "page 0 -> 0" in out, out
        assert black(run("--focus", "sleep", "--swipe", "tap:30,290,1;wait:31000")[0])
        assert not black(run("--focus", "sleep", "--knob", "turn:1;wait:100")[0])
        _, out = run("--focus", "sleep", "--swipe", "tap:30,290,1;120,60,120,250;tap:70,290,1;tap:120,160,1")
        assert "[sim] focus manual=off" in out, out  # tapping sleep again in the list ends it
        # The automatic window, without a forced start: dark once nobody has touched it for 30 s.
        assert not black(run("--sleep-window", "00:00-23:59", "--swipe", "wait:10000")[0])
        assert black(run("--sleep-window", "00:00-23:59", "--swipe", "wait:31000")[0])


if __name__ == "__main__":
    main()

"""Exercise the toolbox, live radar view and reminder on the board's shared UI."""

import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory


def main():
    sim, fixture = sys.argv[1:]
    with TemporaryDirectory() as tmp:
        shot = Path(tmp) / "frame.bmp"
        snapshot = Path(tmp) / "sit.json"
        base = json.loads(Path(fixture).read_text())

        def run(*args, sit=None):
            source = fixture
            if sit is not None:
                base.setdefault("_sim", {})["sit"] = sit
                snapshot.write_text(json.dumps(base))
                source = str(snapshot)
            result = subprocess.run([sim, "--shot", str(shot), "--scale", "1", "--fixture", source, *args],
                                    check=True, capture_output=True, text=True)
            return shot.read_bytes(), result.stdout

        def frame(*args, sit=None):
            return run(*args, sit=sit)[0]

        for x, y, tool in ((63, 84, "pomodoro"), (177, 84, "calendar"), (63, 144, "sit"), (177, 144, "health")):
            _, out = run("--page", "3", "--swipe", f"tap:{x},{y},1;tap:26,37,1")
            assert f"page 3 -> 3  tool none -> {tool}" in out, out
            assert f"page 3 -> 3  tool {tool} -> none" in out, out

        live = {"link": "live", "phase": "present", "distance_cm": 86, "elapsed_s": 1694}
        reference = frame("--tool", "sit", sit=live)
        reopened, _ = run("--tool", "sit", "--swipe",
                          "tap:26,37,1;tap:63,144,1;tap:214,12,1;tap:214,12,1", sit=live)
        assert reopened == reference, "reopening and switching the live tool must retain the snapshot"
        _, out = run("--tool", "sit", "--swipe", "tap:120,38,2", sit=live)
        assert "page 3 -> 0  tool sit -> none" in out, out

        cases = ({"link": "waiting"}, {"link": "live"}, live,
                 {**live, "phase": "away", "distance_cm": 0},
                 {**live, "elapsed_s": 3720, "reminded": True}, {**live, "link": "stale"},
                 {**live, "enabled": False}, {"link": "error"})

        def lit(bmp):
            # Sample the centers of the tracks in the RGB565-expanded 240 × 320 BMP.
            row = 54 + (319 - 201) * 720
            return sum(bmp[row + (22 + i * 37) * 3 + 2] > 200 for i in range(6))

        for lang in ("zh", "en"):
            options = ("--tool", "sit", "--lang", lang)
            rendered = [frame(*options, sit=case) for case in cases]
            assert len(set(rendered)) == len(cases)
            assert rendered[5] == frame(*options, sit={"link": "stale"}), "stale state must hide cached readings"
            assert [lit(rendered[i]) for i in (0, 2, 3, 4, 5, 6)] == [0, 3, 3, 6, 0, 0]

        def pixel(bmp, x, y):
            pos = 54 + (319 - y) * 720 + x * 3
            return bmp[pos:pos + 3]

        demo = ("--sit-demo", "--ms", "1400")
        final = {}
        for lang in ("zh", "en"):
            options = ("--lang", lang)
            final[lang] = frame(*options, *demo)
            assert final[lang] == frame(*options, "--sit-demo", "--ms", "60000")
            assert pixel(final[lang], 36, 138) == b"\0\0\0"
            assert pixel(final[lang], 120, 75) != b"\0\0\0"
            assert pixel(frame(*options, "--sit-demo"), 36, 138) != b"\0\0\0", "iris must close in"
            for context in (("--tool", "sit"), ("--clock", "2"), ("--cc",)):
                assert frame(*context, *options, *demo) == final[lang], context
        assert final["zh"] != final["en"], "the narration and hint must follow the language"

        clock = ("--clock", "2")
        protected = ("turn:2;click;click;click;long;hold:1", "200,160,40,160;120,150,120,179;hold:120,160,850")
        bmp, out = run(*clock, *demo, "--knob", protected[0], "--swipe", protected[1])
        assert bmp == final["zh"], "only a short tap may dismiss the reminder"
        assert "clock 1 -> 1 style=2" in out, out
        bmp, out = run(*clock, "--sit-demo", "--swipe", "tap:120,160,1")
        assert bmp != final["zh"] and "clock 1 -> 1 style=2" in out, out
        bmp, out = run("--tool", "sit", "--sit-demo", "--swipe", "tap:26,37,1", sit=live)
        assert bmp == reference and "page 3 -> 3  tool sit -> sit" in out, out
        _, out = run("--cc", *demo, "--swipe", "wait:60000;tap:4,100,1;wait:12000;wait:3500")
        assert "cc 1 -> 1" in out, out
        assert "wait 12000 ms page=0 tool=none cc=1" in out, out
        assert "wait 3500 ms page=0 tool=none cc=0" in out, out

        assert frame(*demo, "--swipe", "lang") == final["en"]
        for alert, end in (("muse", "wait:6200"), ("ota", "ota-clear")):
            during = f"wait:350;{alert}"
            assert frame(*demo, "--swipe", during) == frame("--ms", "1400", "--swipe", during)
            assert frame(*demo, "--swipe", f"{during};{end}") == final["zh"], alert
        assert frame(*demo, "--swipe", "wait:1200;muse;wait:250;tap:120,263,1") == final["zh"]

        for alert in (("--flyover",), ("--ota", "countdown:3"), ("--focus", "quiet"), ("--focus", "sleep")):
            assert frame(*demo, *alert) == frame(*alert, "--ms", "1400"), alert
        assert frame(*demo, *clock, "--flyover") == final["zh"], "a flight deferred by the clock cannot block the reminder"


if __name__ == "__main__":
    main()

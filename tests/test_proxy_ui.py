"""Exercise the proxy page through rendered simulator frames, pointer gestures and the EC11."""
from pathlib import Path
import subprocess
import sys
import tempfile

sim, ok, degraded, fault, plain = sys.argv[1:]


with tempfile.TemporaryDirectory(prefix="kiki-proxy-ui-") as temp:
    def run(name, *args, fixture=ok, page=7):
        path = Path(temp) / f"{name}.bmp"
        run = subprocess.run(
            [sim, "--shot", str(path), "--fixture", fixture, "--page", str(page), "--ms", "100", *args],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, check=True, timeout=30,
        )
        frame = path.read_bytes()
        assert frame[:2] == b"BM" and len(frame) > 10000, run.stdout
        return run.stdout, frame

    _, chain = run("chain")
    _, aws = run("aws", "--proxy-tab", "1")
    _, transit = run("transit", "--proxy-tab", "2")
    assert len({chain, aws, transit}) == 3
    for i, (x, frame) in enumerate(zip((45, 120, 195), (chain, aws, transit))):
        out, actual = run(f"tap{i}", "--proxy-tab", str((i+1)%3), "--swipe", f"tap:{x},136,1")
        assert "page 7 -> 7" in out and actual == frame, out

    assert run("turn-right", "--knob", "turn:1")[1] == aws
    assert run("turn-left", "--knob", "turn:-1")[1] == transit
    assert run("turn-loop", "--knob", "turn:1;turn:1;turn:1")[1] == chain
    assert run("rebuild", "--swipe", "tap:195,136,1;lang;lang")[1] == transit
    english = run("english", "--proxy-tab", "2", "--lang", "en")[1]
    assert english != transit
    assert run("change-lang", "--swipe", "tap:195,136,1;lang")[1] == english

    out, _ = run("home", "--swipe", "tap:120,208,2")
    assert "page 7 -> 0" in out, out
    out, _ = run("tab-double", "--swipe", "tap:120,136,2")
    assert "page 7 -> 7" in out, out
    assert run("degraded", fixture=degraded)[1] != chain
    failed = run("fault", fixture=fault)[1]
    assert failed != chain
    assert run("event", "--proxy-event", fixture=fault)[1] != failed
    assert run("quiet", "--focus", "quiet", "--proxy-event", fixture=fault)[1] == run(
        "quiet-baseline", "--focus", "quiet", fixture=fault)[1]
    assert run("mail", "--proxy-event", "--ms", "6300", fixture=fault, page=4)[1] != run(
        "mail-empty", "--ms", "6300", fixture=fault, page=4)[1]
    assert run("waiting", fixture=plain)[1] != chain

print("proxy tab touch targets, rotary navigation, bilingual rebuild, wrap, popup and mailbox passed")

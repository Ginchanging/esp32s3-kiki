"""Exercise the full-height server list through the simulator's pointer."""
import json
import subprocess
import sys
import tempfile
from pathlib import Path

sim, source = sys.argv[1:]
fixture = json.loads(Path(source).read_text())
drag = "120,262,120,103"

with tempfile.TemporaryDirectory(prefix="kiki-servers-ui-") as tmp:
    def run(name, *args, data=fixture, page=2, lang="zh"):
        path = Path(tmp) / f"{name}.json"
        path.write_text(json.dumps(data))
        bmp = path.with_suffix(".bmp")
        result = subprocess.run(
            [sim, "--shot", str(bmp), "--scale", "1", "--fixture", str(path),
             "--page", str(page), "--lang", lang, "--ms", "100", *args],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, check=True, timeout=30,
        )
        frame = bmp.read_bytes()
        assert frame[:2] == b"BM" and len(frame) == 54 + 240*320*3
        return result.stdout, frame

    _, top = run("top")
    out, bottom = run("aws", "--swipe", drag)
    assert "page 2 -> 2" in out and bottom != top, out
    # BMP rows are bottom-up. Keep the top bar and page title above the scroll region.
    title_bytes = 56*240*3
    assert bottom[-title_bytes:] == top[-title_bytes:]
    assert run("refresh", "--swipe", drag+";ota-clear")[1] == bottom
    assert run("english", "--swipe", drag, lang="en")[1] != bottom

    original = fixture["servers"][:-1]
    aws = fixture["servers"][-1]
    pending = {**aws, "online": False, "reported_at": 0}
    offline = {**aws, "online": False, "reported_at": fixture["_sim"]["now"]-120}
    fault = {**aws, "services": [{"name": "Xray", "ok": False}]}
    for name, row in (("pending", pending), ("offline", offline), ("xray", fault)):
        data = {**fixture, "servers": original+[row]}
        # The positions of the original three cards stay fixed and the AWS
        # change is visible once the fourth card is on screen.
        assert run(name+"-top", data=data)[1] == top
        assert run(name+"-bottom", "--swipe", drag, data=data)[1] != bottom

    legacy = {**fixture, "servers": original}
    assert run("old-top", data=legacy)[1] == run("old-drag", "--swipe", drag, data=legacy)[1]
    assert run("home-four", page=0)[1] != run("home-three", data=legacy, page=0)[1]
    for gesture, page in (("200,210,40,210", 3), ("40,210,200,210", 1), ("tap:227,43,2", 0)):
        out, _ = run(f"gesture-{page}", "--swipe", drag+";"+gesture)
        assert f"page 2 -> {page}" in out, out

print("four server cards, scrolling, refresh, live/offline states and page gestures passed")

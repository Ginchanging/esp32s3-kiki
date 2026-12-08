#!/usr/bin/env bash
# Build the Kiki carrier board from board_spec.py: place, route, pour, DRC,
# net read-back, then JLCPCB Gerbers, 3D renders and a 1:1 fit-check PDF.
#
#   hardware/carrier/build.sh            -> hardware/carrier/out/
#
# Needs KiCad 10 in /Applications/KiCad and python3 with numpy.
set -euo pipefail
cd "$(dirname "$0")"

KICAD=/Applications/KiCad/KiCad.app/Contents
CLI="$KICAD/MacOS/kicad-cli"
[ -x "$CLI" ] || { echo "KiCad not found in /Applications/KiCad" >&2; exit 1; }
KPY=$(ls -d "$KICAD"/Frameworks/Python.framework/Versions/*/bin/python3 | head -1)
NAME=kiki_carrier

# Keep the last successful board and exports available during routing and DRC.
STAGE=$(mktemp -d "${TMPDIR:-/tmp}/kiki-carrier.XXXXXXXX")
trap 'rm -rf "$STAGE"' EXIT
OUT="$STAGE/out"
BOARD="$STAGE/$NAME.kicad_pcb"
cp "$NAME.kicad_dru" "$STAGE/"

mkdir -p "$OUT"
"$KPY" make_board.py place "$OUT"
python3 route.py "$OUT/pads.json" "$OUT/routes.json"

# Pour, check, drop any stitching via the pour could not reach, repeat.
for pass in 1 2 3; do
    "$KPY" make_board.py final "$OUT" "$BOARD"
    "$CLI" pcb drc --refill-zones --save-board --format json --severity-all \
        -o "$OUT/drc.json" "$BOARD" >/dev/null
    python3 route.py prune "$OUT/routes.json" "$OUT/drc.json" | tee "$OUT/prune.txt"
    grep -q 'removed 0 ' "$OUT/prune.txt" && break
done

python3 - "$OUT/drc.json" <<'EOF'
import json
import sys

with open(sys.argv[1]) as f:
    report = json.load(f)
violations = report["violations"]
unconnected = report["unconnected_items"]
errors = sum(v["severity"] == "error" for v in violations)
print(f"drc: {errors} errors, {len(violations) - errors} warnings, {len(unconnected)} unconnected")
for item in violations + unconnected:
    print(f'  {item["severity"]} {item["type"]}: {item["description"]}')
    for source in item.get("items", []):
        print(f'    {source["description"]} at {source.get("pos", {})}')
sys.exit(1 if violations or unconnected else 0)
EOF
"$KPY" make_board.py check "$BOARD"

G="$OUT/gerber"
"$CLI" pcb export gerbers --layers F.Cu,B.Cu,F.Mask,B.Mask,F.SilkS,B.SilkS,Edge.Cuts \
    --subtract-soldermask --check-zones -o "$G/" "$BOARD" >/dev/null
"$CLI" pcb export drill --format excellon --excellon-units mm --excellon-separate-th \
    -o "$G/" "$BOARD" >/dev/null
test -s "$G/$NAME-PTH.drl"
test -s "$G/$NAME-NPTH.drl"
(cd "$G" && zip -q ../kiki_carrier_jlc.zip ./*)

"$CLI" pcb render --side top --quality high --width 2000 --height 2300 -o "$OUT/render_top.png" "$BOARD" >/dev/null
"$CLI" pcb render --side bottom --quality high --width 2000 --height 2300 -o "$OUT/render_bottom.png" "$BOARD" >/dev/null
# The drawing layer adds the installed guard outline, cut template and print scale.
"$CLI" pcb export pdf --layers F.Fab,F.SilkS,Edge.Cuts,Dwgs.User --sketch-pads-on-fab-layers --mode-single \
    --exclude-refdes --exclude-value --scale 1 --black-and-white --drill-shape-opt 2 \
    -o "$OUT/fit_check_1to1.pdf" "$BOARD" >/dev/null
for L in F.Cu B.Cu; do
    "$CLI" pcb export svg --layers "$L,Edge.Cuts" --mode-single --exclude-drawing-sheet \
        -o "$OUT/copper_${L%%.*}.svg" "$BOARD" >/dev/null 2>&1 || true
done

mv "$BOARD" "$NAME.kicad_pcb"
rm -rf out
mv "$OUT" out
echo "done: out/kiki_carrier_jlc.zip, renders, fit_check_1to1.pdf"

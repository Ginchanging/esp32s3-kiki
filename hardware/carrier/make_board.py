"""Build the Kiki carrier board with KiCad's pcbnew (run with KiCad's own Python).

  make_board.py place  OUT_DIR            parts, outline, silkscreen -> OUT_DIR/pads.json
  make_board.py final  OUT_DIR BOARD      the same plus OUT_DIR/routes.json, GND pours -> BOARD
  make_board.py check  BOARD              read the saved board back and compare every pad's net

build.sh runs these in order with route.py between place and final.
"""
import json
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import board_spec as S  # noqa: E402
import pcbnew as p  # noqa: E402

FPDIR = "/Applications/KiCad/KiCad.app/Contents/SharedSupport/footprints"
SILK_W = 0.16      # JLCPCB: silkscreen lines >= 0.153 mm
LABEL = 1.0        # pin labels; JLCPCB legible minimum is 1 mm text height


def mm(v):
    return p.FromMM(v)


def pt(x, y):
    return p.VECTOR2I(mm(x), mm(y))


class Builder:
    def __init__(self):
        self.b = p.BOARD()
        self.b.SetCopperLayerCount(2)
        self.nets = {}
        self.fps = {}
        self.design_rules()

    # --- basics ---------------------------------------------------------
    def design_rules(self):
        ds = self.b.GetDesignSettings()
        ds.m_CopperEdgeClearance = mm(S.EDGE_CLEARANCE)
        ds.m_HoleClearance = mm(0.25)
        ds.m_MinThroughDrill = mm(S.VIA_DRILL)
        ds.m_ViasMinSize = mm(S.VIA_D)
        ds.m_TrackMinWidth = mm(0.2)
        nc = ds.m_NetSettings.GetDefaultNetclass()
        nc.SetClearance(mm(S.CLEARANCE))
        nc.SetTrackWidth(mm(S.TRACK))
        nc.SetViaDiameter(mm(S.VIA_D))
        nc.SetViaDrill(mm(S.VIA_DRILL))

    def net(self, name):
        if name is None:
            return None
        if name not in self.nets:
            n = p.NETINFO_ITEM(self.b, name)
            self.b.Add(n)
            self.nets[name] = n
        return self.nets[name]

    def segment(self, x1, y1, x2, y2, layer=p.F_SilkS, w=SILK_W):
        s = p.PCB_SHAPE(self.b)
        s.SetShape(p.SHAPE_T_SEGMENT)
        s.SetStart(pt(x1, y1))
        s.SetEnd(pt(x2, y2))
        s.SetLayer(layer)
        s.SetWidth(mm(w))
        self.b.Add(s)

    def arc(self, start, mid, end, layer, w):
        s = p.PCB_SHAPE(self.b)
        s.SetShape(p.SHAPE_T_ARC)
        s.SetArcGeometry(pt(*start), pt(*mid), pt(*end))
        s.SetLayer(layer)
        s.SetWidth(mm(w))
        self.b.Add(s)

    def circle(self, x, y, radius, layer, w):
        s = p.PCB_SHAPE(self.b)
        s.SetShape(p.SHAPE_T_CIRCLE)
        s.SetStart(pt(x, y))
        s.SetEnd(pt(x + radius, y))
        s.SetLayer(layer)
        s.SetWidth(mm(w))
        self.b.Add(s)

    def rect(self, x1, y1, x2, y2, layer=p.F_SilkS, w=SILK_W, dash=0.0):
        edges = [(x1, y1, x2, y1), (x2, y1, x2, y2), (x2, y2, x1, y2), (x1, y2, x1, y1)]
        for ax, ay, bx, by in edges:
            if not dash:
                self.segment(ax, ay, bx, by, layer, w)
                continue
            length = math.hypot(bx - ax, by - ay)
            n = max(1, int(length / (2 * dash)))
            for i in range(n):
                t0, t1 = (2 * i) * dash / length, min(1.0, (2 * i + 1) * dash / length)
                self.segment(ax + (bx - ax) * t0, ay + (by - ay) * t0,
                             ax + (bx - ax) * t1, ay + (by - ay) * t1, layer, w)

    def text(self, s, x, y, size=LABEL, layer=p.F_SilkS, angle=0, align="center", back=False):
        t = p.PCB_TEXT(self.b)
        t.SetText(s)
        t.SetPosition(pt(x, y))
        t.SetLayer(layer)
        t.SetTextSize(p.VECTOR2I(mm(size), mm(size)))
        t.SetTextThickness(mm(max(SILK_W, size * 0.15)))
        t.SetTextAngleDegrees(angle)
        t.SetHorizJustify({"left": p.GR_TEXT_H_ALIGN_LEFT, "right": p.GR_TEXT_H_ALIGN_RIGHT,
                           "center": p.GR_TEXT_H_ALIGN_CENTER}[align])
        if back:
            t.SetMirrored(True)
        self.b.Add(t)
        return t

    def arrow(self, x, y, dx, length=4.0, w=0.3):
        """Horizontal arrow from (x, y) pointing in direction dx (+1 right, -1 left)."""
        tip = x + dx * length
        self.segment(x, y, tip, y, w=w)
        self.segment(tip, y, tip - dx * 1.2, y - 1.0, w=w)
        self.segment(tip, y, tip - dx * 1.2, y + 1.0, w=w)

    # --- board content ----------------------------------------------------
    def outline(self):
        o = S.BOARD
        x1, y1, x2, y2, r = o["x1"], o["y1"], o["x2"], o["y2"], o["r"]
        e, w = p.Edge_Cuts, 0.1
        self.segment(x1 + r, y1, x2 - r, y1, e, w)
        self.segment(x2, y1 + r, x2, y2 - r, e, w)
        self.segment(x2 - r, y2, x1 + r, y2, e, w)
        self.segment(x1, y2 - r, x1, y1 + r, e, w)
        k = r * (1 - math.sqrt(0.5))
        self.arc((x2 - r, y1), (x2 - k, y1 + k), (x2, y1 + r), e, w)
        self.arc((x2, y2 - r), (x2 - k, y2 - k), (x2 - r, y2), e, w)
        self.arc((x1 + r, y2), (x1 + k, y2 - k), (x1, y2 - r), e, w)
        self.arc((x1, y1 + r), (x1 + k, y1 + k), (x1 + r, y1), e, w)

    def footprint(self, lib, name, ref, x, y, rot):
        fp = p.FootprintLoad(os.path.join(FPDIR, lib), name)
        if fp is None:
            raise SystemExit("footprint not found: %s/%s" % (lib, name))
        fp.SetReference(ref)
        fp.Reference().SetVisible(False)
        fp.Value().SetVisible(False)
        fp.SetPosition(pt(x, y))
        fp.SetOrientationDegrees(rot)
        self.b.Add(fp)
        self.fps[ref] = fp
        return fp

    def parts(self):
        for part in S.PARTS:
            fp = self.footprint(part["lib"], part["fp"], part["ref"], part["x"], part["y"], part["rot"])
            if part["ref"] in ("R1", "R2"):
                fp.SetValue(part["title"])
            pads = {pad.GetNumber(): pad for pad in fp.Pads()}
            if len(pads) != len(part["pins"]):
                raise SystemExit("%s: %d pads, spec has %d" % (part["ref"], len(pads), len(part["pins"])))
            for i, (net, _label) in enumerate(part["pins"]):
                n = self.net(net)
                if n is not None:
                    pads[str(i + 1)].SetNet(n)
            first = pads["1"].GetPosition()
            if abs(p.ToMM(first.x) - part["x"]) > 1e-3 or abs(p.ToMM(first.y) - part["y"]) > 1e-3:
                raise SystemExit("%s: pad 1 is not at the part origin" % part["ref"])
        # Both header rows must run left to right with pin k at pin_x(k).
        for ref in ("J1", "J3"):
            for pad in self.fps[ref].Pads():
                k = int(pad.GetNumber())
                if abs(p.ToMM(pad.GetPosition().x) - S.pin_x(k)) > 1e-3:
                    raise SystemExit("%s pin %d is not at x=%.2f" % (ref, k, S.pin_x(k)))
        for i, (x, y) in enumerate(S.HOLES):
            self.footprint("MountingHole.pretty", "MountingHole_3.2mm_M3", "H%d" % (i + 1), x, y, 0)
        for i, (x, y) in enumerate(S.USB_GUARD_HOLES, len(S.HOLES) + 1):
            self.footprint("MountingHole.pretty", "MountingHole_2.2mm_M2", "H%d" % i, x, y, 0)

    def silkscreen(self):
        # Pin labels next to every peripheral socket, reading outwards.
        for part in S.PARTS:
            ref = part["ref"]
            if ref in ("J1", "J3"):
                continue
            if ref in ("R1", "R2"):
                self.text(ref, part["x"] + 9.6, part["y"])
                continue
            fp = self.fps[ref]
            pads = {pad.GetNumber(): pad for pad in fp.Pads()}
            for i, (_net, label) in enumerate(part["pins"]):
                pos = pads[str(i + 1)].GetPosition()
                x = p.ToMM(pos.x)
                if ref == "AMP":               # under the module, below the socket
                    self.text(label, x, S.AMP_Y + 2.0, LABEL, angle=90, align="right")
                elif ref == "TOUCH":           # unrotated socket below the dev board
                    self.text(label, x, S.TOUCH_Y + 3.9, LABEL, angle=90, align="right")
                elif part["y"] < S.Y0:          # top row: body top is y - 2.35
                    self.text(label, x, part["y"] - 2.85, LABEL, angle=90, align="left")
                else:                           # bottom row (rotated): body bottom is y + 2.35
                    self.text(label, x, part["y"] + 2.85, LABEL, angle=90, align="right")
        # Header pin names between the rows (seen while the dev board is out).
        for k in range(1, 23):
            self.text(S.J3[k - 1], S.pin_x(k), S.Y0 + 1.75, 0.9, angle=90, align="right")
            self.text(S.J1[k - 1], S.pin_x(k), S.J1_Y - 1.75, 0.9, angle=90, align="left")
        # Socket titles. The level shifter connector sits in the lower left.
        for part in S.PARTS:
            if part["ref"] in ("J1", "J3", "AMP", "R1", "R2"):
                continue
            n = len(part["pins"])
            sign = 1 if part["rot"] == 0 else -1
            cx = part["x"] + sign * (n - 1) * 1.25
            if part["ref"] == "TOUCH":
                y = S.TOUCH_Y + 9.5
            else:
                y = S.Y0 + 6.3 if part["y"] < S.Y0 else S.J1_Y - 6.3
            tag = {"main": " (MAIN)", "ext": " (EXT)", "both": ""}[part["role"]]
            self.text(part["title"] + tag, cx, y, 1.0)
        # Dev board outline and orientation. The USB guard catches the reversed antenna.
        d = S.DEV
        for x1, y1, x2, y2 in ((d["x1"], d["y1"], d["x2"], d["y1"]), (d["x2"], d["y1"], d["x2"], d["y2"]),
                               (d["x2"], d["y2"], d["x1"], d["y2"])):
            self.segment(x1, y1, x2, y2, w=0.2)
        mid = (S.Y0 + S.J1_Y) / 2
        self.text("ESP32-S3 DevKitC-1 (N16R8)", (d["x1"] + d["x2"]) / 2, mid - 4.0, 1.3)
        self.text("ANTENNA LEFT, USB RIGHT", (d["x1"] + d["x2"]) / 2, mid - 1.8, 1.3)
        self.text("RGB / AMP SHARE GPIO4-6: FIT ONE", (d["x1"] + d["x2"]) / 2, mid + 0.5, 1.0)
        self.text("MAIN: SCREEN TOUCH RGB KNOB SHT30", (d["x1"] + d["x2"]) / 2, mid + 2.2, 1.0)
        self.text("EXT: AMP SHT30 LD2402", (d["x1"] + d["x2"]) / 2, mid + 3.9, 1.0)
        self.text("ANT", S.X0 + 3.6, mid - 3.0, 1.5)
        self.arrow(S.X0 + 5.6, mid, -1, length=4.4)
        # The strip right of the dev board stays visible once it is plugged in.
        ux = (d["x2"] + S.BOARD["x2"]) / 2
        self.text("USB", ux, mid - 4.0, 2.0, angle=90)
        self.arrow(d["x2"] + 1.2, mid + 1.0, 1, length=5.2)
        self.text("GUARD", ux, mid + 6.0, 1.2, angle=90)
        # Amp module footprint: header row at the top, speaker terminal at the bottom.
        a = [pad for pad in self.fps["AMP"].Pads()]
        ax1 = min(p.ToMM(q.GetPosition().x) for q in a) - 2.5
        ax2 = max(p.ToMM(q.GetPosition().x) for q in a) + 2.5
        self.rect(ax1, S.AMP_Y - 1.6, ax2, S.AMP_Y + S.AMP_DEPTH, dash=0.8)
        self.text("MAX98357A (EXT)", (ax1 + ax2) / 2, S.AMP_Y + 9.5, 1.3)
        self.text("LEVEL SHIFTER (MAIN)", (ax1 + ax2) / 2, S.AMP_Y + 12.0)
        self.text("SPEAKER", (ax1 + ax2) / 2, S.AMP_Y + S.AMP_DEPTH - 2.0, 1.2)
        # Back: name, date, and where JLCPCB may print its order number.
        bx = (S.BOARD["x1"] + S.BOARD["x2"]) / 2
        self.text("KIKI CARRIER v2  2026-12", bx, S.AMP_Y + 6.0, 1.5, p.B_SilkS, back=True)
        self.text("main + ext, fit per role", bx, S.AMP_Y + 8.6, 1.0, p.B_SilkS, back=True)
        self.text("JLCJLCJLCJLC", bx, S.AMP_Y + 12.0, 1.0, p.B_SilkS, back=True)

    def fit_drawing(self):
        # Drawing layer goes in the fit PDF. The only fabricated guard features
        # are the two mounting holes in the carrier.
        g = S.USB_GUARD
        x, y = g["x"], g["y"]
        layer, w = p.Dwgs_User, 0.15
        self.text("KIKI CARRIER V2 FIT CHECK", (S.BOARD["x1"] + S.BOARD["x2"]) / 2,
                  S.BOARD["y1"] - 2.5, 1.2, layer)
        self.rect(x - g["width"] / 2, y - g["length"] / 2,
                  x + g["width"] / 2, y + g["length"] / 2, layer, w, dash=1)

        left, top = S.BOARD["x2"] + 9, S.Y0 + 4
        cx, cy = left + g["length"] / 2, top + g["width"] / 2
        self.rect(left, top, left + g["length"], top + g["width"], layer, w)
        for side in (-1, 1):
            self.circle(cx + side * g["pitch"] / 2, cy, g["drill"] / 2, layer, w)
        self.text("USB GUARD CUT TEMPLATE", cx, top - 2.0, 1.2, layer)
        self.text("%g x %g x %g mm insulating strip" % (g["length"], g["width"], g["thickness"]),
                  cx, top + 7.5, 1.0, layer)
        self.text("2 x %g mm holes, %g mm centres" % (g["drill"], g["pitch"]),
                  cx, top + 9.3, 1.0, layer)
        self.text("Fit above USB on %g mm nylon spacers" % g["height"],
                  cx, top + 11.1, 1.0, layer)
        self.segment(left, top + 17, left + 50, top + 17, layer, w)
        for x in (left, left + 50):
            self.segment(x, top + 16, x, top + 18, layer, w)
        self.text("50 mm print check", left + 25, top + 19, 1.0, layer)

    def keepouts(self):
        k = S.ANTENNA_KEEPOUT
        z = p.ZONE(self.b)
        z.SetIsRuleArea(True)
        ls = p.LSET()
        ls.AddLayer(p.F_Cu)
        ls.AddLayer(p.B_Cu)
        z.SetLayerSet(ls)
        z.SetDoNotAllowZoneFills(True)
        z.SetDoNotAllowTracks(True)
        z.SetDoNotAllowVias(True)
        z.SetDoNotAllowPads(False)
        z.SetDoNotAllowFootprints(False)
        o = z.Outline()
        o.NewOutline()
        for x, y in ((k["x1"], k["y1"]), (k["x2"], k["y1"]), (k["x2"], k["y2"]), (k["x1"], k["y2"])):
            o.Append(mm(x), mm(y))
        self.b.Add(z)

    def pours(self):
        o = S.BOARD
        gnd = self.net("GND")
        for i, layer in enumerate((p.F_Cu, p.B_Cu)):
            z = p.ZONE(self.b)
            z.SetLayer(layer)
            z.SetNetCode(gnd.GetNetCode())
            z.SetLocalClearance(mm(0.3))
            z.SetMinThickness(mm(0.25))
            z.SetThermalReliefGap(mm(0.5))
            z.SetThermalReliefSpokeWidth(mm(0.5))
            z.SetPadConnection(p.ZONE_CONNECTION_THERMAL)
            z.SetIslandRemovalMode(p.ISLAND_REMOVAL_MODE_ALWAYS)
            ol = z.Outline()
            ol.NewOutline()
            for x, y in ((o["x1"], o["y1"]), (o["x2"], o["y1"]), (o["x2"], o["y2"]), (o["x1"], o["y2"])):
                ol.Append(mm(x), mm(y))
            self.b.Add(z)

    # --- router exchange ---------------------------------------------------
    def dump_pads(self, path):
        pads, holes = [], []
        for fp in self.b.GetFootprints():
            for pad in fp.Pads():
                pos = pad.GetPosition()
                x, y = p.ToMM(pos.x), p.ToMM(pos.y)
                if pad.GetAttribute() == p.PAD_ATTRIB_NPTH:
                    holes.append({"x": x, "y": y, "d": p.ToMM(pad.GetDrillSize().x)})
                    continue
                size = pad.GetSize(p.F_Cu)
                w, h = p.ToMM(size.x), p.ToMM(size.y)
                ang = round(pad.GetOrientationDegrees()) % 180
                if ang == 90:
                    w, h = h, w
                elif ang != 0:
                    raise SystemExit("pad at odd angle %s" % ang)
                shape = {p.PAD_SHAPE_CIRCLE: "circle", p.PAD_SHAPE_OVAL: "oval",
                         p.PAD_SHAPE_RECT: "rect", p.PAD_SHAPE_ROUNDRECT: "rect"}[pad.GetShape(p.F_Cu)]
                net = pad.GetNetname() or None
                pads.append({"ref": fp.GetReference(), "pad": pad.GetNumber(), "net": net,
                             "x": x, "y": y, "w": w, "h": h, "shape": shape})
        data = {
            "grid": S.GRID, "origin": [S.X0, S.Y0], "board": S.BOARD,
            "clearance": S.CLEARANCE, "edge_clearance": S.EDGE_CLEARANCE,
            "hole_clearance": S.HOLE_CLEARANCE, "hole_keepout_r": S.HOLE_KEEPOUT_R,
            "keepouts": [S.ANTENNA_KEEPOUT], "track": S.TRACK, "power_track": S.POWER_TRACK,
            "via": [S.VIA_D, S.VIA_DRILL], "pads": pads, "holes": holes,
        }
        with open(path, "w") as f:
            json.dump(data, f, indent=1)

    def apply_routes(self, path):
        with open(path) as f:
            r = json.load(f)
        layers = {"F.Cu": p.F_Cu, "B.Cu": p.B_Cu}
        for t in r["tracks"]:
            tr = p.PCB_TRACK(self.b)
            tr.SetStart(pt(t["x1"], t["y1"]))
            tr.SetEnd(pt(t["x2"], t["y2"]))
            tr.SetWidth(mm(t["w"]))
            tr.SetLayer(layers[t["layer"]])
            tr.SetNet(self.net(t["net"]))
            self.b.Add(tr)
        for v in r["vias"]:
            via = p.PCB_VIA(self.b)
            via.SetPosition(pt(v["x"], v["y"]))
            via.SetViaType(p.VIATYPE_THROUGH)
            via.SetLayerPair(p.F_Cu, p.B_Cu)
            via.SetWidth(mm(S.VIA_D))
            via.SetDrill(mm(S.VIA_DRILL))
            via.SetNet(self.net(v["net"]))
            self.b.Add(via)
        return len(r["tracks"]), len(r["vias"])

    def build(self):
        self.outline()
        self.parts()
        self.silkscreen()
        self.fit_drawing()
        self.keepouts()


def check(board_path):
    b = p.LoadBoard(board_path)
    want = S.expected_pads()
    got = {}
    holes = []
    for fp in b.GetFootprints():
        ref = fp.GetReference()
        for pad in fp.Pads():
            if pad.GetAttribute() == p.PAD_ATTRIB_NPTH:
                pos, drill = pad.GetPosition(), pad.GetDrillSize()
                holes.append((pos.x, pos.y, drill.x, drill.y))
            else:
                got[(ref, pad.GetNumber())] = pad.GetNetname() or None
    bad = [(k, want.get(k, "<missing>"), got.get(k, "<missing>"))
           for k in sorted(want.keys() | got.keys())
           if want.get(k, "<missing>") != got.get(k, "<missing>")]
    for k, w, g in bad:
        print("MISMATCH %s pad %s: spec %s, board %s" % (k[0], k[1], w, g))
    # Check the supply, isolated header pads and the electrical
    # separation of the touch lines independently of the placement spec.
    required = {("J1", "1"): "+3V3", ("J1", "2"): "+3V3", ("J1", "21"): "+5V",
                ("J1", "22"): "GND", ("J3", "1"): "GND", ("J3", "21"): None, ("J3", "22"): None,
                ("SCREEN", "1"): "+5V", ("TOUCH", "1"): "+3V3", ("TOUCH", "2"): "GND",
                ("TOUCH", "7"): "+5V", ("R1", "1"): "+3V3", ("R2", "1"): "+3V3"}
    touch_nets = {
        "GPIO15": {("J1", "8"), ("TOUCH", "3"), ("R1", "2")},
        "GPIO16": {("J1", "9"), ("TOUCH", "4"), ("R2", "2")},
        "TOUCH_SDA_5V": {("SCREEN", "12"), ("TOUCH", "5")},
        "TOUCH_SCL_5V": {("SCREEN", "10"), ("TOUCH", "6")},
    }
    expected_holes = [(mm(x), mm(y), mm(d), mm(d))
                      for centres, d in ((S.HOLES, 3.2), (S.USB_GUARD_HOLES, S.USB_GUARD["drill"]))
                      for x, y in centres]
    if bad:
        return 1
    if any(got.get(k, "<missing>") != net for k, net in required.items()):
        print("check: supply or reverse-insertion pin mismatch")
        return 1
    for net, pads in touch_nets.items():
        if {k for k, n in got.items() if n == net} != pads:
            print("check: incorrect endpoints for", net)
            return 1
    if sorted(holes) != sorted(expected_holes):
        print("check: mounting hole position or size mismatch")
        return 1
    print("check: %d pads and %d mounting holes match the spec" % (len(want), len(holes)))
    return 0


def main():
    cmd = sys.argv[1]
    if cmd == "check":
        return check(sys.argv[2])
    out = sys.argv[2]
    os.makedirs(out, exist_ok=True)
    bd = Builder()
    bd.build()
    if cmd == "place":
        bd.dump_pads(os.path.join(out, "pads.json"))
        p.SaveBoard(os.path.join(out, "placed.kicad_pcb"), bd.b)
        print("place: %d footprints, pads.json written" % len(bd.fps))
        return 0
    if cmd == "final":
        nt, nv = bd.apply_routes(os.path.join(out, "routes.json"))
        bd.pours()
        p.SaveBoard(sys.argv[3], bd.b)
        print("final: %d track segments, %d vias -> %s" % (nt, nv, sys.argv[3]))
        return 0
    raise SystemExit("unknown command " + cmd)


if __name__ == "__main__":
    sys.exit(main())

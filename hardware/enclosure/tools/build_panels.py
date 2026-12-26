"""Generate Kiki R4.1 cut contours, or verify the files shipped in cad/.

All dimensions are in mm. Before export the origin is on the bottom edge
of the front panel, centred horizontally. Each DXF has its own origin at
the lower left of its bounding box. Nothing is pre-offset for laser kerf.
"""

import argparse
import csv
import math
from itertools import combinations
from pathlib import Path
from zipfile import ZipFile

import ezdxf
from ezdxf import bbox
from shapely.geometry import LineString, Point, Polygon, box

ROOT = Path(__file__).resolve().parents[1]
CAD = ROOT / "cad"
RGB_PITCH = (12.5 + 8) / 2  # Average of outer and inner spans.
CSV_NAME = "R41-coordinates.csv"
HEADER = [
    "代号",
    "部件",
    "厚度mm",
    "件数",
    "序号",
    "形状",
    "中心X",
    "中心Y",
    "宽或直径",
    "高",
    "圆角",
    "注释",
]


def parts():
    """Shape tuples: (x,y,diameter) or (x,y,width,height,corner radius).
    The foot is a polygon instead. Each part starts with its outer contour.
    """
    panel = (0, 52, 106, 104, 6)
    posts = [(x, y, 3.45) for x in (-46, 46) for y in (7, 97)]
    front = [panel, *posts, (-15, 52, 51, 70.2, 0.5), (27, 52, 7.5)]
    front.extend((27, y, 16, 2, 1) for y in (18, 22, 26, 30))
    yield "A_Front", "前面板", 2, 1, front

    lcd = [(x, y, 3.4) for x in (-37, 7) for y in (13.96, 90.04)]
    tray = [
        (0, 52, 102, 100, 5),
        *posts,
        *lcd,
        (-17, 53, 59, 62, 4),
        (-15, 9.04, 38, 6, 2),
        (-15, 94.96, 38, 6, 2),
        (43.5, 52, 9, 21, 2),
        (21, 82 - RGB_PITCH / 2, 7, 2.4, 1.2),
        (21, 82 + RGB_PITCH / 2, 7, 2.4, 1.2),
        (43.5, 82, 9, 15, 2),
        (43.5, 24, 9, 15, 2),
    ]
    yield "B_Tray", "内托板", 3, 1, tray

    ties = [(x, y, 6, 2.5, 1.25) for x in (-33, -8) for y in (38, 76)]
    vents = [(x, y, 12, 2.45, 1.2) for y in (85, 90, 95) for x in (-36, -18, 0, 18, 36)]
    yield "C_Back", "背板", 3, 1, [panel, *posts, *ties, *vents]

    # Two identical feet. The 59 mm slot spans x=-1 to x=58.
    angle = math.radians(12)

    def bottom(x):
        return (-15 + math.sin(angle) * x) / math.cos(angle)

    foot = [
        (-19, bottom(-19)),
        (80, bottom(80)),
        (80, bottom(80) + 3),
        (62, 22),
        (58, 22),
        (58, -0.48),
        (-1, -0.48),
        (-1, 5),
        (-4, 5),
        (-19, bottom(-19) + 2),
    ]
    yield "D_Feet", "独立支脚", 5, 2, [foot]
    yield "E_Baffle", "感应区隔片", 3, 1, [(0, 0, 30, 14, 0.8)]


def outline(shape):
    """Quarter-circle bulges keep the laser path smooth, even on capsule slots."""
    if isinstance(shape, list):
        return [(x, y, 0) for x, y in shape]
    x, y, w, h, r = shape
    points = []
    for i, (a, b) in enumerate([(1, -1), (1, 1), (-1, 1), (-1, -1)]):
        cx = x + a * (w / 2 - r)
        cy = y + b * (h / 2 - r)
        for k in (0, 1):
            t = math.pi / 2 * (i - 1 + k)
            point = (
                cx + r * math.cos(t),
                cy + r * math.sin(t),
                0 if k else math.tan(math.pi / 8),
            )
            if points and math.dist(points[-1][:2], point[:2]) < 1e-6:
                points[-1] = point
            else:
                points.append(point)
    if math.dist(points[-1][:2], points[0][:2]) < 1e-6:
        points.pop()
    return points


def region(shape):
    """Use buffered geometry for web checks only, never to tessellate the DXF."""
    if isinstance(shape, list):
        return Polygon(shape)
    if len(shape) == 3:
        x, y, d = shape
        return Point(x, y).buffer(d / 2, quad_segs=60)
    x, y, w, h, r = shape
    a, b = w / 2 - r, h / 2 - r
    if min(a, b) < 0:
        raise ValueError(f"Invalid corner radius: {shape}")
    core = (
        box(x - a, y - b, x + a, y + b)
        if min(a, b) > 0
        else LineString([(x - a, y - b), (x + a, y + b)])
    )
    return core.buffer(r, quad_segs=40)


def check_webs(shapes):
    outer, *cuts = map(region, shapes)
    if not outer.is_valid or any(not g.is_valid or not outer.contains(g) for g in cuts):
        raise ValueError("Invalid or out-of-bounds contour")
    gaps = [outer.boundary.distance(g) for g in cuts]
    gaps.extend(a.distance(b) for a, b in combinations(cuts, 2))
    if gaps and min(gaps) < 2 - 1e-6:
        raise ValueError(f"Less than 2 mm of material between contours: {min(gaps)}")
    return outer.bounds


def draw(shapes, part, rows):
    x0, y0, x1, y1 = check_webs(shapes)
    drawing = ezdxf.new("R2000")
    drawing.units = ezdxf.units.MM
    drawing.header["$MEASUREMENT"] = 1
    drawing.layers.add("CUT", color=7)
    ms = drawing.modelspace()
    attrs = {"layer": "CUT"}

    def num(n):
        return f"{n:.3f}".rstrip("0").rstrip(".")

    for i, s in enumerate(shapes):
        if isinstance(s, list):
            for j, (x, y) in enumerate(s):
                rows.append(
                    [
                        *part,
                        j,
                        "外轮廓顶点",
                        num(x - x0),
                        num(y - y0),
                        "",
                        "",
                        "",
                        "按序闭合",
                    ]
                )
        else:
            x, y = num(s[0] - x0), num(s[1] - y0)
            if len(s) == 3:
                rows.append([*part, i, "圆孔", x, y, num(s[2]), "", "", ""])
                ms.add_circle((s[0] - x0, s[1] - y0), s[2] / 2, dxfattribs=attrs)
                continue
            rows.append([*part, i, "开口" if i else "外框", x, y, *map(num, s[2:]), ""])
        ms.add_lwpolyline(
            [(x - x0, y - y0, b) for x, y, b in outline(s)],
            format="xyb",
            close=True,
            dxfattribs=attrs,
        )
    drawing.set_modelspace_vport(
        height=(y1 - y0) * 1.3, center=((x1 - x0) / 2, (y1 - y0) / 2)
    )
    return drawing


def contours(drawing):
    # Ignore timestamps, object handles and other exporter metadata.
    for e in drawing.modelspace():
        if e.dxf.layer != "CUT":
            raise ValueError(f"Unexpected layer {e.dxf.layer}")
        if e.dxftype() == "CIRCLE":
            yield (*e.dxf.center, e.dxf.radius)
        elif e.dxftype() == "LWPOLYLINE" and e.closed:
            yield tuple(e.get_points("xyseb"))
        else:
            raise ValueError(f"Unexpected or open contour {e.dxftype()}")


def verify_dxf(path, expected):
    drawing = ezdxf.readfile(path)
    audit = drawing.audit()
    if audit.errors or audit.fixes or drawing.units != ezdxf.units.MM:
        raise ValueError(f"Invalid DXF or units: {path}")
    if list(contours(drawing)) != list(contours(expected)):
        raise ValueError(f"Cut paths differ: {path}")
    size = bbox.extents(drawing.modelspace()).size
    print(
        f"{path.name}: {size.x:.3f} x {size.y:.3f} mm, {len(drawing.modelspace())} contours"
    )


def verify_quote(names):
    files = {f"DXF/{name}": name for name in names}
    files["00-询价说明.txt"] = "R41-Quote.txt"
    for name in (CSV_NAME, "R41-Fit-check.pdf"):
        files[f"参考尺寸/{name}"] = name
    with ZipFile(CAD / "Kiki-R4.1-Quote.zip") as archive:
        if sorted(archive.namelist()) != sorted(files):
            raise ValueError("Quote archive file list differs from the manifest")
        for key, name in files.items():
            if archive.read(key) != (CAD / name).read_bytes():
                raise ValueError(f"Stale copy in quote archive: {name}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--check",
        action="store_true",
        help="Verify the published CAD and shop ZIP without writing files",
    )
    args = parser.parse_args()
    directory = CAD if args.check else ROOT / "out"
    if not args.check:
        directory.mkdir(exist_ok=True)
    rows = [HEADER]
    names = []
    for code, label, thick, qty, shapes in parts():
        doc = draw(shapes, (code, label, thick, qty), rows)
        name = f"R41_{code}_{thick}mm_x{qty}.dxf"
        names.append(name)
        if not args.check:
            doc.saveas(directory / name)
        verify_dxf(directory / name, doc)
    if args.check:
        with (CAD / CSV_NAME).open(encoding="utf-8-sig", newline="") as f:
            if list(csv.reader(f)) != [list(map(str, row)) for row in rows]:
                raise ValueError("Coordinates differ from drawing spec")
        verify_quote(names)
        print("R4.1 coordinates and quote package match.")
    else:
        with (directory / CSV_NAME).open("w", encoding="utf-8-sig", newline="") as f:
            csv.writer(f).writerows(rows)


if __name__ == "__main__":
    main()

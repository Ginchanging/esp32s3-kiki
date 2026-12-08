#!/usr/bin/env python3
"""Two-layer grid router for the Kiki carrier board.

  route.py pads.json routes.json

Reads the pads written by `make_board.py place` and writes track segments and
vias for `make_board.py final`. KiCad's DRC is the final judge; this router is
conservative (clearance plus a small margin) so its output should pass.

The grid is 0.127 mm, aligned with the dev-board header pins, so a track can run
exactly midway between two neighbouring pins. Every net is a tree: each terminal
is joined to what the net already has by an A* search over both layers, with a
via costing a few millimetres of track. Nets that fail are moved to the front
and the whole board is routed again.
"""
import heapq
import json
import math
import sys

import numpy as np

LAYERS = ("F.Cu", "B.Cu")
MARGIN = 0.03        # extra clearance on top of the rule, for grid rounding
VIA_COST = 24.0      # in grid steps (~3 mm of track)
SQ2 = math.sqrt(2.0)
DIRS = [(1, 0, 1.0), (-1, 0, 1.0), (0, 1, 1.0), (0, -1, 1.0),
        (1, 1, SQ2), (1, -1, SQ2), (-1, 1, SQ2), (-1, -1, SQ2)]


class Grid:
    def __init__(self, d):
        self.g = d["grid"]
        b = d["board"]
        ox, oy = d["origin"]
        # Grid points line up with the origin (header pin J3-1).
        self.x0 = ox - math.ceil((ox - b["x1"]) / self.g) * self.g
        self.y0 = oy - math.ceil((oy - b["y1"]) / self.g) * self.g
        self.nx = int((b["x2"] - self.x0) / self.g) + 1
        self.ny = int((b["y2"] - self.y0) / self.g) + 1
        self.N = self.nx * self.ny

    def xy(self, i, j):
        return self.x0 + i * self.g, self.y0 + j * self.g

    def window(self, x1, y1, x2, y2):
        """Index ranges and coordinate meshes covering a box."""
        i1 = max(0, int(math.floor((x1 - self.x0) / self.g)))
        i2 = min(self.nx, int(math.ceil((x2 - self.x0) / self.g)) + 1)
        j1 = max(0, int(math.floor((y1 - self.y0) / self.g)))
        j2 = min(self.ny, int(math.ceil((y2 - self.y0) / self.g)) + 1)
        if i1 >= i2 or j1 >= j2:
            return None
        X, Y = np.meshgrid(self.x0 + np.arange(i1, i2) * self.g, self.y0 + np.arange(j1, j2) * self.g)
        return (slice(j1, j2), slice(i1, i2)), X, Y


def dist_pad(pad, X, Y):
    """Distance from points to a pad's copper (negative inside)."""
    cx, cy, w, h = pad["x"], pad["y"], pad["w"], pad["h"]
    if pad["shape"] == "circle":
        return np.hypot(X - cx, Y - cy) - w / 2
    if pad["shape"] == "oval":
        if w >= h:
            dx = np.maximum(np.abs(X - cx) - (w - h) / 2, 0)
            return np.hypot(dx, Y - cy) - h / 2
        dy = np.maximum(np.abs(Y - cy) - (h - w) / 2, 0)
        return np.hypot(X - cx, dy) - w / 2
    dx = np.abs(X - cx) - w / 2
    dy = np.abs(Y - cy) - h / 2
    out = np.hypot(np.maximum(dx, 0), np.maximum(dy, 0))
    return out + np.minimum(np.maximum(dx, dy), 0)


def dist_seg(x1, y1, x2, y2, X, Y):
    vx, vy = x2 - x1, y2 - y1
    L2 = vx * vx + vy * vy
    if L2 == 0:
        return np.hypot(X - x1, Y - y1)
    t = np.clip(((X - x1) * vx + (Y - y1) * vy) / L2, 0, 1)
    return np.hypot(X - (x1 + t * vx), Y - (y1 + t * vy))


class Router:
    def __init__(self, d):
        self.d = d
        self.G = Grid(d)
        self.clear = d["clearance"]
        self.via_d = d["via"][0]
        widths = {d["track"]} | set(d["power_track"].values())
        # Coverage classes: one per track half-width, plus the via radius.
        self.classes = sorted({w / 2 for w in widths} | {self.via_d / 2})
        self.pads = d["pads"]
        names = sorted({p["net"] for p in self.pads if p["net"]})
        self.net_id = {n: i + 1 for i, n in enumerate(names)}
        self.terminals = {}
        for p in self.pads:
            if p["net"]:
                self.terminals.setdefault(p["net"], []).append(p)
        self.routable = [n for n, ps in self.terminals.items() if len(ps) > 1]

    def width(self, net):
        return self.d["power_track"].get(net, self.d["track"])

    # --- coverage -----------------------------------------------------------
    def reset(self):
        G = self.G
        self.cov = {(c, L): np.zeros((G.ny, G.nx), np.int32) for c in self.classes for L in (0, 1)}
        self.tracks, self.vias = [], []
        next_free = len(self.net_id) + 1
        for p in self.pads:
            if p["net"]:
                nid = self.net_id[p["net"]]
            else:
                nid, next_free = next_free, next_free + 1   # unconnected pad: blocks everyone
            for L in (0, 1):
                self.mark_shape(L, nid, lambda X, Y, p=p: dist_pad(p, X, Y),
                                (p["x"] - p["w"] / 2, p["y"] - p["h"] / 2, p["x"] + p["w"] / 2, p["y"] + p["h"] / 2),
                                self.clear)
        self.block_static()

    def mark_shape(self, L, nid, dist, bbox, gap):
        for c in self.classes:
            reach = gap + c + MARGIN
            w = self.G.window(bbox[0] - reach, bbox[1] - reach, bbox[2] + reach, bbox[3] + reach)
            if w is None:
                continue
            sl, X, Y = w
            hit = dist(X, Y) < reach
            cov = self.cov[(c, L)][sl]
            other = hit & (cov != 0) & (cov != nid)
            cov[hit & (cov == 0)] = nid
            cov[other] = -1

    def block_static(self):
        """Board edge (rounded rectangle), screw holes and keep-out areas block every net."""
        G, d = self.G, self.d
        b = d["board"]
        X, Y = np.meshgrid(G.x0 + np.arange(G.nx) * G.g, G.y0 + np.arange(G.ny) * G.g)
        cx, cy = (b["x1"] + b["x2"]) / 2, (b["y1"] + b["y2"]) / 2
        hx, hy, r = (b["x2"] - b["x1"]) / 2 - b["r"], (b["y2"] - b["y1"]) / 2 - b["r"], b["r"]
        qx, qy = np.abs(X - cx) - hx, np.abs(Y - cy) - hy
        sdf = np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) + np.minimum(np.maximum(qx, qy), 0) - r
        for c in self.classes:
            edge = sdf > -(d["edge_clearance"] + c + MARGIN)
            holes = np.zeros_like(edge)
            for h in d["holes"]:
                rr = max(h["d"] / 2 + d["hole_clearance"], d["hole_keepout_r"]) + c + MARGIN
                holes |= np.hypot(X - h["x"], Y - h["y"]) < rr
            keep = np.zeros_like(edge)
            for k in d["keepouts"]:
                m = c + MARGIN
                keep |= (X > k["x1"] - m) & (X < k["x2"] + m) & (Y > k["y1"] - m) & (Y < k["y2"] + m)
            for L in (0, 1):
                self.cov[(c, L)][edge | holes | keep] = -1

    def blocked(self, nid, c, L):
        cov = self.cov[(c, L)]
        return ((cov != 0) & (cov != nid)).astype(np.uint8).ravel().tobytes()

    # --- search ---------------------------------------------------------------
    def pad_cells(self, p):
        w = self.G.window(p["x"] - p["w"], p["y"] - p["h"], p["x"] + p["w"], p["y"] + p["h"])
        sl, X, Y = w
        inside = dist_pad(p, X, Y) < -0.12
        js, is_ = np.nonzero(inside)
        return [(int(j + sl[0].start), int(i + sl[1].start)) for j, i in zip(js, is_)]

    def astar(self, nid, hw, sources, targets):
        G = self.G
        nx, ny, N = G.nx, G.ny, G.N
        blk = [self.blocked(nid, hw, 0), self.blocked(nid, hw, 1)]
        vc = self.via_d / 2
        vb = [self.blocked(nid, vc, 0), self.blocked(nid, vc, 1)]
        is_target = bytearray(2 * N)
        tx1 = ty1 = 10 ** 9
        tx2 = ty2 = -1
        for (L, j, i) in targets:
            is_target[L * N + j * nx + i] = 1
            tx1, tx2, ty1, ty2 = min(tx1, i), max(tx2, i), min(ty1, j), max(ty2, j)

        def h(i, j):
            dx = max(tx1 - i, 0, i - tx2)
            dy = max(ty1 - j, 0, j - ty2)
            return (dx + dy) + (SQ2 - 2) * min(dx, dy)

        INF = float("inf")
        gs = {}
        parent = {}
        heap = []
        for (L, j, i) in sources:
            s = L * N + j * nx + i
            gs[s] = 0.0
            parent[s] = -1
            heapq.heappush(heap, (h(i, j), 0.0, s))
        while heap:
            f, g, s = heapq.heappop(heap)
            if g > gs.get(s, INF):
                continue
            if is_target[s]:
                path = []
                while s != -1:
                    path.append(s)
                    s = parent[s]
                return path[::-1]
            L, rem = divmod(s, N)
            j, i = divmod(rem, nx)
            b = blk[L]
            base = L * N
            for di, dj, cost in DIRS:
                ni, nj = i + di, j + dj
                if ni < 0 or nj < 0 or ni >= nx or nj >= ny:
                    continue
                k = nj * nx + ni
                if b[k]:
                    continue
                if di and dj and (b[j * nx + ni] or b[nj * nx + i]):
                    continue   # no corner cutting past an obstacle
                t = base + k
                ng = g + cost
                if ng < gs.get(t, INF):
                    gs[t] = ng
                    parent[t] = s
                    heapq.heappush(heap, (ng + h(ni, nj), ng, t))
            k = j * nx + i
            if not vb[0][k] and not vb[1][k]:
                t = (1 - L) * N + k
                ng = g + VIA_COST
                if ng < gs.get(t, INF):
                    gs[t] = ng
                    parent[t] = s
                    heapq.heappush(heap, (ng + h(i, j), ng, t))
        return None

    # --- nets -------------------------------------------------------------------
    def route_net(self, net):
        G = self.G
        nid = self.net_id[net]
        w = self.width(net)
        hw = w / 2
        terms = list(self.terminals[net])
        # Join terminals nearest-first, starting from the first pad.
        order = [terms.pop(0)]
        while terms:
            best = min(terms, key=lambda t: min(math.hypot(t["x"] - o["x"], t["y"] - o["y"]) for o in order))
            terms.remove(best)
            order.append(best)
        tree = set()
        for (j, i) in self.pad_cells(order[0]):
            tree.add((0, j, i))
            tree.add((1, j, i))
        for t in order[1:]:
            cells = self.pad_cells(t)
            src = [(L, j, i) for (j, i) in cells for L in (0, 1)]
            if any(c in tree for c in src):
                continue
            path = self.astar(nid, hw, src, tree)
            if path is None:
                return False
            self.commit(net, nid, w, path)
            for s in path:
                L, rem = divmod(s, G.N)
                j, i = divmod(rem, G.nx)
                tree.add((L, j, i))
            for c in src:
                tree.add(c)
        return True

    def commit(self, net, nid, w, path):
        G = self.G
        pts = []
        for s in path:
            L, rem = divmod(s, G.N)
            j, i = divmod(rem, G.nx)
            pts.append((L, i, j))
        runs, cur = [], [pts[0]]
        for a, b in zip(pts, pts[1:]):
            if b[0] != a[0]:                       # layer change: a via at this cell
                runs.append(cur)
                x, y = G.xy(a[1], a[2])
                self.add_via(net, nid, x, y)
                cur = [b]
            else:
                cur.append(b)
        runs.append(cur)
        for run in runs:
            if len(run) < 2:
                continue
            L = run[0][0]
            # Merge steps that keep the same direction.
            corners = [run[0]]
            for k in range(1, len(run) - 1):
                d1 = (run[k][1] - run[k - 1][1], run[k][2] - run[k - 1][2])
                d2 = (run[k + 1][1] - run[k][1], run[k + 1][2] - run[k][2])
                if d1 != d2:
                    corners.append(run[k])
            corners.append(run[-1])
            for a, b in zip(corners, corners[1:]):
                x1, y1 = G.xy(a[1], a[2])
                x2, y2 = G.xy(b[1], b[2])
                self.add_track(net, nid, L, w, x1, y1, x2, y2)

    def add_track(self, net, nid, L, w, x1, y1, x2, y2):
        self.tracks.append({"net": net, "layer": LAYERS[L], "w": w,
                            "x1": round(x1, 4), "y1": round(y1, 4), "x2": round(x2, 4), "y2": round(y2, 4)})
        hw = w / 2
        self.mark_shape(L, nid, lambda X, Y: dist_seg(x1, y1, x2, y2, X, Y) - hw,
                        (min(x1, x2) - hw, min(y1, y2) - hw, max(x1, x2) + hw, max(y1, y2) + hw), self.clear)

    def add_via(self, net, nid, x, y, stitch=False):
        self.vias.append({"net": net, "x": round(x, 4), "y": round(y, 4), "stitch": stitch})
        r = self.via_d / 2
        for L in (0, 1):
            self.mark_shape(L, nid, lambda X, Y: np.hypot(X - x, Y - y) - r,
                            (x - r, y - r, x + r, y + r), self.clear)

    def stitch(self, net="GND", step=5.0, room=0.9):
        """GND vias tying the two pours together. Each needs `room` mm of pour around it beyond
        the via itself, and stays clear of every pad (its own net's included) so no drill
        lands in a pad."""
        G, nid, b = self.G, self.net_id[net], self.d["board"]
        vc = self.via_d / 2
        X, Y = np.meshgrid(G.x0 + np.arange(G.nx) * G.g, G.y0 + np.arange(G.ny) * G.g)
        ok = np.ones((G.ny, G.nx), bool)
        for L in (0, 1):
            cov = self.cov[(vc, L)]
            ok &= cov != -1
        near = np.zeros_like(ok)
        for p in self.pads:
            near |= dist_pad(p, X, Y) < vc + self.clear + room
        ok &= ~near
        for t in self.tracks + [dict(v, x1=v["x"], y1=v["y"], x2=v["x"], y2=v["y"], w=self.via_d) for v in self.vias]:
            if t["net"] == net:
                continue
            ok &= dist_seg(t["x1"], t["y1"], t["x2"], t["y2"], X, Y) - t["w"] / 2 >= vc + self.clear + room
        added = 0
        y = b["y1"] + 2.5
        while y < b["y2"] - 2.0:
            x = b["x1"] + 2.5
            while x < b["x2"] - 2.0:
                i, j = int(round((x - G.x0) / G.g)), int(round((y - G.y0) / G.g))
                if 0 <= i < G.nx and 0 <= j < G.ny and ok[j, i]:
                    vx, vy = G.xy(i, j)
                    self.add_via(net, nid, vx, vy, stitch=True)
                    added += 1
                x += step
            y += step
        return added

    def route_all(self, attempts=12):
        def span(n):
            ps = self.terminals[n]
            return max(p["x"] for p in ps) - min(p["x"] for p in ps) + max(p["y"] for p in ps) - min(p["y"] for p in ps)
        # Signals first (short to long), then power, ground last.
        power = ["+5V", "+3V3", "GND"]
        order = sorted((n for n in self.routable if n not in power), key=span) + [n for n in power if n in self.routable]
        for attempt in range(attempts):
            self.reset()
            failed = None
            for net in order:
                if not self.route_net(net):
                    failed = net
                    break
            if failed is None:
                return attempt + 1
            print("attempt %d: %s failed, routing it first" % (attempt + 1, failed), file=sys.stderr)
            order.remove(failed)
            order.insert(0, failed)
        raise SystemExit("routing failed after %d attempts" % attempts)


def prune(routes_path, drc_path):
    """Drop stitching vias that KiCad's DRC found dangling (no pour reached them)."""
    with open(routes_path) as f:
        r = json.load(f)
    with open(drc_path) as f:
        drc = json.load(f)
    bad = set()
    for v in drc["violations"]:
        if v["type"] == "via_dangling":
            for it in v["items"]:
                bad.add((round(it["pos"]["x"], 2), round(it["pos"]["y"], 2)))
    keep = [v for v in r["vias"] if not (v.get("stitch") and (round(v["x"], 2), round(v["y"], 2)) in bad)]
    removed = len(r["vias"]) - len(keep)
    r["vias"] = keep
    with open(routes_path, "w") as f:
        json.dump(r, f, indent=1)
    print("prune: removed %d dangling stitching via(s)" % removed)
    return removed


def main():
    if sys.argv[1] == "prune":
        prune(sys.argv[2], sys.argv[3])
        return
    with open(sys.argv[1]) as f:
        d = json.load(f)
    r = Router(d)
    attempts = r.route_all()
    stitched = r.stitch()
    with open(sys.argv[2], "w") as f:
        json.dump({"tracks": r.tracks, "vias": r.vias}, f, indent=1)
    print("route: %d nets in %d attempt(s), %d segments, %d vias (%d stitching)"
          % (len(r.routable), attempts, len(r.tracks), len(r.vias), stitched))


if __name__ == "__main__":
    main()

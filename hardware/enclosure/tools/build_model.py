"""Build the R4.1 concept scene with Blender 4.3 in background mode.

One scene unit represents one mm. Local X is right, Y goes toward the
rear, and Z points up before the display is tilted. Hardware outlines
illustrate clearances. Use the DXF set for cutting.
"""

import math as m
from pathlib import Path

import bpy as b
from mathutils import Euler, Vector

if not b.app.background:
    raise RuntimeError(
        "Use blender --background --python build_model.py in a fresh process."
    )
b.ops.wm.read_factory_settings(use_empty=True)
root = Path(__file__).resolve().parent.parent
output = root / "out"
output.mkdir(exist_ok=True)

S = b.context.scene
S.unit_settings.system = "NONE"
S.render.engine = "CYCLES"
S.cycles.samples = 12
S.cycles.transmission_bounces = 14
S.cycles.max_bounces = 20
S.cycles.transparent_max_bounces = 20
S.cycles.sample_clamp_indirect = 4
S.cycles.caustics_reflective = False
S.cycles.caustics_refractive = False
S.cycles.use_denoising = False
S.render.resolution_percentage = 100
S.view_settings.view_transform = "AgX"
S.view_settings.look = "AgX - Medium High Contrast"

S.world = b.data.worlds.new("Softbox")
S.world.use_nodes = True
S.world.node_tree.nodes["Background"].inputs[0].default_value = (0.7, 0.76, 0.84, 1)


def mat(name, rgb, rough=0.5, metal=0, t=0, e=0):
    a = b.data.materials.new(name)
    a.use_nodes = True
    n = a.node_tree.nodes["Principled BSDF"].inputs
    n["Base Color"].default_value = (*rgb, 1)
    a.diffuse_color = (*rgb, 1)
    n["Metallic"].default_value = metal
    n["Roughness"].default_value = rough
    n["Transmission Weight"].default_value = t
    if e:
        n["Emission Color"].default_value = (*rgb, 1)
        n["Emission Strength"].default_value = e
    return a


black = mat("Matte cast acrylic", (0.011, 0.013, 0.017), 0.52)
edge = mat("Satin acrylic", (0.008, 0.01, 0.014), 0.28)
clear = mat("Clear PMMA", (0.975, 0.995, 1), 0.047, 0, 1)
nd = clear.node_tree.nodes
lk = clear.node_tree.links
pr = nd["Principled BSDF"]
pr.inputs["IOR"].default_value = 1.49
path = nd.new("ShaderNodeLightPath")
mix = nd.new("ShaderNodeMixShader")
trans = nd.new("ShaderNodeBsdfTransparent")
lk.new(path.outputs["Is Shadow Ray"], mix.inputs[0])
lk.new(pr.outputs[0], mix.inputs[1])
lk.new(trans.outputs[0], mix.inputs[2])
lk.new(mix.outputs[0], nd["Material Output"].inputs[0])
blue = mat("EC11 blue", (0.01, 0.07, 0.19), 0.3)
aqua = mat("SHT3X teal", (0.01, 0.25, 0.38), 0.28)
dark = mat("S3 and KY board", (0.017, 0.019, 0.02), 0.45)

silver = mat("Nickel", (0.51, 0.54, 0.6), 0.25, 0.86)
al = mat("Graphite anodised", (0.085, 0.09, 0.105), 0.32, 0.85)
gold = mat("Brass", (0.61, 0.32, 0.071), 0.29, 0.74)
led = mat("Jade indicator", (0.045, 0.9, 0.64), 0.19, 0, 0, 2.6)
pcb = mat("PCB placeholder", (0.021, 0.069, 0.065), 0.54)
glass = mat("Black perimeter", (0.002, 0.003, 0.005), 0.15)
rubber = mat("Isolation pad", (0.004, 0.004, 0.005), 0.8)
table = mat("Warm studio", (0.36, 0.375, 0.39), 0.76)
white = mat("Ivory", (0.86, 0.8, 0.68))
tilt = -m.radians(12)
R = Euler((tilt, 0, 0)).to_matrix()


def group(name, delta):
    global g
    g = b.data.objects.new(name, None)
    S.collection.objects.link(g)
    g.rotation_euler.x = tilt
    g.empty_display_size = 1
    g.keyframe_insert("location", frame=1)
    g.location = R @ Vector(delta)
    g.keyframe_insert("location", frame=90)
    g.location = (0, 0, 0)


def add(o, name, ma, xyz):
    o.name = name
    o.parent = g
    o.location = xyz
    o.data.materials.append(ma)
    return o


def rr(x, z, w, h, r, N=9):
    r = min(r, w * 0.4999, h * 0.4999)
    return [
        (
            x + i * (w / 2 - r) + r * m.cos((k + j / N) * m.pi / 2),
            z + sign_y * (h / 2 - r) + r * m.sin((k + j / N) * m.pi / 2),
        )
        for k, (i, sign_y) in enumerate([(1, 1), (-1, 1), (-1, -1), (1, -1)])
        for j in range(N + 1)
    ]


def circ(x, z, d, N=48):
    return [
        (x + d / 2 * m.cos(i * 2 * m.pi / N), z + d / 2 * m.sin(i * 2 * m.pi / N))
        for i in range(N)
    ]


def panel(name, ma, y, t, outline, holes=(), be=0.08, side=False):
    c = b.data.curves.new(name, "CURVE")
    c.dimensions = "2D"
    c.fill_mode = "BOTH"
    c.extrude = t / 2 - be
    c.bevel_depth = be
    c.bevel_resolution = 2
    for loop in [outline] + [l[::-1] for l in holes]:
        sp = c.splines.new("POLY")
        sp.points.add(len(loop) - 1)
        for p, (x, z) in zip(sp.points, loop):
            p.co = (x, z, 0, 1)
        sp.use_cyclic_u = True
    o = b.data.objects.new(name, c)
    S.collection.objects.link(o)
    o.rotation_euler = (m.pi / 2, 0, m.pi / 2 if side else 0)
    return add(o, name, ma, (y, 0, 0) if side else (0, y, 0))


def disk(n, ma, x, y, z, d, h, N=48, be=0.07, holes=()):
    return panel(n, ma, y, h, circ(x, z, d, N), holes, be)


def rect(n, ma, x, y, z, w, h, t, r=0.55, be=0.08):
    return panel(n, ma, y, t, rr(x, z, w, h, r), be=be)


posts = [(x, z) for x in [-46, 46] for z in [7, 97]]
mount = [circ(x, z, 3.45) for x, z in posts]
outline = rr(0, 52, 106, 104, 6)
X = 27
L = -15
group("01  Knob and fasteners", (0, -150, 0))
for x, z in posts:
    disk("Button head", silver, x, -1.2, z, 5.65, 1.36, 48, 0.19, [circ(x, z, 2.68, 6)])
    disk("Hex recess", rubber, x, -1.36, z, 2.62, 0.21, 6, 0.02)
    disk("Thread", al, x, 1.8, z, 2.85, 4.7)
disk("Encoder cap", al, X, -12.8, 52, 21, 15.5, 96, 0.36)
for i in range(88):
    a = i * m.pi / 44
    disk(
        "Knurl",
        al,
        X + 10.42 * m.cos(a),
        -12.8,
        52 + 10.42 * m.sin(a),
        0.52,
        14.45,
        8,
        0.065,
    )
disk("Knob face", al, X, -20.59, 52, 20.0, 0.23, 96, 0.09)
disk("Knob center", al, X, -20.74, 52, 19.42, 0.16, 96, 0.04)
group("02  Faceplate", (0, -110, 0))
slots = [rr(X, z, 16, 2, 1) for z in [18, 22, 26, 30]]
panel(
    "Clear window frame",
    clear,
    0.5,
    2,
    outline,
    mount + slots + [rr(L, 52, 51, 70.2, 0.5), circ(X, 52, 7.5)],
    0.04,
)
group("03  Touch display and controls", (0, -47, 0))
lcd_holes = [(L + u, v) for u in [-22, 22] for v in [90.04, 13.96]]
panel(
    "MSP2834 LCD PCB",
    dark,
    5.2,
    1.6,
    rr(L, 50.04, 50, 86, 0.17),
    [circ(x, z, 3.2) for x, z in lcd_holes],
    0,
)
for x, z in lcd_holes:
    disk(
        "Screw head low profile",
        silver,
        x,
        3.58,
        z,
        5.48,
        1.6,
        48,
        0.08,
        [circ(x, z, 2.2, 6)],
    )
    disk("Hex insert", rubber, x, 3.55, z, 2.15, 0.5, 6, 0.03)
    disk(
        "Screen standoff zone",
        gold,
        x,
        11.25,
        z,
        5.4,
        10.5,
        6,
        0.08,
        [circ(x, z, 3.05)],
    )
rect("Panel and adhesives", edge, L, 2.75, 52.04, 50, 69.2, 3.3, 0.2)
rect("FT6336G cover", glass, L, 0.6, 52.04, 50, 69.2, 1, 0.23)
im = b.data.images.load(str(root / "model" / "ui.png"))
im.pack()
im.filepath = "//ui.png"
im.packed_files[0].filepath = im.filepath
ui = mat("Kiki simulator", (0, 0, 0), 0.38)
nt = ui.node_tree
tex = nt.nodes.new("ShaderNodeTexImage")
tex.image = im
tex.interpolation = "Closest"
p = nt.nodes["Principled BSDF"]
nt.links.new(tex.outputs[0], p.inputs["Emission Color"])
p.inputs["Emission Strength"].default_value = 1.36
p.inputs["Specular IOR Level"].default_value = 0.1
b.ops.mesh.primitive_plane_add(size=2)
o = add(b.context.object, "Home screen", ui, (L, 0.084, 54.94))
o.rotation_euler.x = m.pi / 2
o.scale = (21.6, 28.8, 1)
rect("microSD socket space", silver, -33, 7.1, 51.94, 13, 14, 2, 0.45)
rect("Touch flex keep clear", gold, 2, 6.49, 66, 6, 12, 0.9)
rect("P1 occupied", white, 2, 7.09, 73, 8, 3, 2)
rect("P2 occupied", white, -15, 7.09, 86.39, 12, 3, 2)
for i in range(14):
    x = L + (i - 6.5) * 2.54
    rect("Header", edge, x, 7.3, 9.04, 2.45, 2.5, 2.5, 0.15)
    rect("Pin", gold, x, 11.05, 9.04, 0.62, 0.62, 6.66, 0.15)
    disk("Solder", silver, x, 4.08, 9.04, 1.66, 0.63, 16)
    rect("Dupont placeholder", black, x, 15.6, 9.04, 2.46, 2.6, 11, 0.13)
# EC11. PCB edge offsets relative to axis and mounting holes remain illustrative only.
panel(
    "EC11 black 25 x 18",
    dark,
    8.8,
    1.6,
    rr(X + 2, 53.5, 25, 18, 0.3),
    [circ(x, 47, 3.1) for x in [X - 6, X + 10]],
    0.04,
)
for x in [X - 6, X + 10]:
    disk(
        "EC11 pad symbolic",
        silver,
        x,
        7.925,
        47,
        4.4,
        0.12,
        32,
        0.015,
        [circ(x, 47, 3.2)],
    )
for i in range(5):
    z = 52 + (i - 2) * 2.54
    rect("Five-pin header", edge, X + 13, 6.3, z, 2.45, 2.46, 2.5, 0.15)
    rect("EC11 cable socket", black, X + 19.65, 6.3, z, 10.7, 2.48, 2.5, 0.2)
    rect("Contact", silver, X + 12, 6.4, z, 0.83, 0.74, 0.8, 0.1)

# Rotated 90 degrees, row now vertical. Edge offset, hole diameter and standoff depth are illustrative.
panel(
    "KY-016 18x15 pitch 10.25",
    dark,
    12.7,
    1.6,
    rr(X, 82, 18, 15, 0.24),
    [circ(20, z, 2.25) for z in [76.875, 87.125]],
    0,
)
for z in [76.875, 87.125]:
    disk(
        "Adjustable light fixing",
        silver,
        20,
        11.15,
        z,
        3.55,
        1.4,
        32,
        0.09,
        [circ(20, z, 1.7, 6)],
    )
    disk(
        "Light spacer concept", rubber, 20, 15, z, 3.8, 3, 32, 0.04, [circ(20, z, 2.3)]
    )
for i in range(3):
    x, z = [(26, 87.1), (26, 76.9), (31, 82)][i]
    rect("LED resistor pad", silver, x, 11.66, z, 2.85, 1.42, 0.43, 0.12)
    rect("LED resistor", edge, x, 11.25, z, 2.08, 1.36, 0.55, 0.1)
rect("SHT3X-DIS 13 x 13", aqua, X, 6, 24, 13, 13, 1.6, 0.23)
for i in range(4):
    x = X + (i - 1.5) * 2.54
    rect(
        "Sensor header", edge, X + 5.1, 3.8, 24 + (i - 1.5) * 2.54, 2.42, 2.48, 2.6, 0.2
    )
    rect(
        "Sensor exit",
        silver,
        X + 9.36,
        3.8,
        24 + (i - 1.5) * 2.54,
        6.0,
        0.64,
        0.65,
        0.1,
    )
    rect(
        "SHT connector space",
        edge,
        X + 13.3,
        3.8,
        24 + (i - 1.5) * 2.54,
        10.2,
        2.42,
        2.46,
        0.2,
    )
    rect("KY header", edge, 34, 10.42, 82 + (i - 1.5) * 2.54, 2.48, 2.46, 2.75, 0.08)
    rect("KY plug", edge, 40.7, 10.42, 82 + (i - 1.5) * 2.54, 10.85, 2.45, 2.57, 0.14)
for x in (X - 3.9, X + 3.9):
    rect("SMD", silver, x, 4.71, 24.4, 1.6, 2.7, 0.8, 0.15)
    rect("SMD resistor", edge, x, 4.2, 24.4, 1.42, 1.7, 0.45, 0.08)
rect("Encoder body", silver, X, 4.75, 52, 11.8, 12, 6.5, 0.75)
disk("M7x0.75 nominal length 5", silver, X, -1, 52, 7, 5)
disk("Washer", silver, X, -0.75, 52, 11, 0.5, 48, 0.06, [circ(X, 52, 7.24)])
disk("Original nut", silver, X, -2, 52, 10.64, 2, 6, 0.12, [circ(X, 52, 7.14)])
disk("Shaft base", silver, X, -6.5, 52, 6, 6)
panel(
    "D shaft schematic 20 shoulder to end",
    silver,
    -14,
    9,
    [(x, z) for x, z in circ(X, 52, 6, 96) if z <= 53.505],
    [],
    0.04,
)
disk("Lamp envelope", led, X, 7.75, 82, 4.87, 8.25, 48, 0.9)
disk("Light seal", rubber, X, 7.7, 82, 7.4, 8.4, 48, 0.08, [circ(X, 82, 5.2)])
rect("Sensor", al, X, 4.37, 24, 4, 4, 1.5)
group("04  Open carrier and edge baffles", (0, 9, 0))
panel(
    "Module carrier",
    clear,
    18,
    3,
    rr(0, 52, 102, 100, 5),
    mount
    + [circ(x, z, 3.4) for x, z in lcd_holes]
    + [
        rr(-17, 53, 59, 62, 4),
        rr(L, 9.04, 38, 6, 2),
        rr(L, 94.96, 38, 6, 2),
        rr(43.5, 52, 9, 21, 2),
        rr(21, 76.875, 7, 2.4, 1.2),
        rr(21, 87.125, 7, 2.4, 1.2),
        rr(43.5, 82, 9, 15, 2),
        rr(43.5, 24, 9, 15, 2),
    ],
)
for x, z in posts:
    for y, t in [(9, 15), (37, 35)]:
        disk("Hex spacer", gold, x, y, z, 5.86, t, 6, 0.09, [circ(x, z, 2.96)])
rect("Thermal partition", clear, X, 9.5, 36.7, 30, 3, 14)
for z, y, t, w in [(24, 11.65, 9.7, 10.2)]:
    for d in [-1, 1]:
        x = X + d * (w / 2 - 1)
        rect("Insulating seat", rubber, x, y, z, 1.85, 9, t, 0.25)

group("05  Controller space", (0, 94, 0))
g.delta_location = R @ Vector((0, 5, 0))
rect("ESP32-S3 57.15 x 27.94", dark, -23.425, 42.1, 57, 57.15, 27.94, 1.6, 0.28)
rect("Antenna overhang 6.239", edge, 8.2695, 43.5, 57, 6.239, 18, 1.2, 0.3)
rect("Shield envelope", silver, -4.25, 44.55, 57, 18.5, 17, 3)
for z in [51, 63]:
    rect("USB zone", silver, -48, 44.7, z, 9, 8, 3.6, 1)
for z in [44.3, 69.7]:
    for i in range(22):
        rect("Row", edge, -50 + i * 2.54, 40, z, 2.35, 2.4, 2.6, 0.2)
        x = -50 + i * 2.54
        rect("Pin stub", silver, x, 35.2, z, 0.62, 0.62, 7, 0.1)
        if i not in [0, 6, 12, 15, 16, 17, 18, 19, 20, 21]:
            rect("Dupont body indicative", edge, x, 31.6, z, 2.44, 2.44, 14.2, 0.16)
        disk("S3 joint", silver, x, 43.16, z, 1.55, 0.54, 16, 0.06)
for z in [50, 64]:
    rect("Insulating clamp zone", rubber, -39, 47.1, z, 4, 3, 4.7, 0.4)
for i in range(2):
    rect("Key zone", silver, -29 + i * 6, 44.11, 52, 4, 3, 2.4, 0.3)
    disk("Push button", edge, -29 + i * 6, 45.64, 52, 1.95, 0.64)
rect("UART IC", edge, -36, 43.72, 59, 5, 5, 1.6)
rect("Onboard RGB", white, -24, 44.2, 62, 4, 4, 2.6)
rect("Touch conversion space", pcb, -24, 43, 25, 28, 14, 1.6)
for i in range(4):
    rect("Logic", edge, -33 + 6 * i, 41, 25, 3, 4, 2.36)
group("06  Rear", (0, 170, 0))
panel(
    "Clear back",
    clear,
    56,
    3,
    outline,
    mount
    + [rr(x, z, 6, 2.5, 1.25) for x in [-33, -8] for z in [38, 76]]
    + [rr(x, z, 12, 2.45, 1.2) for z in [85, 90, 95] for x in [-36, -18, 0, 18, 36]],
    0.18,
)
for x, z in posts:
    disk("Rear fastener", al, x, 58.3, z, 5.6, 1.56, 48, 0.24)
group("07  Slot feet", (0, 0, -22))
for x in [-32, 32]:

    def bot(y):
        return (-15 - m.sin(tilt) * y) / m.cos(tilt)

    pts = [
        (-19, bot(-19)),
        (80, bot(80)),
        (80, bot(80) + 3),
        (62, 22),
        (58, 22),
        (58, -0.48),
        (-1, -0.48),
        (-1, 5),
        (-4, 5),
        (-19, bot(-19) + 2),
    ]
    panel("Cradle", clear, x, 5, pts, [], 0.27, True)
    rect("Seat cushion", rubber, x, 28.5, -0.22, 4.8, 0.42, 55, 0.16, 0.04)
    for y in [-13, 73]:
        o = rect("Anti-slip", rubber, x, y, bot(y) - 0.67, 4.8, 1.4, 10, 0.48)
        o.rotation_euler.x = m.pi / 2 - tilt
g = None
b.ops.mesh.primitive_plane_add(size=30000, location=(0, 0, -16.4))
floor = b.context.object
floor.data.materials.append(table)


def aim(o, at):
    o.rotation_euler = (Vector(at) - o.location).to_track_quat("-Z", "Y").to_euler()


def area(x, y, z, size, pow, col):
    b.ops.object.light_add(type="AREA", location=(x, y, z))
    o = b.context.object
    o.data.energy = pow
    o.data.shape = "DISK"
    o.data.size = size
    o.data.color = col
    aim(o, (0, 15, 40))


area(-115, -125, 225, 170, 530000, (1, 0.94, 0.85))
area(90, 130, 180, 120, 570000, (0.84, 0.91, 1))
area(155, -80, 55, 90, 140000, (0.85, 0.93, 1))
b.ops.object.camera_add()
cam = b.context.object
S.camera = cam
S.frame_end = 90


def view(ex):
    S.frame_set(90 if ex else 1)
    floor.hide_render = ex
    floor.hide_viewport = ex
    cam.location = (378, -213, 120) if ex else (135, -316, 137)
    aim(cam, (0, 33, 39) if ex else (0, 27, 39))
    cam.data.type = "ORTHO" if ex else "PERSP"
    cam.data.ortho_scale = 454
    cam.data.lens = 61
    S.render.resolution_x, S.render.resolution_y = (1855, 875) if ex else (1408, 1056)
    S.render.filepath = "//render/" + ("Exploded.png" if ex else "Kiki.png")
    S.render.film_transparent = ex


view(False)
for a in b.context.screen.areas if b.context.screen else []:
    if a.type == "VIEW_3D":
        a.spaces.active.region_3d.view_distance = 235
        a.spaces.active.region_3d.view_location = (0, 20, 40)
        a.spaces.active.region_3d.view_rotation = cam.rotation_euler.to_quaternion()
        a.spaces.active.overlay.show_overlays = False
        a.spaces.active.shading.color_type = "MATERIAL"
b.ops.object.select_all(action="DESELECT")
S.timeline_markers.new("Assembly | proportions only", frame=1)
S.timeline_markers.new("Exploded", frame=90)
b.ops.wm.save_as_mainfile(
    filepath=str(output / "Kiki-Concept.blend"), relative_remap=False, compress=True
)

"""Kiki carrier board: the one source of truth for pins, positions and labels.

One universal two-layer board for both ESP32-S3 boards (DevKitC-1 pinout,
YD-ESP32-S3 N16R8). The dev board plugs into two 1x22 female headers; every
peripheral gets a keyed JST-XH socket, and the MAX98357A amp module plugs into
a 1x7 female header. Each board is fitted for its role:

  main: SCREEN, TOUCH, R1/R2, RGB, KNOB, SHT30 (LD2402 optional)
  ext:  AMP, SHT30, LD2402

RGB and AMP share GPIO4/5/6, so a board carries one or the other, never both.
Firmware pins: main/app.h, components/kiki_peripherals/include/kiki_peripherals.h,
ext/main/ext_audio.c. Python 3.9 compatible: KiCad's own interpreter imports it.

Coordinates are millimetres in KiCad's page frame (y grows downwards). The dev
board lies with its antenna to the left and its USB ports to the right; seen
from above, J3 (G, TX, RX, 1, 2, 42 ...) is the upper row and J1 (3V3 ... 5V, G)
the lower row, as on the board's own silkscreen.
"""

PITCH = 2.54
X0, Y0 = 100.0, 100.0   # J3 pin 1 (top-left socket pin)
ROW = 25.4              # YD-ESP32-S3 mechanical drawing; check both boards on the 1:1 print
J1_Y = Y0 + ROW

J1 = ["3V3", "3V3", "RST", "4", "5", "6", "7", "15", "16", "17", "18", "8", "3", "46",
      "9", "10", "11", "12", "13", "14", "5V", "G"]
# The dev board has GND on J3-21/22. Leave both carrier sockets electrically
# isolated so a reversed dev board's 3V3 pins cannot land on carrier GND here.
J3 = ["G", "TX", "RX", "1", "2", "42", "41", "40", "39", "38", "37", "36", "35", "0",
      "45", "48", "47", "21", "20", "19", "NC", "NC"]


def header_net(label):
    """Net for a dev-board header label."""
    special = {"G": "GND", "3V3": "+3V3", "5V": "+5V", "RST": "EN", "TX": "GPIO43", "RX": "GPIO44",
               "NC": None}
    return special.get(label, "GPIO" + label)


def pin_x(k):
    """x of header pin k (1-based) in either row."""
    return X0 + (k - 1) * PITCH


# Dev board outline (the module's PCB, antenna overhang excluded).
# x2 sits 0.3 mm outside the true edge so it clears the sockets' own silkscreen;
# the left end is the board edge itself.
DEV = {"x1": X0 - 1.3, "y1": Y0 - 1.55, "x2": pin_x(22) + 1.6, "y2": J1_Y + 1.55}

# Board outline. The left edge sits at the dev board's antenna end so the antenna
# overhangs free air; the right edge reaches under the USB plugs (they hover ~11 mm up).
BOARD = {"x1": X0 - 1.6, "y1": Y0 - 13.3, "x2": X0 + 63.0, "y2": Y0 + 62.3, "r": 1.5}

TOP_ROW_Y = Y0 - 5.95        # XH pin row above J3, rotation 0: body y-2.35 .. y+3.4
BOTTOM_ROW_Y = J1_Y + 5.95   # XH pin row below J1, rotation 180: body y-3.4 .. y+2.35
AMP_Y = Y0 + 40.5            # 1x7 socket row for the amp module
AMP_X = pin_x(10)            # amp pin 1 (LRC); pins run to the right
AMP_DEPTH = 21.0             # module body reaches this far below the socket row
TOUCH_Y = Y0 + 42.0          # 7-pin loom to the level shifter fitted on the main board
USB_GUARD = {"x": X0 + 59.6, "y": Y0 + 14.2, "length": 35, "width": 5,
             "thickness": 2, "pitch": 30, "drill": 2.2, "height": 20}
USB_GUARD_HOLES = [(USB_GUARD["x"], USB_GUARD["y"] + side * USB_GUARD["pitch"] / 2)
                   for side in (-1, 1)]

XH = "Connector_JST.pretty"
SOCKET = "Connector_PinSocket_2.54mm.pretty"
AXIAL = "R_Axial_DIN0207_L6.3mm_D2.5mm_P7.62mm_Horizontal"


def xh(n):
    return "JST_XH_B%dB-XH-A_1x%02d_P2.50mm_Vertical" % (n, n)


# Each part: ref, library, footprint, position of pad 1, rotation, title, role,
# then one (net, label) per pad. net None = not connected.
PARTS = [
    dict(ref="J3", lib=SOCKET, fp="PinSocket_1x22_P2.54mm_Vertical", x=X0, y=Y0, rot=90,
         title="DEV J3", role="both", pins=[(header_net(p), p) for p in J3]),
    dict(ref="J1", lib=SOCKET, fp="PinSocket_1x22_P2.54mm_Vertical", x=X0, y=J1_Y, rot=90,
         title="DEV J1", role="both", pins=[(header_net(p), p) for p in J1]),
    dict(ref="SCREEN", lib=XH, fp=xh(14), x=X0 + 53.9, y=BOTTOM_ROW_Y, rot=180,
         title="SCREEN 5V", role="main",
         pins=[("+5V", "VCC"), ("GND", "GND"), ("GPIO10", "CS"), ("GPIO8", "RST"),
               ("GPIO9", "RS"), ("GPIO11", "SDI"), ("GPIO12", "SCK"), ("GPIO7", "LED"),
               (None, "SDO"), ("TOUCH_SCL_5V", "TSCL"), ("GPIO18", "TRST"),
               ("TOUCH_SDA_5V", "TSDA"), ("GPIO17", "TINT"), (None, "SDCS")]),
    # Route each touch line through the separate low and high sides of the
    # BSS138 module. The LCD module already pulls its side up to screen VCC.
    dict(ref="TOUCH", lib=XH, fp=xh(7), x=X0 + 1.75, y=TOUCH_Y, rot=0,
         title="TOUCH I2C", role="main",
         pins=[("+3V3", "3V3"), ("GND", "GND"), ("GPIO15", "LSDA"), ("GPIO16", "LSCL"),
               ("TOUCH_SDA_5V", "HSDA"), ("TOUCH_SCL_5V", "HSCL"), ("+5V", "5V")]),
    dict(ref="R1", lib="Resistor_THT.pretty", fp=AXIAL, x=X0 + 7.4, y=Y0 + 54.0, rot=0,
         title="4.7k", role="main", pins=[("+3V3", "3V3"), ("GPIO15", "LSDA")]),
    dict(ref="R2", lib="Resistor_THT.pretty", fp=AXIAL, x=X0 + 7.4, y=Y0 + 58.7, rot=0,
         title="4.7k", role="main", pins=[("+3V3", "3V3"), ("GPIO16", "LSCL")]),
    dict(ref="RGB", lib=XH, fp=xh(4), x=X0 + 15.45, y=BOTTOM_ROW_Y, rot=180,
         title="RGB", role="main",
         pins=[("GPIO4", "R"), ("GPIO5", "G"), ("GPIO6", "B"), ("GND", "GND")]),
    dict(ref="KNOB", lib=XH, fp=xh(5), x=X0 + 8.3, y=TOP_ROW_Y, rot=0,
         title="KNOB", role="main",
         pins=[("GPIO1", "CLK"), ("GPIO2", "DT"), ("GPIO42", "SW"), ("+3V3", "3V3"), ("GND", "GND")]),
    dict(ref="SHT30", lib=XH, fp=xh(4), x=X0 + 24.2, y=TOP_ROW_Y, rot=0,
         title="SHT30", role="both",
         pins=[("+3V3", "3V3"), ("GND", "GND"), ("GPIO14", "SCL"), ("GPIO13", "SDA")]),
    dict(ref="RADAR", lib=XH, fp=xh(3), x=X0 + 37.6, y=TOP_ROW_Y, rot=0,
         title="LD2402", role="ext",
         pins=[("+3V3", "3V3"), ("GND", "GND"), ("GPIO21", "T")]),
    dict(ref="AMP", lib=SOCKET, fp="PinSocket_1x07_P2.54mm_Vertical", x=AMP_X, y=AMP_Y, rot=90,
         title="MAX98357A", role="ext",
         pins=[("GPIO5", "LRC"), ("GPIO4", "BCLK"), ("GPIO6", "DIN"), (None, "GAIN"),
               ("+3V3", "SD"), ("GND", "GND"), ("+5V", "VIN")]),
]

# M3 mounting holes, clear of every connector body.
HOLES = [(X0 + 1.9, Y0 - 7.2), (X0 + 59.5, Y0 - 7.2),
         (X0 + 1.9, BOARD["y2"] - 3.6), (X0 + 59.5, BOARD["y2"] - 3.6)]
HOLE_KEEPOUT_R = 3.1   # no tracks under a screw head or standoff

# No copper next to the antenna end of the dev board.
ANTENNA_KEEPOUT = {"x1": BOARD["x1"], "y1": Y0 + 2.0, "x2": X0 + 2.2, "y2": J1_Y - 2.0}

# Routing rules (all comfortably inside JLCPCB's 2-layer capabilities).
CLEARANCE = 0.2
EDGE_CLEARANCE = 0.5
HOLE_CLEARANCE = 0.3
TRACK = 0.3
POWER_TRACK = {"+5V": 0.5}
VIA_D, VIA_DRILL = 0.6, 0.3
GRID = 0.127   # 2.54 / 20: a track can run exactly midway between two header pins


def track_width(net):
    return POWER_TRACK.get(net, TRACK)


def expected_pads():
    """{(ref, pad number): net or None}, for the read-back check."""
    out = {}
    for part in PARTS:
        for i, (net, _label) in enumerate(part["pins"]):
            out[(part["ref"], str(i + 1))] = net
    return out

"""Make the PCB (vgm-soundcard.kicad_pcb) from the schematic's netlist, with the parts placed.

    "C:/Program Files/KiCad/10.0/bin/python.exe" gen_pcb.py

Run with KiCad's own Python (it has the pcbnew module). The netlist is exported from the
schematic with kicad-cli, so the pads' nets always follow the schematic. The parts go where
PLACE says; the Spectrum edge socket (J1) gets its own straddle-mount footprint: the board lies
flat behind the Spectrum, in line with its PCB, so the B row (Spectrum top side) lands on the top
copper and the A row (underside) on the bottom copper.

The footprints KiCad has no match for (the edge socket, the DAC and SD boards) are drawn here
and written to the project library vgm_soundcard.pretty, which the schematic points at.

Writes the board and a picture of it (vgm-soundcard-top.png, rendered by kicad-cli).
Overwrites the board: once routing starts by hand in KiCad, stop running this.

    "C:/Program Files/KiCad/10.0/bin/python.exe" gen_pcb.py --signature

only (re)places the signature on the back of the existing board (the Submeson Brain logo, copied
from the ZXEightyZON into vgm_soundcard.pretty, and the name, rev and designer under it), leaving
the parts and tracks alone, and renders the back (vgm-soundcard-bottom.png).
"""
import os
import subprocess
import sys
import tempfile

import pcbnew

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from sexp import parse, find, first, unq  # noqa: E402

NAME = "vgm-soundcard"
KICAD_CLI = "C:/Program Files/KiCad/10.0/bin/kicad-cli.exe"
FP_DIR = "C:/Program Files/KiCad/10.0/share/kicad/footprints"
LOCAL_LIB = os.path.join(HERE, "vgm_soundcard.pretty")    # this script's own footprints (J1, J4, J5)

W, H = 100.0, 90.0          # board size, mm; the Spectrum's edge is along the top (y = 0)
EDGE_PIN1_LEFT = False      # seen from behind the Spectrum, position 1 (A14/A15) is on the right
                            # (the user's Issue 3B, 2026-12-20)

# ref -> (x, y, rotation in degrees); x, y in mm from the board's top left corner, of the
# footprint's own origin (pin 1 for DIPs and headers)
# every part except the DAC and SD boards sits on the 0.1" grid of J1's pads (x = 0.47 + n * 2.54)
PLACE = {
    # the edge socket, 12.7 mm left of centre: seen from behind the Spectrum that moves the card
    # away from the 9V socket (only ~10 mm past the slot in the case) towards MIC/EAR (~32 mm)
    "J1": (37.3, 0, 0),
    # row 1, by the edge (position 1 is on the right): U2 under /ROMCS and /WAIT, U1 under
    # A0-A7 and the control lines, U3 under the data bus. Lying across, pin 1 at the bottom left.
    "U2": (5.55, 22.86, 90), "U1": (38.57, 22.86, 90), "U3": (71.59, 22.86, 90),
    "C2": (28.41, 27.94, 0), "C1": (61.43, 27.94, 0), "C3": (76.67, 27.94, 180), "C7": (94.45, 7.62, 0),
    # left, between the rows: ROM switch-off, /WAIT pull-up, BOOT jumper
    "Q1": (8.09, 33.02, 0), "Q2": (20.79, 33.02, 0), "JP1": (20.79, 48.26, 90),
    "R1": (5.55, 38.10, 0), "R2": (18.25, 38.10, 0), "R3": (5.55, 43.18, 0),
    "R4": (18.25, 43.18, 0), "R11": (5.55, 48.26, 0),
    # row 2: U5, U6 (4050s) over the ESP32's D0-D7 and status pins, U4 (595) over SER/RCLK/SRCLK
    "U5": (30.95, 40.64, 90), "U6": (53.81, 40.64, 90), "U4": (76.67, 40.64, 90),
    "C5": (30.95, 45.72, 0), "C6": (53.81, 45.72, 0), "C4": (89.37, 45.72, 0), "D1": (30.95, 63.50, 90),
    # pull resistors for the ESP32's outputs: three above its pins, three under the ESP32 board
    "R6": (66.51, 66.04, 0), "R8": (66.51, 50.80, 0), "R7": (76.67, 50.80, 0),
    "R5": (76.67, 66.04, 0), "R10": (86.83, 66.04, 0), "R9": (86.83, 50.80, 0),
    # ESP32-S3 board: P1 (logic) towards the chips, P2 behind; pin 1 (3V3) on the left, the
    # USB-C sockets at the right edge
    "J2": (41.11, 55.88, 90), "J3": (41.11, 81.28, 90),
    # DAC board at the back left, jack out of the back edge (header on its left, pin 1 at the
    # top); SD board above it, slot out of the left edge (header on its right, pin 1 at the bottom)
    "J4": (1.47, 74.95, 180), "J5": (16.28, 68.17, 90), "C8": (25.87, 68.58, 90),
}

# reference labels moved from where the footprint puts them: offset from the part's origin, mm
REF_AT = {"C3": (-2.5, -2.5)}     # C3 is turned round but labelled above, like C1 and C2

# the signature on the back, as on the ZXEightyZON: logo (10 x 10 mm) with the lines centred under
# it, between the ESP32's header rows (no pads there on either side: x 33.5-64.5, y 58-79.5)
SIGNATURE = ("VGM Sound Card rev 1.0", "Designed by Bambelweeny57", "for Submeson Brain Corporation")
SIGN_AT = (49.0, 64.0)      # the logo's centre; the text starts 1 mm under it
SIGN_TEXT = 1.0             # text height, mm (line 0.15 mm: the board maker's minimum)

# outlines of the boards that plug in (silkscreen): (label, x1, y1, x2, y2)
OUTLINES = [
    # follows J2: the board is 63.5 x 28 mm, its pin 1 5.08 mm in from the end
    # (drawn 0.45 mm larger top and bottom, to clear the headers' own outlines)
    ("ESP32-S3 (USB this end)", PLACE["J2"][0] - 5.08, PLACE["J2"][1] - 1.75,
     PLACE["J2"][0] - 5.08 + 63.5, PLACE["J2"][1] - 1.3 + 28.45),
]


def mm(v):
    return pcbnew.FromMM(v)


def netlist():
    """-> components {ref: (footprint, value, symbol uuid, {field: text})}, nets {name: [(ref, pin)]}"""
    out = os.path.join(tempfile.gettempdir(), NAME + "-pcb.net")
    subprocess.run([KICAD_CLI, "sch", "export", "netlist", "--format", "kicadsexpr", "-o", out,
                    os.path.join(HERE, NAME + ".kicad_sch")], check=True, capture_output=True)
    root = parse(open(out, encoding="utf-8").read())[0]
    comps = {}
    for c in find(first(root, "components"), "comp"):
        ref = unq(first(c, "ref")[1])
        fp = first(c, "footprint")
        fields = {}
        for f in find(first(c, "fields") or [], "field"):
            fields[unq(first(f, "name")[1])] = unq(f[2]) if len(f) > 2 else ""
        comps[ref] = (unq(fp[1]) if fp else "", unq(first(c, "value")[1]),
                      unq(first(c, "tstamps")[1]), fields)
    nets = {}
    for n in find(first(root, "nets"), "net"):
        name = unq(first(n, "name")[1])        # label nets keep the schematic's "/" prefix
        nets[name] = [(unq(first(nd, "ref")[1]), unq(first(nd, "pin")[1])) for nd in find(n, "node")]
    return comps, nets


def edge_footprint(board):
    """2x28 straddle-mount edge socket, 2.54 mm pitch: pads a1-a28 on the bottom, b1-b28 on top."""
    fp = pcbnew.FOOTPRINT(board)
    fp.SetFPID(pcbnew.LIB_ID("vgm_soundcard", "Spectrum_Edge_2x28_Straddle"))
    for row, layer, mask in (("a", pcbnew.B_Cu, pcbnew.B_Mask), ("b", pcbnew.F_Cu, pcbnew.F_Mask)):
        for i in range(1, 29):
            pad = pcbnew.PAD(fp)
            pad.SetNumber(f"{row}{i}")
            pad.SetAttribute(pcbnew.PAD_ATTRIB_SMD)
            pad.SetShape(pcbnew.PAD_SHAPE_RECT)
            pad.SetSize(pcbnew.VECTOR2I(mm(1.7), mm(6.0)))
            ls = pcbnew.LSET()
            ls.AddLayer(layer)
            ls.AddLayer(mask)
            pad.SetLayerSet(ls)
            x = (i - 14.5) * 2.54 * (1 if EDGE_PIN1_LEFT else -1)
            pad.SetPosition(pcbnew.VECTOR2I(mm(x), mm(3.5)))
            fp.Add(pad)
    fp.Reference().SetVisible(False)     # it would sit on the pads at the board edge
    return fp


def rect(fp, layer, x1, y1, x2, y2, w=0.12):
    r = pcbnew.PCB_SHAPE(fp)
    r.SetShape(pcbnew.SHAPE_T_RECT)
    r.SetStart(pcbnew.VECTOR2I(mm(x1), mm(y1)))
    r.SetEnd(pcbnew.VECTOR2I(mm(x2), mm(y2)))
    r.SetLayer(layer)
    r.SetWidth(mm(w))
    fp.Add(r)


def text(fp, s, x, y, size=0.8, layer=pcbnew.F_SilkS, angle=0):
    t = pcbnew.PCB_TEXT(fp)
    t.SetTextAngleDegrees(angle)
    t.SetText(s)
    t.SetLayer(layer)
    t.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
    t.SetTextSize(pcbnew.VECTOR2I(mm(size), mm(size)))
    t.SetTextThickness(mm(size * 0.15))
    t.SetKeepUpright(True)
    fp.Add(t)


def module_footprint(board, name, title, pins, step, board_rect, parts, label_off, title_at, label_angle=0):
    """A plug-in module on a 1x6 0.1" header, drawn as the module itself (origin = pin 1).
    pins: names in pin order; step: (dx, dy) from one pin to the next; board_rect and parts
    (x1, y1, x2, y2) in mm; parts stick out past the board (jack barrel, card slot)."""
    fp = pcbnew.FOOTPRINT(board)
    fp.SetFPID(pcbnew.LIB_ID("vgm_soundcard", name))
    for i, pin in enumerate(pins):
        pad = pcbnew.PAD(fp)
        pad.SetNumber(str(i + 1))
        pad.SetAttribute(pcbnew.PAD_ATTRIB_PTH)
        pad.SetShape(pcbnew.PAD_SHAPE_RECT if i == 0 else pcbnew.PAD_SHAPE_CIRCLE)
        pad.SetSize(pcbnew.VECTOR2I(mm(1.7), mm(1.7)))
        pad.SetDrillSize(pcbnew.VECTOR2I(mm(1.0), mm(1.0)))
        pad.SetLayerSet(pad.PTHMask())
        x, y = i * step[0], i * step[1]
        pad.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
        fp.Add(pad)
        text(fp, pin, x + label_off[0], y + label_off[1], angle=label_angle)
    # silkscreen kept 0.25 mm inside the module, so none of it lands on the board edge when the
    # module sits flush with it; the parts that stick out are drawn in full on F.Fab only
    bx1, by1, bx2, by2 = board_rect[0] + 0.25, board_rect[1] + 0.25, board_rect[2] - 0.25, board_rect[3] - 0.25
    rect(fp, pcbnew.F_SilkS, bx1, by1, bx2, by2, w=0.15)
    rect(fp, pcbnew.F_Fab, *board_rect, w=0.1)
    for part in parts:
        x1, y1, x2, y2 = max(part[0], bx1), max(part[1], by1), min(part[2], bx2), min(part[3], by2)
        if x2 - x1 > 0.5 and y2 - y1 > 0.5:
            rect(fp, pcbnew.F_SilkS, x1, y1, x2, y2)
        rect(fp, pcbnew.F_Fab, *part, w=0.1)
    xs = [board_rect[0], board_rect[2]] + [v for p in parts for v in (p[0], p[2])]
    ys = [board_rect[1], board_rect[3]] + [v for p in parts for v in (p[1], p[3])]
    rect(fp, pcbnew.F_CrtYd, min(xs) - 0.25, min(ys) - 0.25, max(xs) + 0.25, max(ys) + 0.25, w=0.05)
    text(fp, title, *title_at, size=1.2)
    fp.Reference().SetVisible(False)     # the title carries the reference
    return fp


def dac_footprint(board):
    """PCM5102 board, 31.63 x 17.15 mm, header on the right with pin 1 (SCK) at the bottom, jack
    at the left end lying across the board: body (6.15 x 12.11) flush with the top edge, barrel
    (5.02 dia) 2 mm past it. Measured on DAC1.jpg (scaled by its 32 x 17 mm marks): header 1.47 mm
    in from the right edge, SCK 2.1 mm up from the bottom, jack centre 4.75 mm in from the left."""
    left, bottom = 1.47 - 31.63, 2.1
    top = bottom - 17.15
    board_rect = (left, top, 1.47, bottom)
    jx = left + 4.75
    body = (jx - 3.075, top, jx + 3.075, top + 12.11)
    barrel = (jx - 2.51, top - 2.0, jx + 2.51, top)
    return module_footprint(board, "PCM5102_Module", "J4 PCM5102 DAC",
                            ["SCK", "BCK", "DIN", "LCK", "GND", "VIN"], (0, -2.54),
                            board_rect, [body, barrel], (-2.6, 0), (-14.0, -10.0))


def sd_footprint(board):
    """3.3 V microSD board, 17.76 x 17.88 mm, header along the bottom with pin 1 (3V3) on the
    left, card connector centred and 3 mm past the top edge."""
    left, bottom = -2.53, 1.6
    top = bottom - 17.88
    board_rect = (left, top, left + 17.76, bottom)
    cx = left + 17.76 / 2
    slot = (cx - 6.98, top - 3.0, cx + 6.98, top - 3.0 + 11.48)
    return module_footprint(board, "MicroSD_Module_3V3", "J5 microSD",
                            ["3V3", "CS", "MOSI", "CLK", "MISO", "GND"], (2.54, 0),
                            board_rect, [slot], (0, -2.6), (cx, -11.0), label_angle=90)


def write_library():
    """(Re)write vgm_soundcard.pretty with the footprints drawn above."""
    io = pcbnew.PCB_IO_MGR.FindPlugin(pcbnew.PCB_IO_MGR.KICAD_SEXP)
    if not os.path.isdir(LOCAL_LIB):
        os.makedirs(LOCAL_LIB)       # (FootprintLibCreate is broken in the KiCad 10 Python binding)
    scratch = pcbnew.BOARD()
    for fp in (edge_footprint(scratch), dac_footprint(scratch), sd_footprint(scratch)):
        io.FootprintSave(LOCAL_LIB, fp)


def signature(board):
    """Puts the logo and the signature lines on the back, or moves those already there (updated
    in place: removing items makes the KiCad 10 Python binding lose track of types)."""
    x, y = SIGN_AT
    fp = next((f for f in board.GetFootprints() if f.GetFPID().GetLibItemName() == "SBCLogo"), None)
    if fp is None:
        fp = pcbnew.FootprintLoad(LOCAL_LIB, "SBCLogo")
        fp.SetFPID(pcbnew.LIB_ID("vgm_soundcard", "SBCLogo"))
        fp.SetReference("G1")
        board.Add(fp)
        fp.Flip(fp.GetPosition(), pcbnew.FLIP_DIRECTION_LEFT_RIGHT)
    fp.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
    t = next((d for d in board.GetDrawings() if isinstance(d, pcbnew.PCB_TEXT) and "Submeson" in d.GetText()), None)
    if t is None:
        t = pcbnew.PCB_TEXT(board)
        board.Add(t)
    t.SetText("\n".join(SIGNATURE))
    t.SetLayer(pcbnew.B_SilkS)
    t.SetTextSize(pcbnew.VECTOR2I(mm(SIGN_TEXT), mm(SIGN_TEXT)))
    t.SetTextThickness(mm(0.15))
    t.SetMirrored(True)
    t.SetHorizJustify(pcbnew.GR_TEXT_H_ALIGN_CENTER)
    t.SetVertJustify(pcbnew.GR_TEXT_V_ALIGN_TOP)
    t.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y + 6.0)))


def signature_boxes(board, margin=0.6):
    """Where the signature is (logo and text, with a margin), as (x1, y1, x2, y2) in mm: kept
    clear of stitching vias, which would show through the silkscreen as bumps."""
    boxes = []
    items = [fp for fp in board.GetFootprints() if fp.GetFPID().GetLibItemName() == "SBCLogo"]
    items += [d for d in board.GetDrawings() if isinstance(d, pcbnew.PCB_TEXT) and "Submeson" in d.GetText()]
    for it in items:
        bb = it.GetBoundingBox(False) if isinstance(it, pcbnew.FOOTPRINT) else it.GetBoundingBox()
        boxes.append((bb.GetLeft() / 1e6 - margin, bb.GetTop() / 1e6 - margin,
                      bb.GetRight() / 1e6 + margin, bb.GetBottom() / 1e6 + margin))
    return boxes


def in_boxes(boxes, x, y):
    return any(x1 <= x <= x2 and y1 <= y <= y2 for x1, y1, x2, y2 in boxes)


def clear_stitching(board):
    """Removes the GND stitching vias (no track ends on them) under the signature."""
    boxes = signature_boxes(board)
    ends = {(p.x, p.y) for t in board.GetTracks() if t.GetClass() == "PCB_TRACK" for p in (t.GetStart(), t.GetEnd())}
    gone = [v for v in board.GetTracks() if v.GetClass() == "PCB_VIA" and v.GetNetname() == "GND"
            and (v.GetPosition().x, v.GetPosition().y) not in ends
            and in_boxes(boxes, v.GetPosition().x / 1e6, v.GetPosition().y / 1e6)]
    for v in gone:
        board.Remove(v)
    return len(gone)


def signature_only():
    path = os.path.join(HERE, NAME + ".kicad_pcb")
    board = pcbnew.LoadBoard(path)
    signature(board)
    for x1, y1, x2, y2 in signature_boxes(board):
        print(f"signature x {x1:.1f}..{x2:.1f}, y {y1:.1f}..{y2:.1f} (with margin)")
    print("stitching vias removed from under it:", clear_stitching(board))
    board.Save(path)
    # refill the GND pours where the vias were, and check: by kicad-cli (after Remove() the
    # binding crashes on board.Zones())
    drc = os.path.join(HERE, NAME + "-drc.txt")
    subprocess.run([KICAD_CLI, "pcb", "drc", "--refill-zones", "--save-board", "--schematic-parity",
                    "-o", drc, path], check=True, capture_output=True)
    print("DRC:", drc)
    png = os.path.join(HERE, NAME + "-bottom.png")
    subprocess.run([KICAD_CLI, "pcb", "render", "--side", "bottom", "--width", "1600", "--height", "1500",
                    "--quality", "basic", "-o", png, path], check=True, capture_output=True)
    print("signature ->", path, "\npicture:", png)


def main():
    write_library()
    comps, nets = netlist()
    board = pcbnew.BOARD()
    board.SetCopperLayerCount(2)
    netinfo = {}
    for name in sorted(nets):
        ni = pcbnew.NETINFO_ITEM(board, name)
        board.Add(ni)
        netinfo[name] = ni
    pad_net = {(r, p): n for n, nodes in nets.items() for r, p in nodes}

    for ref, (fpname, value, uuid, fields) in sorted(comps.items()):
        lib, name = fpname.split(":")
        path = LOCAL_LIB if lib == "vgm_soundcard" else os.path.join(FP_DIR, lib + ".pretty")
        fp = pcbnew.FootprintLoad(path, name)
        if fp is None:
            raise SystemExit(f"{ref}: footprint {fpname} not found")
        fp.SetFPID(pcbnew.LIB_ID(lib, name))
        fp.SetPath(pcbnew.KIID_PATH("/" + uuid))     # links the part to its schematic symbol
        # the symbol's fields, so KiCad's schematic parity check finds nothing to update
        for fname, ftext in fields.items():
            if fname == "Description":
                fp.SetLibDescription(ftext)
                fp.GetField(pcbnew.FIELD_T_DESCRIPTION).SetText(ftext)
            elif fname == "Datasheet":
                fp.GetField(pcbnew.FIELD_T_DATASHEET).SetText(ftext)
            elif fname not in ("Reference", "Value", "Footprint"):
                fp.SetField(fname, ftext)
                fp.GetField(fname).SetVisible(False)
        x, y, rot = PLACE[ref]
        fp.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
        fp.SetOrientationDegrees(rot)
        fp.SetReference(ref)
        if ref in REF_AT:
            p = fp.GetPosition()
            fp.Reference().SetPosition(pcbnew.VECTOR2I(p.x + mm(REF_AT[ref][0]), p.y + mm(REF_AT[ref][1])))
        fp.SetValue(value)
        board.Add(fp)
        for pad in fp.Pads():
            n = pad_net.get((ref, pad.GetNumber()))
            if n:
                pad.SetNet(netinfo[n])

    # outline
    pts = [(0, 0), (W, 0), (W, H), (0, H)]
    for (x1, y1), (x2, y2) in zip(pts, pts[1:] + pts[:1]):
        seg = pcbnew.PCB_SHAPE(board)
        seg.SetShape(pcbnew.SHAPE_T_SEGMENT)
        seg.SetStart(pcbnew.VECTOR2I(mm(x1), mm(y1)))
        seg.SetEnd(pcbnew.VECTOR2I(mm(x2), mm(y2)))
        seg.SetLayer(pcbnew.Edge_Cuts)
        seg.SetWidth(mm(0.1))
        board.Add(seg)

    for label, x1, y1, x2, y2 in OUTLINES:
        r = pcbnew.PCB_SHAPE(board)
        r.SetShape(pcbnew.SHAPE_T_RECT)
        r.SetStart(pcbnew.VECTOR2I(mm(max(x1, 0.3)), mm(y1)))
        r.SetEnd(pcbnew.VECTOR2I(mm(min(x2, W - 0.3)), mm(min(y2, H - 0.3))))
        r.SetLayer(pcbnew.F_SilkS)
        r.SetWidth(mm(0.15))
        board.Add(r)
        t = pcbnew.PCB_TEXT(board)
        t.SetText(label)
        t.SetLayer(pcbnew.F_SilkS)
        t.SetPosition(pcbnew.VECTOR2I(mm((max(x1, 0) + min(x2, W)) / 2), mm((y1 + min(y2, H)) / 2 + 4)))
        t.SetTextSize(pcbnew.VECTOR2I(mm(1.2), mm(1.2)))
        board.Add(t)

    signature(board)

    # pads on the schematic but not on a footprint, or the other way round
    have = {(fp.GetReference(), p.GetNumber()) for fp in board.GetFootprints() for p in fp.Pads()}
    missing = [rp for rp in pad_net if rp not in have]
    if missing:
        print("pins with no pad:", missing)

    path = os.path.join(HERE, NAME + ".kicad_pcb")
    board.Save(path)
    print(f"{len(comps)} parts, {len(nets)} nets -> {path}")
    png = os.path.join(HERE, NAME + "-top.png")
    subprocess.run([KICAD_CLI, "pcb", "render", "--side", "top", "--width", "1600", "--height", "1500",
                    "--quality", "basic", "-o", png, path], check=True, capture_output=True)
    print("picture:", png)


if __name__ == "__main__":
    signature_only() if "--signature" in sys.argv else main()

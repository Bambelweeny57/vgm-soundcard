"""Route vgm-soundcard.kicad_pcb with Freerouting and pour ground on both sides.

Run straight after gen_pcb.py (it needs an unrouted board), with KiCad's Python:
    "C:/Program Files/KiCad/10.0/bin/python.exe" route_pcb.py [--passes N]

Sets the net classes in the project (signals 0.3 mm, power 0.6 mm, 0.3 mm clearance
(a 0.3 mm track still passes between two 0.1" pins), and keeps vias away from the edge connector),
exports a Specctra DSN, runs Freerouting headless (needs Java 25: FREEROUTING_JAVA), imports the
session, adds GND zones on F.Cu and B.Cu joined by stitching vias, fills them, saves, runs DRC and renders both sides.
"""
import argparse
import json
import os
import subprocess

import pcbnew

HERE = os.path.dirname(os.path.abspath(__file__))
NAME = "vgm-soundcard"
KICAD_CLI = "C:/Program Files/KiCad/10.0/bin/kicad-cli.exe"
JAVA = os.environ.get("FREEROUTING_JAVA", "D:/Github/Tools/jre25/bin/java.exe")
FREEROUTING = os.environ.get("FREEROUTING_JAR", "D:/Github/Tools/freerouting/freerouting-2.6.0.jar")

POWER_NETS = ["+5V", "GND", "+3V3", "/ESP_5V"]     # label nets carry the schematic's "/"
SIGNAL = dict(track_width=0.3, clearance=0.3, via_diameter=0.8, via_drill=0.4)
POWER = dict(track_width=0.6, clearance=0.3, via_diameter=1.0, via_drill=0.5)


def mm(v):
    return pcbnew.FromMM(v)


def set_net_classes():
    path = os.path.join(HERE, NAME + ".kicad_pro")
    pro = json.load(open(path, encoding="utf-8"))
    ns = pro["net_settings"]
    default = next(c for c in ns["classes"] if c["name"] == "Default")
    default.update(SIGNAL)
    power = dict(default, name="Power", priority=0, **POWER)
    ns["classes"] = [default, power]
    ns["netclass_patterns"] = [{"netclass": "Power", "pattern": n} for n in POWER_NETS]
    rules = pro["board"]["design_settings"]["rules"]
    rules["min_track_width"] = 0.25
    json.dump(pro, open(path, "w", encoding="utf-8", newline="\n"), indent=2)


# no vias across the edge connector's pads (J1 at x = 50, pads 1.7 x 6 mm at y 0.5-6.5)
VIA_KEEPOUT = (13.0, 0.0, 87.0, 9.5)


def in_keepout(x, y):
    x1, y1, x2, y2 = VIA_KEEPOUT
    return x1 <= x <= x2 and y1 <= y <= y2


def via_keepout(board):
    z = pcbnew.ZONE(board)
    z.SetIsRuleArea(True)
    z.SetDoNotAllowVias(True)
    z.SetDoNotAllowTracks(False)
    z.SetDoNotAllowZoneFills(False)
    z.SetDoNotAllowPads(False)
    z.SetDoNotAllowFootprints(False)
    ls = pcbnew.LSET()
    ls.AddLayer(pcbnew.F_Cu)
    ls.AddLayer(pcbnew.B_Cu)
    z.SetLayerSet(ls)
    x1, y1, x2, y2 = VIA_KEEPOUT
    o = z.Outline()
    o.NewOutline()
    for x, y in ((x1, y1), (x2, y1), (x2, y2), (x1, y2)):
        o.Append(mm(x), mm(y))
    z.SetZoneName("no vias by the edge connector")
    board.Add(z)


def gnd_zone(board, layer, priority):
    z = pcbnew.ZONE(board)
    z.SetLayer(layer)
    z.SetNet(board.FindNet("GND"))
    z.SetAssignedPriority(priority)
    z.SetLocalClearance(mm(0.3))
    z.SetMinThickness(mm(0.25))
    z.SetPadConnection(pcbnew.ZONE_CONNECTION_THERMAL)
    z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)    # every GND pad has a track too
    z.SetThermalReliefGap(mm(0.4))
    z.SetThermalReliefSpokeWidth(mm(0.5))
    bb = board.GetBoardEdgesBoundingBox()
    o = z.Outline()
    o.NewOutline()
    for x, y in ((bb.GetLeft(), bb.GetTop()), (bb.GetRight(), bb.GetTop()),
                 (bb.GetRight(), bb.GetBottom()), (bb.GetLeft(), bb.GetBottom())):
        o.Append(x, y)
    board.Add(z)
    return z


def fix_spikes(board):
    """Freerouting sometimes runs past a corner and doubles back (an acute bend, a little
    triangle). Move such a corner to the foot of the perpendicular from the far end, which turns
    the spike into a plain square corner inside the old one."""
    pads = [pad for fp in board.GetFootprints() for pad in fp.Pads()]
    fixed = 0
    for _ in range(1000):
        ends = {}
        tracks = [t for t in board.GetTracks() if t.GetClass() == "PCB_TRACK"]
        for t in tracks:
            for which, pt in (("s", t.GetStart()), ("e", t.GetEnd())):
                ends.setdefault((t.GetNetCode(), t.GetLayer(), pt.x, pt.y), []).append((t, which))
        vias = {(v.GetPosition().x, v.GetPosition().y) for v in board.GetTracks() if v.GetClass() == "PCB_VIA"}
        changed = False
        for (net, layer, qx, qy), lst in ends.items():
            if len(lst) != 2 or (qx, qy) in vias:
                continue
            q = pcbnew.VECTOR2I(qx, qy)
            if any(pad.GetNetCode() == net and pad.IsOnLayer(layer) and pad.HitTest(q) for pad in pads):
                continue
            (a, wa), (b, wb) = lst
            p = a.GetEnd() if wa == "s" else a.GetStart()
            r = b.GetEnd() if wb == "s" else b.GetStart()
            ux, uy = p.x - qx, p.y - qy
            vx, vy = r.x - qx, r.y - qy
            la, lb = (ux * ux + uy * uy) ** 0.5, (vx * vx + vy * vy) ** 0.5
            if not la or not lb or ux * vx + uy * vy <= 0:          # 90 degrees or more: fine
                continue
            # slide Q back along the longer leg to the foot of the perpendicular from the other end
            if la >= lb:
                k = (ux * vx + uy * vy) / (la * la)
                nq = pcbnew.VECTOR2I(int(qx + ux * k), int(qy + uy * k))
            else:
                k = (ux * vx + uy * vy) / (lb * lb)
                nq = pcbnew.VECTOR2I(int(qx + vx * k), int(qy + vy * k))
            for t, w in lst:
                (t.SetStart if w == "s" else t.SetEnd)(nq)
            fixed += 1
            changed = True
            break
        if not changed:
            break
    for t in [t for t in board.GetTracks() if t.GetClass() == "PCB_TRACK"]:
        if t.GetStart() == t.GetEnd():
            board.Delete(t)
    return fixed


def stitch(board, zones, pitch=5.0, edge=2.0):
    """GND vias on a grid wherever both fills have room for one: joins the two pours."""
    gnd = board.FindNet("GND")
    bb = board.GetBoardEdgesBoundingBox()
    x0, y0 = pcbnew.ToMM(bb.GetLeft()) + edge, pcbnew.ToMM(bb.GetTop()) + edge
    x1, y1 = pcbnew.ToMM(bb.GetRight()) - edge, pcbnew.ToMM(bb.GetBottom()) - edge
    r = POWER["via_diameter"] / 2 + 0.05
    n = 0
    y = y0
    while y <= y1:
        x = x0
        while x <= x1:
            pts = [(x, y)] + [(x + dx * r, y + dy * r) for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1),
                                                                     (0.7, 0.7), (-0.7, 0.7), (0.7, -0.7), (-0.7, -0.7))]
            if not in_keepout(x, y) and all(z.HitTestFilledArea(z.GetLayer(), pcbnew.VECTOR2I(mm(px), mm(py)))
                   for z in zones for px, py in pts):
                v = pcbnew.PCB_VIA(board)
                v.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
                v.SetWidth(mm(POWER["via_diameter"]))
                v.SetDrill(mm(POWER["via_drill"]))
                v.SetNet(gnd)
                board.Add(v)
                n += 1
            x += pitch
        y += pitch
    return n


def copy_tracks(board, path):
    """Copy every track and via of another board (same parts and pads) onto this one."""
    src = pcbnew.LoadBoard(path)
    n = 0
    for t in src.GetTracks():
        net = board.FindNet(t.GetNetname()) or board.FindNet("/" + t.GetNetname())
        if t.GetClass() == "PCB_VIA":
            v = pcbnew.PCB_VIA(board)
            v.SetPosition(t.GetPosition())
            v.SetWidth(t.GetWidth(pcbnew.F_Cu))       # vias need a layer in KiCad 10
            v.SetDrill(t.GetDrill())
            v.SetNet(net)
            board.Add(v)
        elif t.GetClass() == "PCB_TRACK":
            c = pcbnew.PCB_TRACK(board)
            c.SetStart(t.GetStart())
            c.SetEnd(t.GetEnd())
            c.SetWidth(t.GetWidth())
            c.SetLayer(t.GetLayer())
            c.SetNet(net)
            board.Add(c)
        else:
            continue
        n += 1
    return n


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--passes", type=int, default=100)
    ap.add_argument("--tracks-from", metavar="BOARD",
                    help="copy the tracks and vias of an already routed board instead of running "
                         "Freerouting (after gen_pcb.py changes that move no pads)")
    args = ap.parse_args()

    set_net_classes()
    pcb = os.path.join(HERE, NAME + ".kicad_pcb")
    board = pcbnew.LoadBoard(pcb)
    if len(board.GetTracks()) or len(board.Zones()):
        raise SystemExit("the board is already routed: run gen_pcb.py first")

    via_keepout(board)
    if args.tracks_from:
        print("tracks and vias copied:", copy_tracks(board, args.tracks_from))
    else:
        dsn = os.path.join(HERE, NAME + ".dsn")
        ses = os.path.join(HERE, NAME + ".ses")
        if os.path.exists(ses):
            os.remove(ses)
        if not pcbnew.ExportSpecctraDSN(board, dsn):
            raise SystemExit("DSN export failed")
        r = subprocess.run([JAVA, "-jar", FREEROUTING, "-de", dsn, "-do", ses, "-mp", str(args.passes),
                            "--gui.enabled=false"], capture_output=True, text=True)
        log = (r.stdout + r.stderr).strip().splitlines()
        print("\n".join(log[-8:]))
        if not os.path.exists(ses):
            raise SystemExit("Freerouting wrote no session")
        if not pcbnew.ImportSpecctraSES(board, ses):
            raise SystemExit("SES import failed")

    print("spikes straightened:", fix_spikes(board))
    zones = [gnd_zone(board, pcbnew.F_Cu, 0), gnd_zone(board, pcbnew.B_Cu, 0)]
    pcbnew.ZONE_FILLER(board).Fill(zones)
    if not args.tracks_from:                  # a copied board brings its stitching vias with it
        print("stitching vias:", stitch(board, zones))
        pcbnew.ZONE_FILLER(board).Fill(zones)
    board.Save(pcb)
    tracks = [t for t in board.GetTracks() if t.GetClass() == "PCB_TRACK"]
    vias = [t for t in board.GetTracks() if t.GetClass() == "PCB_VIA"]
    print(f"{len(tracks)} track segments, {len(vias)} vias -> {pcb}")

    drc = os.path.join(HERE, NAME + "-drc.txt")
    subprocess.run([KICAD_CLI, "pcb", "drc", "-o", drc, pcb], capture_output=True)
    counts = {}
    for line in open(drc, encoding="utf-8"):
        if line.startswith("["):
            k = line[1:line.index("]")]
            counts[k] = counts.get(k, 0) + 1
    print("DRC:", counts or "clean")
    for side in ("top", "bottom"):
        png = os.path.join(HERE, f"{NAME}-{side}.png")
        subprocess.run([KICAD_CLI, "pcb", "render", "--side", side, "--width", "1600", "--height", "1500",
                        "--quality", "basic", "-o", png, pcb], check=True, capture_output=True)
        print("picture:", png)


if __name__ == "__main__":
    main()

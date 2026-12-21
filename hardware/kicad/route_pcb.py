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

from gen_pcb import in_boxes, signature_boxes  # noqa: E402  no stitching vias under the signature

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
    rules["min_track_width"] = 0.15     # Freerouting necks a track down (0.18-0.225 mm) between pins now and then
    json.dump(pro, open(path, "w", encoding="utf-8", newline="\n"), indent=2)


# no vias across the edge connector's pads (pads 1.7 x 6 mm at y 0.5-6.5, 28 of them at 2.54 mm):
# J1's x plus or minus this much, from the board edge to y = 9.5 mm (set from the board in main)
VIA_KEEPOUT_HALF = 37.0
VIA_KEEPOUT = None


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


STUB_Y = 9.0


def edge_stubs(board, to_y=STUB_Y):
    """A straight, locked stub from every connected edge-connector pad down to y = `to_y` mm, on
    the pad's own side: the router then starts each track there, so they all leave the
    connector straight and side by side instead of jogging under the pads."""
    power = {n for n in POWER_NETS}
    n = 0
    for pad in board.FindFootprintByReference("J1").Pads():
        net = pad.GetNetname()
        if not net or net.startswith("unconnected"):
            continue
        layer = pcbnew.F_Cu if pad.IsOnLayer(pcbnew.F_Cu) else pcbnew.B_Cu
        p = pad.GetPosition()
        t = pcbnew.PCB_TRACK(board)
        t.SetStart(p)
        t.SetEnd(pcbnew.VECTOR2I(p.x, mm(to_y)))
        t.SetWidth(mm(POWER["track_width"] if net in power else SIGNAL["track_width"]))
        t.SetLayer(layer)
        t.SetNet(pad.GetNet())
        t.SetLocked(True)
        board.Add(t)
        n += 1
    return n


def _on_segment(p, a, b, tol=2000):
    """Is point p on segment a-b (within tol nm)?"""
    dx, dy = b.x - a.x, b.y - a.y
    l2 = dx * dx + dy * dy
    if not l2:
        return abs(p.x - a.x) <= tol and abs(p.y - a.y) <= tol
    cross = (p.x - a.x) * dy - (p.y - a.y) * dx
    if abs(cross) > tol * (l2 ** 0.5):
        return False
    dot = (p.x - a.x) * dx + (p.y - a.y) * dy
    return -tol * (l2 ** 0.5) <= dot <= l2 + tol * (l2 ** 0.5)


def trim_stubs(board):
    """After routing: Freerouting sometimes joins a track partway along an edge stub (a tee)
    and leaves the rest of the stub hanging. Cut every track end that connects to nothing back
    to the last point where something joins it (another track's end, a via, a pad), or remove
    the track if nothing does. Returns the number of tracks trimmed or removed."""
    pads = [pad for fp in board.GetFootprints() for pad in fp.Pads()]
    total = 0
    while True:
        tracks = [t for t in board.GetTracks() if t.GetClass() == "PCB_TRACK"]
        vias = [t for t in board.GetTracks() if t.GetClass() == "PCB_VIA"]
        count = {}
        for t in tracks:
            for p in (t.GetStart(), t.GetEnd()):
                k = (t.GetNetCode(), t.GetLayer(), p.x, p.y)
                count[k] = count.get(k, 0) + 1

        def joins(t, p):
            """Is anything other than t connected at point p of t?"""
            net, layer = t.GetNetCode(), t.GetLayer()
            if count.get((net, layer, p.x, p.y), 0) > 1:
                return True
            if any(v.GetNetCode() == net and v.GetPosition() == p for v in vias):
                return True
            if any(pad.GetNetCode() == net and pad.IsOnLayer(layer) and pad.HitTest(p) for pad in pads):
                return True
            return any(o is not t and o.GetNetCode() == net and o.GetLayer() == layer
                       and _on_segment(p, o.GetStart(), o.GetEnd()) for o in tracks)

        changed = False
        for t in tracks:
            for dangling, other in ((t.GetStart(), t.GetEnd()), (t.GetEnd(), t.GetStart())):
                if joins(t, dangling):
                    continue
                # points along t where something else joins it, nearest the dangling end first
                net, layer = t.GetNetCode(), t.GetLayer()
                pts = [p for o in tracks if o is not t and o.GetNetCode() == net and o.GetLayer() == layer
                       for p in (o.GetStart(), o.GetEnd()) if _on_segment(p, t.GetStart(), t.GetEnd())]
                pts += [v.GetPosition() for v in vias if v.GetNetCode() == net
                        and _on_segment(v.GetPosition(), t.GetStart(), t.GetEnd())]
                pts = [p for p in pts if p != dangling]
                if not pts:
                    board.Delete(t)
                else:
                    far = min(pts, key=lambda p: (p.x - dangling.x) ** 2 + (p.y - dangling.y) ** 2)
                    if far == other:
                        board.Delete(t)
                    elif dangling == t.GetStart():
                        t.SetStart(far)
                    else:
                        t.SetEnd(far)
                total += 1
                changed = True
                break
            if changed:
                break
        if not changed:
            return total


def edge_keepout(board, band=0.5):
    """No tracks or vias within `band` mm of the board edge: Freerouting doesn't know KiCad's
    0.5 mm copper-to-edge rule, so give it four thin rule areas instead."""
    bb = board.GetBoardEdgesBoundingBox()
    x1, y1, x2, y2 = (pcbnew.ToMM(v) for v in (bb.GetLeft(), bb.GetTop(), bb.GetRight(), bb.GetBottom()))
    for r in ((x1, y1, x2, y1 + band), (x1, y2 - band, x2, y2),
              (x1, y1, x1 + band, y2), (x2 - band, y1, x2, y2)):
        z = pcbnew.ZONE(board)
        z.SetIsRuleArea(True)
        z.SetDoNotAllowVias(True)
        z.SetDoNotAllowTracks(True)
        z.SetDoNotAllowZoneFills(False)
        z.SetDoNotAllowPads(False)
        z.SetDoNotAllowFootprints(False)
        ls = pcbnew.LSET()
        ls.AddLayer(pcbnew.F_Cu)
        ls.AddLayer(pcbnew.B_Cu)
        z.SetLayerSet(ls)
        o = z.Outline()
        o.NewOutline()
        for x, y in ((r[0], r[1]), (r[2], r[1]), (r[2], r[3]), (r[0], r[3])):
            o.Append(mm(x), mm(y))
        z.SetZoneName("no tracks by the board edge")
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
            if a.IsLocked() or b.IsLocked():
                continue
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


def _octilinear(a, b, straight_first):
    """Points from a to b in one straight move (0/45/90 degrees) or a straight run plus a 45
    degree run: [a, (corner,) b]."""
    dx, dy = b[0] - a[0], b[1] - a[1]
    if dx == 0 or dy == 0 or abs(dx) == abs(dy):
        return [a, b]
    m = min(abs(dx), abs(dy))
    diag = (m if dx > 0 else -m, m if dy > 0 else -m)
    if straight_first:
        return [a, (b[0] - diag[0], b[1] - diag[1]), b]
    return [a, (a[0] + diag[0], a[1] + diag[1]), b]


def straighten(board, clearance=0.3, edge=0.5):
    """Tidy the router's staircases: follow every track from end to end (ends are pads, vias and
    branch points) and replace each stretch by the simplest path that does the same job, one
    straight run or a straight run plus a 45 degree run, wherever that keeps `clearance` mm
    from other nets' copper and `edge` mm from the board edge. Returns the number of tracks
    rerouted that way."""
    cl = mm(clearance)
    bb = board.GetBoardEdgesBoundingBox()
    pads = [pad for fp in board.GetFootprints() for pad in fp.Pads()]
    changed_total = 0
    for _ in range(5):
        alltracks = [t for t in board.GetTracks() if t.GetClass() == "PCB_TRACK"]
        tracks = [t for t in alltracks if not t.IsLocked()]          # locked: the edge stubs
        vias = [t for t in board.GetTracks() if t.GetClass() == "PCB_VIA"]
        ends = {}
        for t in tracks:
            for pt in (t.GetStart(), t.GetEnd()):
                ends.setdefault((t.GetNetCode(), t.GetLayer(), pt.x, pt.y), []).append(t)
        via_at = {(v.GetNetCode(), v.GetPosition().x, v.GetPosition().y) for v in vias}
        locked_end = {(t.GetNetCode(), t.GetLayer(), pt.x, pt.y)
                      for t in alltracks if t.IsLocked() for pt in (t.GetStart(), t.GetEnd())}

        def anchor(key):
            net, layer, x, y = key
            if len(ends[key]) != 2 or (net, x, y) in via_at or key in locked_end:
                return True
            q = pcbnew.VECTOR2I(x, y)
            return any(pad.GetNetCode() == net and pad.IsOnLayer(layer) and pad.HitTest(q) for pad in pads)

        anchors = {k for k in ends if anchor(k)}
        seen = set()
        chains = []
        for k in anchors:
            net, layer = k[0], k[1]
            for t in ends[k]:
                if id(t) in seen:
                    continue
                pts, segs, cur, tr = [(k[2], k[3])], [], k, t
                while True:
                    seen.add(id(tr))
                    segs.append(tr)
                    s_, e_ = tr.GetStart(), tr.GetEnd()
                    nxt = (e_.x, e_.y) if (s_.x, s_.y) == (cur[2], cur[3]) else (s_.x, s_.y)
                    pts.append(nxt)
                    cur = (net, layer, nxt[0], nxt[1])
                    if cur in anchors:
                        break
                    others = [o for o in ends[cur] if o is not tr]
                    if not others or id(others[0]) in seen:
                        break
                    tr = others[0]
                if len(segs) >= 2 and len({sg.GetWidth() for sg in segs}) == 1:
                    chains.append((net, layer, pts, segs, k))
        changed = 0
        for net, layer, pts, segs, start_key in chains:
            width = segs[0].GetWidth()
            mine = {id(sg) for sg in segs}
            others = [it for it in list(board.GetTracks()) + pads
                      if it.GetNetCode() != net and it.IsOnLayer(layer) and id(it) not in mine]
            from_pad = not any(v[1:] == (pts[0][0], pts[0][1]) for v in via_at) and len(ends[start_key]) == 1

            def ok(path):
                for (x1, y1), (x2, y2) in zip(path, path[1:]):
                    if (x1, y1) == (x2, y2):
                        return False
                    t = pcbnew.PCB_TRACK(board)
                    t.SetStart(pcbnew.VECTOR2I(x1, y1))
                    t.SetEnd(pcbnew.VECTOR2I(x2, y2))
                    t.SetWidth(width)
                    t.SetLayer(layer)
                    box = t.GetBoundingBox()
                    m = mm(edge) + width // 2
                    if (box.GetLeft() < bb.GetLeft() + m - width // 2 or box.GetRight() > bb.GetRight() - m + width // 2
                            or box.GetTop() < bb.GetTop() + m - width // 2 or box.GetBottom() > bb.GetBottom() - m + width // 2):
                        return False
                    shape = t.GetEffectiveShape(layer)
                    box.Inflate(cl + mm(1))
                    for it in others:
                        if box.Intersects(it.GetBoundingBox()) and it.GetEffectiveShape(layer).Collide(shape, cl - 1):
                            return False
                return True

            new = [pts[0]]
            i = 0
            while i < len(pts) - 1:
                best = None
                for j in range(len(pts) - 1, i + 1, -1):           # farthest first
                    for sf in ((True, False) if (i == 0 and from_pad) else (False, True)):
                        path = _octilinear(pts[i], pts[j], sf)
                        if len(path) < (j - i + 1) and ok(path):
                            best = (j, path)
                            break
                    if best:
                        break
                if best:
                    j, path = best
                    new.extend(path[1:])
                    i = j
                else:
                    new.append(pts[i + 1])
                    i += 1
            if len(new) < len(pts):
                for sg in segs:
                    board.Delete(sg)
                for (x1, y1), (x2, y2) in zip(new, new[1:]):
                    t = pcbnew.PCB_TRACK(board)
                    t.SetStart(pcbnew.VECTOR2I(x1, y1))
                    t.SetEnd(pcbnew.VECTOR2I(x2, y2))
                    t.SetWidth(width)
                    t.SetLayer(layer)
                    t.SetNetCode(net)
                    board.Add(t)
                changed += 1
        changed_total += changed
        if not changed:
            break
    return changed_total


def chamfer_corners(board, size=1.0, clearance=0.3):
    """Cut square (90 degree) track corners to 45 degrees: each leg loses up to `size` mm (never
    more than half of it) and a short diagonal joins them. The diagonal moves into the corner,
    so it is checked against all other-net copper first; corners where it would come closer
    than `clearance` stay square. Corners on pads or vias are left alone."""
    cl = mm(clearance)
    pads = [pad for fp in board.GetFootprints() for pad in fp.Pads()]
    done, kept = 0, 0
    skip = set()
    while True:
        tracks = [t for t in board.GetTracks() if t.GetClass() == "PCB_TRACK"]
        vias = [t for t in board.GetTracks() if t.GetClass() == "PCB_VIA"]
        via_at = {(v.GetPosition().x, v.GetPosition().y) for v in vias}
        ends = {}
        for t in tracks:
            for which, pt in (("s", t.GetStart()), ("e", t.GetEnd())):
                ends.setdefault((t.GetNetCode(), t.GetLayer(), pt.x, pt.y), []).append((t, which))
        found = None
        for key, lst in ends.items():
            net, layer, qx, qy = key
            if key in skip or len(lst) != 2 or (qx, qy) in via_at:
                continue
            (a, wa), (b, wb) = lst
            if a.GetWidth() != b.GetWidth() or a.IsLocked() or b.IsLocked():
                continue
            p = a.GetEnd() if wa == "s" else a.GetStart()
            r = b.GetEnd() if wb == "s" else b.GetStart()
            ux, uy = p.x - qx, p.y - qy
            vx, vy = r.x - qx, r.y - qy
            la, lb = (ux * ux + uy * uy) ** 0.5, (vx * vx + vy * vy) ** 0.5
            if not la or not lb or abs(ux * vx + uy * vy) > 0.01 * la * lb:      # not square
                continue
            q = pcbnew.VECTOR2I(qx, qy)
            if any(pad.IsOnLayer(layer) and pad.HitTest(q) for pad in pads):
                continue
            found = (key, a, wa, b, wb, ux / la, uy / la, vx / lb, vy / lb, min(mm(size), la / 2, lb / 2))
            break
        if not found:
            break
        key, a, wa, b, wb, uax, uay, ubx, uby, d = found
        net, layer, qx, qy = key
        pa = pcbnew.VECTOR2I(int(qx + uax * d), int(qy + uay * d))
        pb = pcbnew.VECTOR2I(int(qx + ubx * d), int(qy + uby * d))
        diag = pcbnew.PCB_TRACK(board)
        diag.SetStart(pa)
        diag.SetEnd(pb)
        diag.SetWidth(a.GetWidth())
        diag.SetLayer(layer)
        diag.SetNetCode(net)
        shape = diag.GetEffectiveShape(layer)
        box = diag.GetBoundingBox()
        box.Inflate(cl + mm(2))
        clash = False
        for item in list(board.GetTracks()) + pads:
            if item.GetNetCode() == net or not item.IsOnLayer(layer):
                continue
            if not box.Intersects(item.GetBoundingBox()):
                continue
            if item.GetEffectiveShape(layer).Collide(shape, cl - 1):
                clash = True
                break
        if clash:
            skip.add(key)
            kept += 1
            continue
        (a.SetStart if wa == "s" else a.SetEnd)(pa)
        (b.SetStart if wb == "s" else b.SetEnd)(pb)
        board.Add(diag)
        done += 1
    return done, kept


def stitch(board, zones, pitch=5.0, edge=2.0):
    """GND vias on a grid wherever both fills have room for one: joins the two pours."""
    gnd = board.FindNet("GND")
    bb = board.GetBoardEdgesBoundingBox()
    x0, y0 = pcbnew.ToMM(bb.GetLeft()) + edge, pcbnew.ToMM(bb.GetTop()) + edge
    x1, y1 = pcbnew.ToMM(bb.GetRight()) - edge, pcbnew.ToMM(bb.GetBottom()) - edge
    r = POWER["via_diameter"] / 2 + 0.05
    sig = signature_boxes(board)
    n = 0
    y = y0
    while y <= y1:
        x = x0
        while x <= x1:
            pts = [(x, y)] + [(x + dx * r, y + dy * r) for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1),
                                                                     (0.7, 0.7), (-0.7, 0.7), (0.7, -0.7), (-0.7, -0.7))]
            if not in_keepout(x, y) and not in_boxes(sig, x, y) and all(z.HitTestFilledArea(z.GetLayer(), pcbnew.VECTOR2I(mm(px), mm(py)))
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

    global VIA_KEEPOUT
    j1 = pcbnew.ToMM(board.FindFootprintByReference("J1").GetPosition().x)
    VIA_KEEPOUT = (j1 - VIA_KEEPOUT_HALF, 0.0, j1 + VIA_KEEPOUT_HALF, 9.5)
    via_keepout(board)
    edge_keepout(board)
    if args.tracks_from:
        print("tracks and vias copied:", copy_tracks(board, args.tracks_from))
    else:
        print("edge connector stubs:", edge_stubs(board))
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

    print("edge stubs trimmed:", trim_stubs(board))
    for t in board.GetTracks():               # the stubs have done their job: let the clean-up
        t.SetLocked(False)                    # steps (and KiCad) shape them like any track
    print("spikes straightened:", fix_spikes(board))
    print("tracks straightened:", straighten(board))
    print("square corners cut to 45 degrees: %d (left square for clearance: %d)" % chamfer_corners(board))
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

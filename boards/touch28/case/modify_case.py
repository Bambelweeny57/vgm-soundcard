# Makes the modified case parts from JazzzzX's published STLs (same folder):
#   touch28-case-top.stl  : the shell: USB-C opening 4 mm wider and 2 mm taller, 10 mm deeper,
#                           PWR hole wider with a recess inside for the button's brim
#   touch28-pwr-button.stl: a top-hat button for the PWR switch
#   touch28-case-lid.stl  : the back lid, screw holes moved to the board's mounting holes, wider
# Run with FreeCAD 1.0:
#   "C:/Program Files/FreeCAD 1.0/bin/freecadcmd.exe" modify_case.py
#
# Both STLs share one frame: X across the board, Z along it (USB end at -Z), Y the depth
# (shell: y = 0 at the screen, 20 at the back; lid: a 2.5 mm plate, y = 0 to 2.5).
import os
import FreeCAD as App
import Mesh
import MeshPart
import Part

HERE = os.path.dirname(os.path.abspath(__file__))

# Shell: the USB-C opening in the end wall at -Z (wall z -37.85 to -35.0).
# Published: x -5.25..5.25, y 5.85..10.35 (10.5 x 4.5 mm).
USB_X = (-5.25 - 2.0, 5.25 + 2.0)   # 2 mm more each side -> 14.5 mm
USB_Y = (5.85 - 1.0, 10.35 + 1.0)   # 1 mm more top and bottom -> 6.5 mm
WALL_Z = (-38.5, -34.5)             # through the wall, a little past both faces

# Lid: published holes 2.9 mm at x +-19.4, z +-29.15 (38.8 x 58.3 mm apart). The board's
# mounting holes (Waveshare's 2D drawing, ESP32-S3-Touch-LCD-2.8 2D.pdf) are 2.5 mm at
# 41.0 x 60.0 mm, centred on the glass to within 0.13 mm.
OLD_HOLES = [(sx * 19.4, sz * 29.15) for sx in (-1, 1) for sz in (-1, 1)]
NEW_HOLES = [(sx * 20.5, sz * 30.0) for sx in (-1, 1) for sz in (-1, 1)]
OLD_FILL_R = 2.2   # fills the old hole (r 1.45) and its rim
NEW_R = 1.6        # 3.2 mm: M2.5 clearance with some slack
LID_T = 2.5


def load_solid(name):
    mesh = Mesh.Mesh(os.path.join(HERE, name))
    shape = Part.Shape()
    shape.makeShapeFromMesh(mesh.Topology, 0.05)
    solid = Part.makeSolid(shape).removeSplitter()
    if not solid.isValid():
        solid.fix(0.01, 0.01, 0.01)
    print("%s: volume %.1f mm3, %d faces" % (name, solid.Volume, len(solid.Faces)))
    return solid


def cylinder_y(x, z, r, y0, h):
    return Part.makeCylinder(r, h, App.Vector(x, y0, z), App.Vector(0, 1, 0))


def save(shape, name):
    mesh = MeshPart.meshFromShape(Shape=shape, LinearDeflection=0.01, AngularDeflection=0.1,
                                  Relative=False)
    mesh.write(os.path.join(HERE, name))
    print("%s: volume %.1f mm3, %d facets, solid %s" % (name, shape.Volume, mesh.CountFacets,
                                                         mesh.isSolid()))


top = load_solid("waveshare-case-top.stl")
box = Part.makeBox(USB_X[1] - USB_X[0], USB_Y[1] - USB_Y[0], WALL_Z[1] - WALL_Z[0],
                   App.Vector(USB_X[0], USB_Y[0], WALL_Z[0]))
top = top.cut(box)

# The PWR button: the side wall at +X (x 25.15 inside to 27.95 outside) has three 2.3 mm holes
# for BOOT, RESET and PWR (z 22.3, 14.48, 6.66, y 7.5); PWR is the one next to the TF card slot
# (which ends at z 1.65). The board's tiny switch is about at the wall's inside face, so a printed
# top-hat button goes through the hole from inside, its brim in a recess in the inside face.
PWR_Y, PWR_Z = 7.5, 6.66
WALL_IN, WALL_OUT = 25.15, 27.95
PWR_HOLE_R = 1.8      # 3.6 mm (was 2.3)
RECESS_R = 3.0        # 6 mm, for the brim
RECESS_D = 1.0        # deep, from the inside face
top = top.cut(Part.makeCylinder(PWR_HOLE_R, 6, App.Vector(WALL_IN - 1, PWR_Y, PWR_Z), App.Vector(1, 0, 0)))
top = top.cut(Part.makeCylinder(RECESS_R, RECESS_D + 1, App.Vector(WALL_IN - 1, PWR_Y, PWR_Z),
                                App.Vector(1, 0, 0)))

# Deeper, for the LiPo and the speakers: cut at SPLIT_Y (past the button and USB openings,
# before the lid's recess at 17.2; from 11.5 to 17 the wall is a plain ring), move the back
# part out by EXTRA and fill the gap with the wall's own cross-section.
SPLIT_Y = 14.0
EXTRA = 10.0
big = 200.0
front = top.common(Part.makeBox(big, SPLIT_Y + 1, big, App.Vector(-big / 2, -1, -big / 2)))
back = top.common(Part.makeBox(big, 30, big, App.Vector(-big / 2, SPLIT_Y, -big / 2)))
back.translate(App.Vector(0, EXTRA, 0))
wires = top.slice(App.Vector(0, 1, 0), SPLIT_Y)
wires.sort(key=lambda w: -w.BoundBox.DiagonalLength)
ring = Part.Face(wires[0]).cut(Part.Face(wires[1])) if len(wires) == 2 else None
assert ring is not None, "expected 2 wires at the split, got %d" % len(wires)
ring = ring.Faces[0]
band = ring.extrude(App.Vector(0, EXTRA, 0))
top = front.fuse([band, back]).removeSplitter()
save(top, "touch28-case-top.stl")

# The PWR button, standing on its brim for printing. Brim 0.2 mm thinner than the recess, so it
# doesn't hold the switch down; the stem fills the wall left after the recess and stands 1 mm out.
BRIM_R = RECESS_R - 0.3          # 5.4 mm in the 6 mm recess
BRIM_T = RECESS_D - 0.2          # 0.8 mm
STEM_R = PWR_HOLE_R - 0.2        # 3.2 mm in the 3.6 mm hole
STEM_L = (WALL_OUT - WALL_IN - RECESS_D) + 1.0
button = Part.makeCylinder(BRIM_R, BRIM_T).fuse(
    Part.makeCylinder(STEM_R, STEM_L, App.Vector(0, 0, BRIM_T))).removeSplitter()
save(button, "touch28-pwr-button.stl")

lid = load_solid("waveshare-case-bottom.stl")
for x, z in OLD_HOLES:
    lid = lid.fuse(cylinder_y(x, z, OLD_FILL_R, 0, LID_T))
for x, z in NEW_HOLES:
    lid = lid.cut(cylinder_y(x, z, NEW_R, -1, LID_T + 2))
save(lid.removeSplitter(), "touch28-case-lid.stl")

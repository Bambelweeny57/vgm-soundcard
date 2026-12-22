"""Gerber and drill files for the board maker, zipped: boards/spectrum/kicad/fab/vgm-soundcard-gerbers.zip

    "C:/Program Files/KiCad/10.0/bin/python.exe" export_fab.py

Run after route_pcb.py. Two layers, through-hole only, so no paste layers. The zones are
checked and refilled first.
"""
import glob
import os
import subprocess
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
NAME = "vgm-soundcard"
KICAD_CLI = "C:/Program Files/KiCad/10.0/bin/kicad-cli.exe"
LAYERS = "F.Cu,B.Cu,F.Mask,B.Mask,F.Silkscreen,B.Silkscreen,Edge.Cuts"


def main():
    pcb = os.path.join(HERE, NAME + ".kicad_pcb")
    out = os.path.join(HERE, "fab")
    os.makedirs(out, exist_ok=True)
    for f in glob.glob(os.path.join(out, "*")):
        os.remove(f)
    subprocess.run([KICAD_CLI, "pcb", "export", "gerbers", "--layers", LAYERS, "--check-zones",
                    "--subtract-soldermask", "-o", out + "/", pcb], check=True, capture_output=True)
    subprocess.run([KICAD_CLI, "pcb", "export", "drill", "--format", "excellon", "--excellon-separate-th",
                    "--generate-map", "--map-format", "gerberx2", "-o", out + "/", pcb],
                   check=True, capture_output=True)
    files = sorted(f for f in glob.glob(os.path.join(out, "*")) if not f.endswith(".zip"))
    zpath = os.path.join(out, NAME + "-gerbers.zip")
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
        for f in files:
            z.write(f, os.path.basename(f))
    for f in files:
        print("  ", os.path.basename(f))
    print("->", zpath)


if __name__ == "__main__":
    main()

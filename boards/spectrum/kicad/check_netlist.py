"""Check the schematic's netlist (exported by kicad-cli) against the design's connection table.

    python check_netlist.py

Exports the netlist with kicad-cli, then checks every pin of every part: the net it is on, and
that the pins meant to be unconnected are. The table is CONNECTIONS in gen_schematic.py, which
follows boards/spectrum/README.md.
"""
import os
import subprocess
import sys
import tempfile

from sexp import parse, find, first, unq
from gen_schematic import CONNECTIONS, NC, NAME, HERE

KICAD_CLI = "C:/Program Files/KiCad/10.0/bin/kicad-cli.exe"


def main():
    out = os.path.join(tempfile.gettempdir(), NAME + ".net")
    subprocess.run([KICAD_CLI, "sch", "export", "netlist", "--format", "kicadsexpr", "-o", out,
                    os.path.join(HERE, NAME + ".kicad_sch")], check=True, capture_output=True)
    net = parse(open(out, encoding="utf-8").read())[0]
    pin_net = {}
    for n in find(first(net, "nets"), "net"):
        name = unq(first(n, "name")[1]).lstrip("/")
        for node in find(n, "node"):
            ref = unq(first(node, "ref")[1])
            num = unq(first(node, "pin")[1])
            fn = first(node, "pinfunction")
            pin_net[(ref, num)] = name
            if fn:
                pin_net.setdefault((ref, unq(fn[1]).rsplit("_", 1)[0]), name)
    errors = 0
    checked = 0
    for ref, pins in CONNECTIONS.items():
        for pin, want in pins.items():
            got = pin_net.get((ref, pin))
            checked += 1
            if want == NC:
                ok = got is None or got.startswith("unconnected-")
            else:
                ok = got == want
            if not ok:
                errors += 1
                print(f"{ref} pin {pin}: on {got}, should be {want}")
    # and nothing on the board that the table doesn't know about
    refs = {r for r, _ in pin_net}
    for r in sorted(refs - set(CONNECTIONS)):
        if not r.startswith("#"):
            errors += 1
            print(f"{r} is not in the table")
    print(f"{checked} pins checked, {errors} wrong")
    return errors


if __name__ == "__main__":
    sys.exit(1 if main() else 0)

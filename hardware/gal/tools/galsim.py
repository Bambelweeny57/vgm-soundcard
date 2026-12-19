"""Simulate a GAL22V10 from its JEDEC fuse map, against CUPL-style .si test vectors.

    python galsim.py design        (reads design.jed and design.si)

WinCUPL's csim stops with "could not open: &.abs" on this PC, so this does the same job, and
checks the fuse map itself rather than the equations.

The .si file is the usual CSIM one: ORDER: names (and %n spacers), then VECTORS: lines of
0/1 (inputs) and L/H/Z (expected outputs), or X / * (don't care). $msg "text"; lines are
printed. Every level is the pin's physical level. Only combinational outputs are handled
(all the designs here are clockless); feedback is taken from the pins, as in the 22V10, and
each vector is evaluated until nothing changes, so latches made from feedback terms work.
"""
import re
import sys

# 22V10 fuse map: row 0 is the asynchronous reset, then per output (pin 23 down to 14) an
# output enable row and its product terms, then the synchronous preset, then S0/S1 per output.
OLMC_PINS = [23, 22, 21, 20, 19, 18, 17, 16, 15, 14]
OLMC_TERMS = [8, 10, 12, 14, 16, 16, 14, 12, 10, 8]
ROW = 44
# Columns: pairs (true, complement) for these pins in this order.
COLUMN_PINS = [1, 23, 2, 22, 3, 21, 4, 20, 5, 19, 6, 18, 7, 17, 8, 16, 9, 15, 10, 14, 11, 13]
S_BITS = 5808


def read_jed(path):
    text = open(path, encoding="latin-1").read()
    total = int(re.search(r"\*QF(\d+)", text).group(1))
    default = re.search(r"\*F([01])", text)
    fuses = [int(default.group(1)) if default else 0] * total
    for addr, bits in re.findall(r"\*L(\d+)\s+([01\s]+)", text):
        for i, b in enumerate(bits.split()[0] if False else "".join(bits.split())):
            fuses[int(addr) + i] = int(b)
    return fuses


def build(fuses):
    """For each output pin: (active_high, combinational, oe_term, [terms]); a term is a list
    of (pin, wanted level), or None if it can never be true."""
    def term(start):
        row = fuses[start:start + ROW]
        lits = []
        for col, f in enumerate(row):
            if f == 0:  # fuse intact: connected
                lits.append((COLUMN_PINS[col // 2], 1 - (col & 1)))
        pins = {}
        for p, lvl in lits:
            if pins.get(p, lvl) != lvl:
                return None  # a signal and its complement: always false
            pins[p] = lvl
        return lits

    outs = {}
    addr = ROW
    for i, (pin, n) in enumerate(zip(OLMC_PINS, OLMC_TERMS)):
        oe = term(addr)
        terms = [term(addr + ROW * (k + 1)) for k in range(n)]
        s0, s1 = fuses[S_BITS + 2 * i], fuses[S_BITS + 2 * i + 1]
        outs[pin] = (s0 == 1, s1 == 1, oe, terms)
        addr += ROW * (n + 1)
    return outs


def true(t, lv):
    return t is not None and all(lv[p] == want for p, want in t)


def settle(outs, lv):
    """Evaluate until stable; lv holds pin levels (1/0), outputs updated in place."""
    oe = {}
    for _ in range(100):
        changed = False
        for pin, (high, comb, oet, terms) in outs.items():
            if not comb or oet is None:
                continue  # registered, or never enabled: the pin is an input
            on = true(oet, lv)
            val = any(true(t, lv) for t in terms)
            if not high:
                val = not val
            new = int(val) if on else 1  # a released pin floats high (pull-ups)
            if lv[pin] != new or oe.get(pin) != on:
                changed = True
            lv[pin], oe[pin] = new, on
        if not changed:
            return oe
    raise RuntimeError("outputs do not settle (oscillation)")


def pin_names(pld):
    names = {}
    for num, name in re.findall(r"PIN\s+(\d+)\s*=\s*!?\s*(\w+)\s*;", open(pld).read(), re.I):
        names[name.upper()] = int(num)
    return names


def main(design):
    outs = build(read_jed(design + ".jed"))
    names = pin_names(design + ".pld")
    si = open(design + ".si").read()
    order = re.search(r"ORDER:(.*?);", si, re.S).group(1)
    order = [n.strip().upper() for n in order.split(",") if n.strip() and not n.strip().startswith("%")]
    body = si.split("VECTORS:", 1)[1]
    lv = {p: 1 for p in range(1, 25)}
    errors = 0
    vec = 0
    for line in body.splitlines():
        line = line.strip()
        if not line:
            continue
        m = re.match(r'\$msg\s+"(.*)"', line, re.I)
        if m:
            print("  --", m.group(1))
            continue
        chars = re.sub(r"\s", "", line)
        if len(chars) != len(order):
            sys.exit(f"vector {vec + 1}: {len(chars)} values for {len(order)} pins: {line}")
        vec += 1
        for name, c in zip(order, chars):
            if c in "01":
                lv[names[name]] = int(c)
        oe = settle(outs, lv)
        got = []
        bad = []
        for name, c in zip(order, chars):
            p = names[name]
            if p in oe:
                v = "HL"[1 - lv[p]] if oe[p] else "Z"
                got.append(v)
                if c in "LHZ" and c != v:
                    bad.append(f"{name} {v} (expected {c})")
            else:
                got.append(c)
        status = "ok" if not bad else "FAIL: " + ", ".join(bad)
        errors += bool(bad)
        print(f"{vec:4d} {''.join(got)}  {status}")
    print(f"{design}: {vec} vectors, {errors} failing")
    return errors


if __name__ == "__main__":
    sys.exit(1 if main(sys.argv[1]) else 0)

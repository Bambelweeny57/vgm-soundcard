"""Generate the first version of the Spectrum interface schematic (KiCad 10).

    python gen_schematic.py        (writes vgm-soundcard.kicad_sch, .kicad_pro, the project
                                    symbol library and sym-lib-table next to this script)

Every pin gets a short wire with a net label, a power symbol or a no-connect flag, so the
connections are all in the tables below (CONNECTIONS) and can be checked against KiCad's own
netlist (check_netlist.py). Once the schematic is being edited in KiCad, don't run this again:
it would overwrite the edits.
"""
import copy
import json
import os
import uuid

from sexp import parse, dump, find, first, q, unq

HERE = os.path.dirname(os.path.abspath(__file__))
NAME = "vgm-soundcard"
KICAD_SYMBOLS = "C:/Program Files/KiCad/10.0/share/kicad/symbols/"
PROJECT_LIB = "vgm_soundcard"
U = 2.54  # grid
NS = uuid.UUID("6b1f0c39-3f0e-4d55-9b44-0f9f3a3c2a10")
ROOT = str(uuid.uuid5(NS, "root"))


def uid(*key):
    return str(uuid.uuid5(NS, "/".join(map(str, key))))


def fmt(v):
    v = round(v, 4)
    return str(int(v)) if v == int(v) else repr(v)


# ---------------------------------------------------------------------------------------------
# Parts: ref -> (lib_id, value, footprint, (x, y) in grid units[, unit])
# Multi-unit parts are listed once per unit as "U5.1" etc.

FP_R = "Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P7.62mm_Horizontal"
FP_C = "Capacitor_THT:C_Disc_D5.0mm_W2.5mm_P5.00mm"
FP_CP = "Capacitor_THT:CP_Radial_D5.0mm_P2.00mm"
FP_TO92 = "Package_TO_SOT_THT:TO-92_Inline_Wide"   # 2.54 mm pin spacing, room for 0.3 mm clearance
FP_HDR6 = "Connector_PinHeader_2.54mm:PinHeader_1x06_P2.54mm_Vertical"
FP_SOCK22 = "Connector_PinSocket_2.54mm:PinSocket_1x22_P2.54mm_Vertical"
# drawn by gen_pcb.py, in the project library vgm_soundcard.pretty
FP_EDGE = "vgm_soundcard:Spectrum_Edge_2x28_Straddle"
FP_DAC = "vgm_soundcard:PCM5102_Module"
FP_SD = "vgm_soundcard:MicroSD_Module_3V3"

PARTS = {
    "J1": ("Connector_Generic:Conn_02x28_Row_Letter_First", "Spectrum edge", FP_EDGE, (18, 42)),
    "U1": (PROJECT_LIB + ":GAL22V10", "GAL22V10 mailbox", "Package_DIP:DIP-24_W7.62mm_Socket_LongPads", (52, 30)),
    "U2": (PROJECT_LIB + ":GAL22V10", "GAL22V10 loader", "Package_DIP:DIP-24_W7.62mm_Socket_LongPads", (52, 66)),
    "U3": ("74xx:74LS573", "74HCT573", "Package_DIP:DIP-20_W7.62mm_Socket_LongPads", (86, 30)),
    "U4": ("74xx:74HC595", "74HCT595", "Package_DIP:DIP-16_W7.62mm_Socket_LongPads", (86, 66)),
    "J2": ("Connector_Generic:Conn_01x22", "ESP32 P1", FP_SOCK22, (158, 30)),
    "J3": ("Connector_Generic:Conn_01x22", "ESP32 P2", FP_SOCK22, (158, 66)),
    "J4": ("Connector_Generic:Conn_01x06", "PCM5102 DAC", FP_DAC, (130, 92)),
    "J5": ("Connector_Generic:Conn_01x06", "microSD 3.3V", FP_SD, (158, 92)),
    "Q1": ("Transistor_BJT:BC327", "BC327", FP_TO92, (22, 92)),
    "Q2": ("Transistor_BJT:BC547", "BC547", FP_TO92, (22, 104)),
    "R1": ("Device:R", "2.2k", FP_R, (12, 100)),
    "R2": ("Device:R", "10k", FP_R, (30, 86)),
    "R3": ("Device:R", "10k", FP_R, (10, 108)),
    "D1": ("Diode:1N5817", "1N5817", "Diode_THT:D_DO-41_SOD81_P10.16mm_Horizontal", (44, 92)),
    "R4": ("Device:R", "10k", FP_R, (56, 92)),
    "R5": ("Device:R", "10k", FP_R, (62, 92)),
    "R6": ("Device:R", "10k", FP_R, (68, 92)),
    "R7": ("Device:R", "10k", FP_R, (74, 92)),
    "R8": ("Device:R", "10k", FP_R, (80, 92)),
    "R9": ("Device:R", "10k", FP_R, (86, 92)),
    "R10": ("Device:R", "10k", FP_R, (92, 92)),
    "R11": ("Device:R", "10k", FP_R, (98, 92)),
    "JP1": ("Jumper:Jumper_2_Open", "BOOT", "Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical", (106, 92)),
    "C1": ("Device:C", "100n", FP_C, (56, 106)),
    "C2": ("Device:C", "100n", FP_C, (62, 106)),
    "C3": ("Device:C", "100n", FP_C, (68, 106)),
    "C4": ("Device:C", "100n", FP_C, (74, 106)),
    "C5": ("Device:C", "100n", FP_C, (80, 106)),
    "C6": ("Device:C", "100n", FP_C, (86, 106)),
    "C7": ("Device:C_Polarized", "10u", FP_CP, (92, 106)),
    "C8": ("Device:C_Polarized", "10u", FP_CP, (98, 106)),
}
for chip, x in (("U5", 116), ("U6", 136)):
    for unit in range(1, 7):
        PARTS[f"{chip}.{unit}"] = ("4xxx:4050", "74HC4050", "Package_DIP:DIP-16_W7.62mm_Socket_LongPads",
                                   (x, 12 + 7 * unit), unit)
    PARTS[f"{chip}.7"] = ("4xxx:4050", "74HC4050", "Package_DIP:DIP-16_W7.62mm_Socket_LongPads", (x + 6, 66), 7)

# ---------------------------------------------------------------------------------------------
# Connections: ref -> {pin: net}. "NC" = no-connect flag. +5V, +3V3, GND are power symbols.

NC = "NC"
J1 = {f"a{n}": NC for n in range(1, 29)} | {f"b{n}": NC for n in range(1, 29)}
J1.update({
    "a1": "A14", "a3": "+5V", "a6": "GND", "a7": "GND", "a9": "A0", "a10": "A1", "a11": "A2",
    "a12": "A3", "a14": "GND", "a20": "~{RESET}", "a21": "A7", "a22": "A6", "a23": "A5", "a24": "A4",
    "a25": "~{ROMCS}",
    "b1": "A15", "b3": "D7", "b6": "D0", "b7": "D1", "b8": "D2", "b9": "D6", "b10": "D5", "b11": "D3",
    "b12": "D4", "b16": "~{MREQ}", "b17": "~{IORQ}", "b18": "~{RD}", "b19": "~{WR}", "b21": "~{WAIT}",
})

CONNECTIONS = {
    "J1": J1,
    "U1": {"1": "A0", "2": "A1", "3": "A2", "4": "A3", "5": "A4", "6": "A5", "7": "A6", "8": "A7",
           "9": "~{IORQ}", "10": "~{RD}", "11": "~{WR}", "12": "GND", "13": "~{RESET}",
           "14": "ACK", "15": "TXF", "16": "LE", "17": "RXF", "18": "D0", "19": "D1", "20": "DATARD",
           "21": NC, "22": NC, "23": NC, "24": "+5V"},
    "U2": {"1": "A14", "2": "A15", "3": "~{MREQ}", "4": "~{RD}", "5": "LOAD", "6": "TXSET",
           "7": "DATARD", "8": "~{RESET}", "9": "BOOTEN", "10": "GND", "11": "GND", "12": "GND",
           "13": "GND", "14": "ROMOFF", "15": "~{WAIT}", "16": "~{OE595}", "17": "TXF", "18": NC,
           "19": "FULL", "20": NC, "21": NC, "22": NC, "23": NC, "24": "+5V"},
    "U3": {"1": "GND", "2": "D0", "3": "D1", "4": "D2", "5": "D3", "6": "D4", "7": "D5", "8": "D6",
           "9": "D7", "10": "GND", "11": "LE", "19": "Q0", "18": "Q1", "17": "Q2", "16": "Q3",
           "15": "Q4", "14": "Q5", "13": "Q6", "12": "Q7", "20": "+5V"},
    "U4": {"15": "D0", "1": "D1", "2": "D2", "3": "D3", "4": "D4", "5": "D5", "6": "D6", "7": "D7",
           "8": "GND", "9": NC, "10": "+5V", "11": "SRCLK", "12": "RCLK", "13": "~{OE595}",
           "14": "SER", "16": "+5V"},
    # 4050 gates in order: U5 carries D0-D5, U6 D6, D7, RXF, FULL and /RESET
    "U5": {"3": "Q0", "2": "ESP_D0", "5": "Q1", "4": "ESP_D1", "7": "Q2", "6": "ESP_D2",
           "9": "Q3", "10": "ESP_D3", "11": "Q4", "12": "ESP_D4", "14": "Q5", "15": "ESP_D5",
           "1": "+3V3", "8": "GND"},
    "U6": {"3": "Q6", "2": "ESP_D6", "5": "Q7", "4": "ESP_D7", "7": "RXF", "6": "ESP_RXF",
           "9": "FULL", "10": "ESP_FULL", "11": "~{RESET}", "12": "ESP_~{RESET}", "14": "GND", "15": NC,
           "1": "+3V3", "8": "GND"},
    # ESP32-S3 board, header P1 (3V3 end first) and P2 (GND end first), pins as on its silkscreen.
    # P1 carries all the logic, D0-D7 in order on pins 4-11 (GPIO 3 and 46 are strapping pins:
    # outputs with pull-downs only), P2 the DAC and the SD card.
    "J2": {"1": "+3V3", "2": "+3V3", "3": NC, "4": "ESP_D0", "5": "ESP_D1", "6": "ESP_D2",
           "7": "ESP_D3", "8": "ESP_D4", "9": "ESP_D5", "10": "ESP_D6", "11": "ESP_D7",
           "12": "ESP_RXF", "13": "SER", "14": "ACK", "15": "ESP_FULL", "16": "ESP_~{RESET}",
           "17": "TXSET", "18": "LOAD", "19": "RCLK", "20": "SRCLK", "21": "ESP_5V", "22": "GND"},
    "J3": {"1": "GND", "2": NC, "3": NC, "4": "I2S_BCK", "5": "I2S_DIN", "6": "I2S_LCK",
           "7": "SD_CLK", "8": "SD_MISO", "9": "SD_CS", "10": "SD_MOSI", "11": NC, "12": NC,
           "13": NC, "14": NC, "15": NC, "16": NC, "17": NC, "18": NC, "19": NC, "20": NC,
           "21": "GND", "22": "GND"},
    "J4": {"1": "GND", "2": "I2S_BCK", "3": "I2S_DIN", "4": "I2S_LCK", "5": "GND", "6": "+3V3"},
    "J5": {"1": "+3V3", "2": "SD_CS", "3": "SD_MOSI", "4": "SD_CLK", "5": "SD_MISO", "6": "GND"},
    "Q1": {"E": "+5V", "B": "Q1_B", "C": "~{ROMCS}"},
    "Q2": {"E": "GND", "B": "Q2_B", "C": "Q2_C"},
    "R1": {"1": "Q1_B", "2": "Q2_C"},
    "R2": {"1": "+5V", "2": "Q1_B"},
    "R3": {"1": "ROMOFF", "2": "Q2_B"},
    "D1": {"A": "+5V", "K": "ESP_5V"},
    "R4": {"1": "+5V", "2": "~{WAIT}"},
    "R5": {"1": "+3V3", "2": "LOAD"},
    "R6": {"1": "ACK", "2": "GND"},
    "R7": {"1": "TXSET", "2": "GND"},
    "R8": {"1": "SER", "2": "GND"},
    "R9": {"1": "SRCLK", "2": "GND"},
    "R10": {"1": "RCLK", "2": "GND"},
    "R11": {"1": "BOOTEN", "2": "GND"},
    "JP1": {"1": "+5V", "2": "BOOTEN"},
    "C1": {"1": "+5V", "2": "GND"}, "C2": {"1": "+5V", "2": "GND"},
    "C3": {"1": "+5V", "2": "GND"}, "C4": {"1": "+5V", "2": "GND"},
    "C5": {"1": "+3V3", "2": "GND"}, "C6": {"1": "+3V3", "2": "GND"},
    "C7": {"1": "+5V", "2": "GND"}, "C8": {"1": "+3V3", "2": "GND"},
}
POWER = {"+5V": "power:+5V", "+3V3": "power:+3V3", "GND": "power:GND"}
PWR_FLAGS = [("+5V", (100, 102)), ("GND", (108, 102)), ("+3V3", (116, 102))]

NOTES = [
    ((6, 6), "vgm-soundcard Spectrum interface, first version (generated by gen_schematic.py). "
             "Design notes: boards/spectrum/README.md. GAL logic: boards/spectrum/gal/src."),
    ((6, 8), "J1: female 2x28 edge socket, 2.54 mm, key at pin 5 (a = Spectrum underside, "
               "b = component side). Footprint still to choose."),
    ((44, 86), "ROM off: ROMOFF high -> Q2 -> Q1 pulls /ROMCS high (about 7 mA through the 48K's R33)"),
    ((56, 100), "Pull resistors: /WAIT to 5V; LOAD to 3V3 (loader on at power-on); "
                "ACK, TXSET, SER, SRCLK, RCLK, BOOTEN to GND. JP1 fitted = loader on."),
]


# ---------------------------------------------------------------------------------------------
# Symbols

def gal_symbol():
    """A GAL22V10 symbol for the project library."""
    def pin(kind, x, y, ang, name, num):
        return ["pin", kind, "line", ["at", fmt(x), fmt(y), str(ang)], ["length", "5.08"],
                ["name", q(name), ["effects", ["font", ["size", "1.27", "1.27"]]]],
                ["number", q(num), ["effects", ["font", ["size", "1.27", "1.27"]]]]]

    pins = []
    left = [("1", "I0/CLK")] + [(str(n), f"I{n - 1}") for n in range(2, 12)] + [("13", "I11")]
    for i, (num, name) in enumerate(left):
        pins.append(pin("input", -15.24, 15.24 - U * i, 0, name, num))
    for i, n in enumerate(range(23, 13, -1)):
        pins.append(pin("bidirectional", 15.24, 15.24 - U * i, 180, f"IO{23 - n}", str(n)))
    pins.append(pin("power_in", 0, 22.86, 270, "VCC", "24"))
    pins.append(pin("power_in", 0, -20.32, 90, "GND", "12"))

    def prop(k, v, x, y, hide=False):
        p = ["property", q(k), q(v), ["at", fmt(x), fmt(y), "0"]]
        if hide:
            p.append(["hide", "yes"])
        p.append(["effects", ["font", ["size", "1.27", "1.27"]]])
        return p

    return ["symbol", q("GAL22V10"), ["pin_names", ["offset", "1.016"]],
            ["exclude_from_sim", "no"], ["in_bom", "yes"], ["on_board", "yes"],
            prop("Reference", "U", -7.62, 19.05), prop("Value", "GAL22V10", 2.54, 19.05),
            prop("Footprint", "Package_DIP:DIP-24_W7.62mm_LongPads", 0, 0, True),
            prop("Datasheet", "", 0, 0, True),
            prop("Description", "GAL22V10 / ATF22V10C programmable logic, DIP-24", 0, 0, True),
            ["property", q("ki_fp_filters"), q("DIP*W7.62mm*"), ["at", "0", "0", "0"], ["hide", "yes"],
             ["effects", ["font", ["size", "1.27", "1.27"]]]],
            ["symbol", q("GAL22V10_0_1"),
             ["rectangle", ["start", "-10.16", "17.78"], ["end", "10.16", "-15.24"],
              ["stroke", ["width", "0.254"], ["type", "default"]], ["fill", ["type", "background"]]]],
            ["symbol", q("GAL22V10_1_1")] + pins]


_libs = {}


def lib_symbol(lib_id):
    """The library symbol for lib_id, flattened if it extends another, named lib_id."""
    lib, name = lib_id.split(":")
    if lib == PROJECT_LIB:
        s = gal_symbol()
    else:
        if lib not in _libs:
            top = parse(open(KICAD_SYMBOLS + lib + ".kicad_sym", encoding="utf-8").read())[0]
            _libs[lib] = {unq(e[1]): e for e in find(top, "symbol")}
        syms = _libs[lib]
        s = copy.deepcopy(syms[name])
        ext = first(s, "extends")
        if ext:
            parent = copy.deepcopy(syms[unq(ext[1])])
            pname = unq(ext[1])
            body = [e for e in parent[2:] if isinstance(e, list) and e[0] == "symbol"]
            for b in body:
                b[1] = q(name + unq(b[1])[len(pname):])
            own = [e for e in s[2:] if not (isinstance(e, list) and e[0] == "extends")]
            flags = [e for e in parent[2:] if isinstance(e, list) and e[0] in
                     ("pin_numbers", "pin_names", "exclude_from_sim", "in_bom", "on_board", "power")]
            ownkeys = {e[0] for e in own if isinstance(e, list)}
            ownprops = {unq(e[1]) for e in own if isinstance(e, list) and e[0] == "property"}
            inherited = [e for e in parent[2:] if isinstance(e, list) and e[0] == "property"
                         and unq(e[1]) not in ownprops]
            s = ["symbol", s[1]] + [f for f in flags if f[0] not in ownkeys] + own + inherited + body
    s = copy.deepcopy(s)
    s[1] = q(lib_id)
    return s


def symbol_pins(sym, unit):
    """{number: (x, y, angle, type)} for one unit (0 = all units)."""
    pins = {}
    for sub in find(sym, "symbol"):
        parts = unq(sub[1]).rsplit("_", 2)
        u = int(parts[-2])
        if unit and u not in (0, unit):
            continue
        for p in find(sub, "pin"):
            at = first(p, "at")
            pins[unq(first(p, "number")[1])] = (float(at[1]), float(at[2]), int(float(at[3])), p[1])
    return pins


# ---------------------------------------------------------------------------------------------
# Schematic items

def effects(size=1.27, justify=None, hide=False):
    e = ["effects", ["font", ["size", fmt(size), fmt(size)]]]
    if justify:
        e.append(["justify"] + justify.split())
    if hide:
        e.append(["hide", "yes"])
    return e


def wire(x1, y1, x2, y2):
    return ["wire", ["pts", ["xy", fmt(x1), fmt(y1)], ["xy", fmt(x2), fmt(y2)]],
            ["stroke", ["width", "0"], ["type", "default"]], ["uuid", q(uid("w", x1, y1, x2, y2))]]


def label(net, x, y, d):
    ang, just = {(-1, 0): (180, "right bottom"), (1, 0): (0, "left bottom"),
                 (0, -1): (90, "left bottom"), (0, 1): (270, "right bottom")}[d]
    return ["label", q(net), ["at", fmt(x), fmt(y), str(ang)], effects(justify=just),
            ["uuid", q(uid("l", net, x, y))]]


def no_connect(x, y):
    return ["no_connect", ["at", fmt(x), fmt(y)], ["uuid", q(uid("nc", x, y))]]


def text(x, y, s):
    return ["text", q(s), ["exclude_from_sim", "no"], ["at", fmt(x), fmt(y), "0"],
            effects(justify="left bottom"), ["uuid", q(uid("t", s))]]


_pwr_count = [0]


def place(lib_id, sym, ref, value, footprint, x, y, unit=1, rot=0, moved=None):
    """A placed symbol instance. moved: {property: (x, y, justify) relative to the symbol, or
    None to hide it}."""
    moved = moved or {}
    props = []
    for p in find(sym, "property"):
        key = unq(p[1])
        if key.startswith("ki_"):
            continue
        val = {"Reference": ref, "Value": value, "Footprint": footprint}.get(key, unq(p[2]))
        at = first(p, "at")
        px, py = float(at[1]), float(at[2])
        ang = int(float(at[3])) if len(at) > 3 else 0
        for _ in range(rot // 90):  # rotate the text position with the symbol (counter-clockwise)
            px, py = -py, px
        hidden = first(p, "hide") is not None or key not in ("Reference", "Value")
        if lib_id.startswith("power:") and key == "Reference":
            hidden = True
        e = copy.deepcopy(first(p, "effects")) or effects()
        if key in moved:
            if moved[key] is None:
                hidden = True
            else:
                px, py, just = moved[key]
                ang = 0
                e = effects(justify=just)
        props.append(["property", q(key), q(val), ["at", fmt(x + px), fmt(y - py), str(ang)]]
                     + ([["hide", "yes"]] if hidden else []) + [e])
    pins = symbol_pins(sym, unit)
    return (["symbol", ["lib_id", q(lib_id)], ["at", fmt(x), fmt(y), str(rot)], ["unit", str(unit)],
             ["exclude_from_sim", "no"], ["in_bom", "no" if lib_id.startswith("power:") else "yes"],
             ["on_board", "yes"], ["dnp", "no"], ["uuid", q(uid("s", ref, unit))]]
            + props
            + [["pin", q(n), ["uuid", q(uid("p", ref, unit, n))]] for n in pins]
            + [["instances", ["project", q(NAME), ["path", q("/" + ROOT), ["reference", q(ref)],
                                                     ["unit", str(unit)]]]]])


def power(net, x, y, d, syms, items):
    """A power symbol at (x, y), pointing in direction d."""
    lib_id = POWER[net]
    up = {(0, -1): 0, (0, 1): 180, (-1, 0): 90, (1, 0): 270}[d]
    rot = up if net != "GND" else (up + 180) % 360
    _pwr_count[0] += 1
    ref = f"#PWR{_pwr_count[0]:03d}"
    items.append(place(lib_id, syms[lib_id], ref, net, "", x, y, 1, rot))


def place_power(ends, stubs, syms, items):
    """Power symbols on the pin wires. Pins out to the side: neighbouring pins on the same supply
    share a wire and one upright symbol; a single one gets an upright symbol if there is room,
    else one pointing outwards. Pins out of the top or bottom: one pointing outwards."""
    def blocked(x, y, v):
        yy = y + v * U
        return any(abs(a[1] - yy) < 0.01 and abs(a[3] - yy) < 0.01
                   and min(a[0], a[2]) - 0.01 <= x <= max(a[0], a[2]) + 0.01 for a in stubs)

    side = {}
    for net, x, y, d in ends:
        if d[1]:
            power(net, x, y, d, syms, items)
        else:
            side.setdefault((net, round(x, 3), d), []).append(y)
    for (net, x, d), ys in side.items():
        ys.sort()
        runs = [[ys[0]]]
        for y in ys[1:]:
            if abs(y - runs[-1][-1] - U) < 0.01:
                runs[-1].append(y)
            else:
                runs.append([y])
        v = 1 if net == "GND" else -1  # GND points down, the supplies up
        for run in runs:
            for a, b in zip(run, run[1:]):
                items.append(wire(x, a, x, b))
            end = run[-1] if v > 0 else run[0]
            if len(run) > 1 or not blocked(x, end, v):
                power(net, x, end, (0, v), syms, items)
            else:
                power(net, x, end, d, syms, items)


def main():
    syms = {}
    for part in PARTS.values():
        syms.setdefault(part[0], lib_symbol(part[0]))
    for lib_id in list(POWER.values()) + ["power:PWR_FLAG"]:
        syms.setdefault(lib_id, lib_symbol(lib_id))

    items = []
    used = {}         # net -> number of pins on it
    seen = {}         # ref -> set of pins placed
    stubs = []        # every pin's wire
    power_ends = []   # (net, x, y, direction) for the power pins
    for key, part in PARTS.items():
        lib_id, value, fp, (gx, gy) = part[:4]
        unit = part[4] if len(part) > 4 else 1
        ref = key.split(".")[0]
        X, Y = gx * U, gy * U
        sym = syms[lib_id]
        moved = None
        if lib_id == "4xxx:4050" and unit < 7:
            moved = {"Reference": (-2.54, 4.445, "left bottom"), "Value": None}
        if lib_id.endswith(":GAL22V10"):
            moved = {"Reference": (-10.16, 19.05, "left bottom"), "Value": (1.27, -17.78, "left bottom")}
        items.append(place(lib_id, sym, ref, value, fp, X, Y, unit, moved=moved))
        conns = CONNECTIONS[ref]
        named = {}
        for p in find(sym, "symbol"):
            for pin in find(p, "pin"):
                named[unq(first(pin, "name")[1])] = unq(first(pin, "number")[1])
        for num, (px, py, ang, kind) in symbol_pins(sym, unit).items():
            net = conns.get(num)
            if net is None:  # transistor and diode tables use pin names (B, C, E, A, K)
                for nm, n in named.items():
                    if n == num and nm in conns:
                        net = conns[nm]
            if net is None:
                raise SystemExit(f"{ref} pin {num} has no connection in the table")
            seen.setdefault(ref, set()).add(num)
            x0, y0 = X + px, Y - py
            d = {0: (-1, 0), 180: (1, 0), 90: (0, 1), 270: (0, -1)}[ang]
            if net == NC:
                items.append(no_connect(x0, y0))
                continue
            x1, y1 = x0 + d[0] * U, y0 + d[1] * U
            items.append(wire(x0, y0, x1, y1))
            stubs.append((x0, y0, x1, y1))
            if net in POWER:
                power_ends.append((net, x1, y1, d))
            else:
                items.append(label(net, x1, y1, d))
            used[net] = used.get(net, 0) + 1
    for ref, conns in CONNECTIONS.items():
        missing = set(conns) - seen.get(ref, set())
        names_ok = {"B", "C", "E", "A", "K"}
        if missing - names_ok:
            raise SystemExit(f"{ref}: table pins not on the symbol: {sorted(missing - names_ok)}")
    lonely = [n for n, c in used.items() if c < 2 and n not in POWER]
    if lonely:
        raise SystemExit(f"nets with only one pin: {lonely}")

    place_power(power_ends, stubs, syms, items)

    # power flags: PWR_FLAG and the power symbol on the ends of a short wire
    for i, (net, (gx, gy)) in enumerate(PWR_FLAGS):
        x, y = gx * U, gy * U
        items.append(wire(x, y, x + 2 * U, y))
        items.append(place("power:PWR_FLAG", syms["power:PWR_FLAG"], f"#FLG{i + 1:02d}", "PWR_FLAG", "",
                           x, y))
        power(net, x + 2 * U, y, (0, -1) if net != "GND" else (0, 1), syms, items)

    for (gx, gy), s in NOTES:
        items.append(text(gx * U, gy * U, s))

    sch = ["kicad_sch", ["version", "20260306"], ["generator", q("eeschema")],
           ["generator_version", q("10.0")], ["uuid", q(ROOT)], ["paper", q("A3")],
           ["title_block", ["title", q("vgm-soundcard Spectrum interface")], ["date", q("2026-12-20")],
            ["rev", q("0.1")], ["company", q("Submeson Brain Corporation")]],
           ["lib_symbols"] + list(syms.values())] + items + [
        ["sheet_instances", ["path", q("/"), ["page", q("1")]]], ["embedded_fonts", "no"]]
    with open(os.path.join(HERE, NAME + ".kicad_sch"), "w", encoding="utf-8", newline="\n") as f:
        f.write(dump(sch) + "\n")

    lib = ["kicad_symbol_lib", ["version", "20251024"], ["generator", q("gen_schematic")],
           ["generator_version", q("10.0")], gal_symbol()]
    with open(os.path.join(HERE, PROJECT_LIB + ".kicad_sym"), "w", encoding="utf-8", newline="\n") as f:
        f.write(dump(lib) + "\n")
    with open(os.path.join(HERE, "sym-lib-table"), "w", encoding="utf-8", newline="\n") as f:
        f.write('(sym_lib_table\n\t(version 7)\n\t(lib (name "%s") (type "KiCad") '
                '(uri "${KIPRJMOD}/%s.kicad_sym") (options "") (descr "Project symbols"))\n)\n'
                % (PROJECT_LIB, PROJECT_LIB))
    pro = os.path.join(HERE, NAME + ".kicad_pro")
    if not os.path.exists(pro):
        with open(pro, "w", encoding="utf-8", newline="\n") as f:
            json.dump({"meta": {"filename": NAME + ".kicad_pro", "version": 3}}, f, indent=2)
    print(f"{len(PARTS)} symbols placed, {len(used)} nets")


if __name__ == "__main__":
    main()

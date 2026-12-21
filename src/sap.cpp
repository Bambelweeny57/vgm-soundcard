// SAP player (see sap.h): the file's header, a 6502 and the Atari's memory map around the POKEYs.
#include "sap.h"
#include <cstdio>
#include <cstring>

namespace sap {

polys poly;

#define LINE_CYCLES 114 // machine cycles per scan line
#define RETURN_PC 0xD200 // a routine we call returns here (I/O space, so no tune's code is there)

static uint16_t hex16(const char *s) { return (uint16_t)strtoul(s, nullptr, 16); }

static void copy_text(char *to, size_t len, const char *from)
{
    while (*from == ' ' || *from == '"')
        from++;
    size_t n = 0;
    for (; *from && *from != '"' && n < len - 1; from++)
        to[n++] = *from >= ' ' && *from < 0x7f ? *from : '?';
    to[n] = 0;
}

bool player::load(const uint8_t *data, size_t len)
{
    file = data, size = len;
    memset(&inf, 0, sizeof inf);
    inf.songs = 1;
    inf.type = '?';
    error[0] = 0;
    ok = false;
    if (len < 5 || memcmp(data, "SAP\r\n", 5)) {
        snprintf(error, sizeof error, "not a SAP file");
        return false;
    }
    size_t at = 5;
    int times = 0;
    bool fastplay = false;
    while (at + 1 < len && !(data[at] == 0xff && data[at + 1] == 0xff)) {
        char line[128];
        size_t n = 0;
        for (; at < len && data[at] != '\n'; at++)
            if (data[at] != '\r' && n < sizeof line - 1)
                line[n++] = (char)data[at];
        at++;
        line[n] = 0;
        char *val = strchr(line, ' ');
        if (val)
            *val++ = 0;
        else
            val = line + n;
        if (!strcmp(line, "AUTHOR"))
            copy_text(inf.author, sizeof inf.author, val);
        else if (!strcmp(line, "NAME"))
            copy_text(inf.name, sizeof inf.name, val);
        else if (!strcmp(line, "DATE"))
            copy_text(inf.date, sizeof inf.date, val);
        else if (!strcmp(line, "SONGS"))
            inf.songs = atoi(val);
        else if (!strcmp(line, "DEFSONG"))
            inf.defsong = atoi(val);
        else if (!strcmp(line, "STEREO"))
            inf.stereo = true;
        else if (!strcmp(line, "NTSC"))
            inf.ntsc = true;
        else if (!strcmp(line, "TYPE"))
            inf.type = *val;
        else if (!strcmp(line, "FASTPLAY"))
            inf.fastplay = atoi(val), fastplay = true;
        else if (!strcmp(line, "INIT"))
            inf.init = hex16(val);
        else if (!strcmp(line, "PLAYER"))
            inf.player = hex16(val);
        else if (!strcmp(line, "MUSIC"))
            inf.music = hex16(val), inf.has_music = true;
        else if (!strcmp(line, "TIME") && times < SAP_MAX_SONGS) {
            char *colon = strchr(val, ':');
            float t = colon ? atoi(val) * 60 + (float)strtod(colon + 1, nullptr) : (float)strtod(val, nullptr);
            inf.time[times] = t;
            inf.loop[times++] = strstr(val, "LOOP") != nullptr;
        }
    }
    if (inf.songs < 1)
        inf.songs = 1;
    if (inf.songs > SAP_MAX_SONGS)
        inf.songs = SAP_MAX_SONGS;
    if (!fastplay || inf.fastplay <= 0)
        inf.fastplay = inf.ntsc ? 262 : 312;
    lines = inf.ntsc ? 262 : 312;
    clock = inf.ntsc ? 1789772 : 1773447;
    rate = clock / POKEY_CYCLES;
    frame_cycles = inf.fastplay * LINE_CYCLES;

    // The binary part: Atari DOS blocks, each start and end address (little-endian) then the
    // bytes, the first one after an 0xFF 0xFF (which any later block may repeat).
    bin = data + at;
    size_t p = at, blocks = 0;
    while (p < len) {
        if (p + 1 < len && data[p] == 0xff && data[p + 1] == 0xff)
            p += 2;
        if (p + 4 > len)
            break;
        uint16_t from = data[p] | data[p + 1] << 8, to = data[p + 2] | data[p + 3] << 8;
        if (to < from || p + 4 + (to - from + 1) > len) {
            snprintf(error, sizeof error, "damaged binary part");
            return false;
        }
        p += 4 + (to - from + 1);
        blocks++;
    }
    if (!blocks) {
        snprintf(error, sizeof error, "no binary part");
        return false;
    }
    if (inf.type == 'B' && inf.init && inf.player)
        return true;
    if (inf.type == 'C' && inf.player && inf.has_music)
        return true;
    snprintf(error, sizeof error, "SAP type %c not played yet", inf.type);
    return false;
}

bool player::start(int song)
{
    if (!ram)
        ram = (uint8_t *)alloc(0x10000);
    if (!ram) {
        snprintf(error, sizeof error, "no memory");
        return ok = false;
    }
    memset(ram, 0, 0x10000);
    for (size_t p = bin - file; p + 4 <= size;) {
        if (file[p] == 0xff && file[p + 1] == 0xff)
            p += 2;
        uint16_t from = file[p] | file[p + 1] << 8, to = file[p + 2] | file[p + 3] << 8;
        memcpy(ram + from, file + p + 4, to - from + 1);
        p += 4 + (to - from + 1);
    }
    chip[0].reset();
    chip[1].reset();
    for (int ch = 0; ch < 2; ch++)
        dc_in[ch] = dc_out[ch] = 0;
    a = x = y = 0;
    s = 0xff;
    p = 0x34;
    cycle = rendered = next_frame = 0;
    in_routine = false;
    ok = true;
    error[0] = 0;
    if (inf.type == 'B') {
        call(inf.init, (uint8_t)song, 0, 0);
        ok = run_untimed(10000000);
    } else { // C: the CMC player
        call(inf.player + 3, 0x70, inf.music & 0xff, inf.music >> 8);
        ok = run_untimed(10000000);
        call(inf.player + 3, 0x00, (uint8_t)song, 0);
        ok = ok && run_untimed(10000000);
    }
    cycle = 0;
    return ok;
}

void player::stop()
{
    free(ram);
    ram = nullptr;
}

void player::call(uint16_t addr, uint8_t a_, uint8_t x_, uint8_t y_)
{
    push((RETURN_PC - 1) >> 8);
    push((RETURN_PC - 1) & 0xff);
    pc = addr;
    a = a_, x = x_, y = y_;
    in_routine = true;
    routine_start = cycle;
}

// Runs a routine to its end before the tune starts; its POKEY writes all land at time 0.
bool player::run_untimed(uint32_t max_cycles)
{
    untimed = true;
    uint32_t spent = 0;
    while (in_routine && spent < max_cycles) {
        int c = step();
        if (!c) {
            untimed = in_routine = false;
            return false;
        }
        spent += c;
        cycle += c;
        if (pc == RETURN_PC)
            in_routine = false;
    }
    untimed = false;
    if (in_routine) {
        snprintf(error, sizeof error, "init never returns");
        in_routine = false;
        return false;
    }
    return true;
}

void player::render()
{
    chip[0].count = chip[1].count = 0;
    uint32_t target = rendered + FRAMES * POKEY_CYCLES;
    uint16_t play = inf.type == 'B' ? inf.player : inf.player + 6;
    while (ok && (int32_t)(cycle - target) < 0) {
        if (!in_routine) {
            if ((int32_t)(cycle - next_frame) >= 0) {
                call(play, 0, 0, 0);
                next_frame += frame_cycles;
            } else {
                cycle = (int32_t)(next_frame - target) < 0 ? next_frame : target;
                continue;
            }
        }
        int c = step();
        if (!c) {
            ok = in_routine = false;
            break;
        }
        cycle += c;
        if (pc == RETURN_PC)
            in_routine = false;
        else if (cycle - routine_start > 50 * frame_cycles) {
            snprintf(error, sizeof error, "player never returns");
            ok = in_routine = false;
        }
    }
    int chips = inf.stereo ? 2 : 1;
    for (int n = 0; n < chips; n++)
        chip[n].run(target);
    rendered = target;
    const float k = POKEY_SCALE / POKEY_CYCLES;
    for (int i = 0; i < FRAMES; i++)
        for (int ch = 0; ch < 2; ch++) {
            pokey &c = chip[inf.stereo ? ch : 0];
            float v = i < c.count ? c.buf[i] * k : 0;
            // DC blocker (about 18 Hz): POKEY outputs only positive levels
            dc_out[ch] = v - dc_in[ch] + 0.998f * dc_out[ch];
            dc_in[ch] = v;
            out[2 * i + ch] = dc_out[ch];
        }
}

// The Atari's memory map: RAM everywhere except the chips at 0xD000-0xD7FF.
uint8_t player::rd(uint16_t addr)
{
    if ((addr & 0xf800) != 0xd000)
        return ram[addr];
    switch (addr & 0xff00) {
    case 0xd000: // GTIA
        if ((addr & 0x1f) == 0x14)
            return inf.ntsc ? 0x0f : 0x01; // PAL
        if ((addr & 0x1f) == 0x1f)
            return 0x07; // CONSOL: no keys pressed
        return 0xff;
    case 0xd200: { // POKEY
        int reg = addr & 0x0f;
        pokey &c = chip[inf.stereo && addr & 0x10 ? 1 : 0];
        if (reg == 0x0a)
            return c.random(untimed ? 0 : op_cycle);
        return 0xff;
    }
    case 0xd400: // ANTIC
        if ((addr & 0x0f) == 0x0b) // VCOUNT: scan line / 2
            return (uint8_t)(op_cycle / LINE_CYCLES % lines / 2);
        return 0xff;
    default:
        return 0xff;
    }
}

void player::wr(uint16_t addr, uint8_t v)
{
    if ((addr & 0xf800) != 0xd000) {
        ram[addr] = v;
        return;
    }
    if ((addr & 0xff00) == 0xd200) {
        pokey &c = chip[inf.stereo && addr & 0x10 ? 1 : 0];
        c.write(untimed ? 0 : op_cycle, addr, v);
    } else if ((addr & 0xff0f) == 0xd40a && !untimed) { // WSYNC: wait for the end of the scan line
        cycle += LINE_CYCLES - op_cycle % LINE_CYCLES;
    }
}

inline void nz(uint8_t &p, uint8_t v) { p = (uint8_t)((p & ~0x82) | (v & 0x80) | (v ? 0 : 2)); }

void player::adc(uint8_t m)
{
    unsigned c = p & 1;
    if (p & 8) { // decimal, as the NMOS 6502 does it
        unsigned lo = (a & 15) + (m & 15) + c, hi = (a >> 4) + (m >> 4);
        if (lo > 9)
            lo += 6;
        if (lo > 15)
            hi++;
        bool z = ((a + m + c) & 0xff) == 0;
        uint8_t v = (uint8_t)(~(a ^ m) & (a ^ (hi << 4)) & 0x80);
        if (hi > 9)
            hi += 6;
        p = (uint8_t)((p & ~0xc3) | (hi << 4 & 0x80) | (v ? 0x40 : 0) | (z ? 2 : 0) | (hi > 15 ? 1 : 0));
        a = (uint8_t)(hi << 4 | (lo & 15));
        return;
    }
    unsigned t = a + m + c;
    p = (uint8_t)((p & ~0x41) | (~(a ^ m) & (a ^ t) & 0x80 ? 0x40 : 0) | (t > 0xff ? 1 : 0));
    a = (uint8_t)t;
    nz(p, a);
}

void player::sbc(uint8_t m)
{
    if (!(p & 8)) {
        adc(m ^ 0xff);
        return;
    }
    unsigned b = 1 - (p & 1);
    int t = a - m - b;
    int lo = (a & 15) - (m & 15) - (int)b, hi = (a >> 4) - (m >> 4);
    if (lo & 0x10)
        lo -= 6, hi--;
    if (hi & 0x10)
        hi -= 6;
    p = (uint8_t)((p & ~0x41) | ((a ^ m) & (a ^ t) & 0x80 ? 0x40 : 0) | (t >= 0 ? 1 : 0));
    nz(p, (uint8_t)t);
    a = (uint8_t)(hi << 4 | (lo & 15));
}

int player::step()
{
    op_cycle = cycle;
    uint8_t op = ram[pc++];
    uint16_t ad = 0;
    uint8_t m;
    int c = 0;
#define IMM() (ad = pc++)
#define ZP() (ad = ram[pc++])
#define ZPX() (ad = (uint8_t)(ram[pc++] + x))
#define ZPY() (ad = (uint8_t)(ram[pc++] + y))
#define ABS() (ad = (uint16_t)(ram[pc] | ram[(uint16_t)(pc + 1)] << 8), pc += 2)
#define IDX(r, pen)                                                                                 \
    do {                                                                                            \
        uint16_t b_ = (uint16_t)(ram[pc] | ram[(uint16_t)(pc + 1)] << 8);                           \
        pc += 2;                                                                                    \
        ad = (uint16_t)(b_ + (r));                                                                  \
        if ((pen) && (b_ ^ ad) & 0x100)                                                             \
            c++;                                                                                    \
    } while (0)

    // ORA AND EOR ADC STA LDA CMP SBC: opcode aaabbb01, bbb the addressing mode
    if ((op & 3) == 1) {
        int fn = op >> 5, mode = op >> 2 & 7;
        bool st = fn == 4;
        switch (mode) {
        case 0: { // (zp,X)
            uint8_t z = (uint8_t)(ram[pc++] + x);
            ad = (uint16_t)(ram[z] | ram[(uint8_t)(z + 1)] << 8);
            c = 6;
            break;
        }
        case 1:
            ZP();
            c = 3;
            break;
        case 2:
            if (st) { // 0x89: an unofficial NOP #imm
                pc++;
                return 2;
            }
            IMM();
            c = 2;
            break;
        case 3:
            ABS();
            c = 4;
            break;
        case 4: { // (zp),Y
            uint8_t z = ram[pc++];
            uint16_t b = (uint16_t)(ram[z] | ram[(uint8_t)(z + 1)] << 8);
            ad = (uint16_t)(b + y);
            c = st ? 6 : 5 + ((b ^ ad) & 0x100 ? 1 : 0);
            break;
        }
        case 5:
            ZPX();
            c = 4;
            break;
        case 6:
            c = st ? 5 : 4;
            IDX(y, !st);
            break;
        default:
            c = st ? 5 : 4;
            IDX(x, !st);
            break;
        }
        if (st) {
            wr(ad, a);
            return c;
        }
        m = rd(ad);
        switch (fn) {
        case 0:
            nz(p, a |= m);
            break;
        case 1:
            nz(p, a &= m);
            break;
        case 2:
            nz(p, a ^= m);
            break;
        case 3:
            adc(m);
            break;
        case 5:
            nz(p, a = m);
            break;
        case 6:
            p = (uint8_t)((p & ~1) | (a >= m ? 1 : 0));
            nz(p, (uint8_t)(a - m));
            break;
        default:
            sbc(m);
            break;
        }
        return c;
    }

    auto cmp = [&](uint8_t r, uint8_t v) {
        p = (uint8_t)((p & ~1) | (r >= v ? 1 : 0));
        nz(p, (uint8_t)(r - v));
    };
    auto bit = [&](uint8_t v) { p = (uint8_t)((p & ~0xc2) | (v & 0xc0) | ((a & v) ? 0 : 2)); };

    // Branches: opcode ffw10000, ff the flag (N V C Z), w the value that branches
    if ((op & 0x1f) == 0x10) {
        static const uint8_t flag[4] = { 0x80, 0x40, 0x01, 0x02 };
        int8_t off = (int8_t)ram[pc++];
        if (!(p & flag[op >> 6]) == !(op & 0x20)) {
            uint16_t t = (uint16_t)(pc + off);
            c = (t ^ pc) & 0x100 ? 4 : 3;
            pc = t;
            return c;
        }
        return 2;
    }

    switch (op) {
    case 0xa2: IMM(); nz(p, x = rd(ad)); return 2;
    case 0xa6: ZP(); nz(p, x = rd(ad)); return 3;
    case 0xb6: ZPY(); nz(p, x = rd(ad)); return 4;
    case 0xae: ABS(); nz(p, x = rd(ad)); return 4;
    case 0xbe: c = 4; IDX(y, true); nz(p, x = rd(ad)); return c;
    case 0xa0: IMM(); nz(p, y = rd(ad)); return 2;
    case 0xa4: ZP(); nz(p, y = rd(ad)); return 3;
    case 0xb4: ZPX(); nz(p, y = rd(ad)); return 4;
    case 0xac: ABS(); nz(p, y = rd(ad)); return 4;
    case 0xbc: c = 4; IDX(x, true); nz(p, y = rd(ad)); return c;
    case 0x86: ZP(); wr(ad, x); return 3;
    case 0x96: ZPY(); wr(ad, x); return 4;
    case 0x8e: ABS(); wr(ad, x); return 4;
    case 0x84: ZP(); wr(ad, y); return 3;
    case 0x94: ZPX(); wr(ad, y); return 4;
    case 0x8c: ABS(); wr(ad, y); return 4;
    case 0xe0: IMM(); cmp(x, rd(ad)); return 2;
    case 0xe4: ZP(); cmp(x, rd(ad)); return 3;
    case 0xec: ABS(); cmp(x, rd(ad)); return 4;
    case 0xc0: IMM(); cmp(y, rd(ad)); return 2;
    case 0xc4: ZP(); cmp(y, rd(ad)); return 3;
    case 0xcc: ABS(); cmp(y, rd(ad)); return 4;
    case 0x24: ZP(); bit(rd(ad)); return 3;
    case 0x2c: ABS(); bit(rd(ad)); return 4;
    case 0x4c: ABS(); pc = ad; return 3;
    case 0x6c: // JMP (ind), with the 6502's page wrap
        ABS();
        pc = (uint16_t)(rd(ad) | rd((uint16_t)((ad & 0xff00) | ((ad + 1) & 0xff))) << 8);
        return 5;
    case 0x20:
        ABS();
        push((uint8_t)((pc - 1) >> 8));
        push((uint8_t)(pc - 1));
        pc = ad;
        return 6;
    case 0x60: {
        uint8_t lo = pull();
        pc = (uint16_t)((lo | pull() << 8) + 1);
        return 6;
    }
    case 0x40: {
        p = (uint8_t)((pull() & ~0x10) | 0x20);
        uint8_t lo = pull();
        pc = (uint16_t)(lo | pull() << 8);
        return 6;
    }
    case 0x48: push(a); return 3;
    case 0x08: push(p | 0x30); return 3;
    case 0x68: nz(p, a = pull()); return 4;
    case 0x28: p = (uint8_t)((pull() & ~0x10) | 0x20); return 4;
    case 0x18: p &= ~1; return 2;
    case 0x38: p |= 1; return 2;
    case 0x58: p &= ~4; return 2;
    case 0x78: p |= 4; return 2;
    case 0xb8: p &= ~0x40; return 2;
    case 0xd8: p &= ~8; return 2;
    case 0xf8: p |= 8; return 2;
    case 0xaa: nz(p, x = a); return 2;
    case 0xa8: nz(p, y = a); return 2;
    case 0xba: nz(p, x = s); return 2;
    case 0x8a: nz(p, a = x); return 2;
    case 0x9a: s = x; return 2;
    case 0x98: nz(p, a = y); return 2;
    case 0xe8: nz(p, ++x); return 2;
    case 0xc8: nz(p, ++y); return 2;
    case 0xca: nz(p, --x); return 2;
    case 0x88: nz(p, --y); return 2;
    case 0xea: return 2;
    // unofficial NOPs some players use
    case 0x1a: case 0x3a: case 0x5a: case 0x7a: case 0xda: case 0xfa: return 2;
    case 0x80: case 0x82: case 0xc2: case 0xe2: pc++; return 2;
    case 0x04: case 0x44: case 0x64: pc++; return 3;
    case 0x14: case 0x34: case 0x54: case 0x74: case 0xd4: case 0xf4: pc++; return 4;
    case 0x0c: pc += 2; return 4;
    case 0x1c: case 0x3c: case 0x5c: case 0x7c: case 0xdc: case 0xfc: c = 4; IDX(x, true); return c;
    default:
        break;
    }

    // ASL ROL LSR ROR DEC INC: opcode aaabbb10
    if ((op & 3) == 2) {
        int fn = op >> 5, mode = op >> 2 & 7;
        auto rmw = [&](uint8_t v) -> uint8_t {
            uint8_t cin = p & 1, r;
            switch (fn) {
            case 0: p = (uint8_t)((p & ~1) | v >> 7); r = (uint8_t)(v << 1); break;
            case 1: p = (uint8_t)((p & ~1) | v >> 7); r = (uint8_t)(v << 1 | cin); break;
            case 2: p = (uint8_t)((p & ~1) | (v & 1)); r = v >> 1; break;
            case 3: p = (uint8_t)((p & ~1) | (v & 1)); r = (uint8_t)(v >> 1 | cin << 7); break;
            case 6: r = (uint8_t)(v - 1); break;
            default: r = (uint8_t)(v + 1); break;
            }
            nz(p, r);
            return r;
        };
        if (fn != 4 && fn != 5 && (mode & 1)) {
            switch (mode) {
            case 1: ZP(); c = 5; break;
            case 3: ABS(); c = 6; break;
            case 5: ZPX(); c = 6; break;
            default: IDX(x, false); c = 7; break;
            }
            wr(ad, rmw(rd(ad)));
            return c;
        }
        if (fn < 4 && mode == 2) {
            a = rmw(a);
            return 2;
        }
    }
    snprintf(error, sizeof error, "6502 opcode %02X at %04X", op, (uint16_t)(pc - 1));
    return 0;
}

} // namespace sap

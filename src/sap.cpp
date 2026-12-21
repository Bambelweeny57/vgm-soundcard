// SAP player (see sap.h): the file's header, a 6502 and the Atari's memory map around the POKEYs.
#include "sap.h"
#include <cstdio>
#include <cstring>

namespace sap {

polys poly;

static const uint8_t timer_bit[4] = { 1, 2, 0, 4 }; // IRQEN / IRQST bit of each channel's timer

// The POKEY's hot functions (pokey.h), here so that they can go in internal RAM on the ESP32.
SAP_HOT uint32_t pokey::period(int c) const
{
    uint32_t base = audctl & 1 ? 114 : 28;
    switch (c) {
    case 0:
        return audctl & 0x40 ? audf[0] + 4u : (audf[0] + 1u) * base;
    case 1:
        if (joined01()) {
            uint32_t v = audf[0] | audf[1] << 8;
            return audctl & 0x40 ? v + 7 : (v + 1) * base;
        }
        return (audf[1] + 1u) * base;
    case 2:
        return audctl & 0x20 ? audf[2] + 4u : (audf[2] + 1u) * base;
    default:
        if (joined23()) {
            uint32_t v = audf[2] | audf[3] << 8;
            return audctl & 0x20 ? v + 7 : (v + 1) * base;
        }
        return (audf[3] + 1u) * base;
    }
}

SAP_HOT int pokey::audible() const
{
    int s = 0;
    for (int c = 0; c < 4; c++) {
        int vol = audc[c] & 15;
        if (!vol)
            continue;
        int bit = audc[c] & 0x10 ? 1 : out[c];
        if (c == 0 && audctl & 4)
            bit ^= hp[0];
        if (c == 1 && audctl & 2)
            bit ^= hp[1];
        if (bit)
            s += vol;
    }
    return s * 8 + extra;
}

SAP_HOT void pokey::underflow(int c)
{
    if (c < 2 && !live[c + 2] && running[c + 2] && (int32_t)(next[c + 2] - now) < 0) {
        // channel 3 / 4 isn't live: its underflows before now take this channel's bit as it was
        skip(c + 2, now - 1);
        hp[c] = out[c];
    }
    next[c] += period(c);
    uint8_t ctl = audc[c];
    if (ctl & 0x80 || poly.p5[now % 31]) { // bit 7 clear: only where the 5-bit noise is 1
        if (ctl & 0x20)
            out[c] ^= 1; // pure tone
        else
            out[c] = ctl & 0x40 ? poly.p4[now % 15] : audctl & 0x80 ? poly.p9[now % 511] : poly.bit17(now);
    }
    if (c >= 2) { // the high-pass flip-flop takes channel 1 / 2's bit as it is now
        skip(c - 2, now);
        hp[c - 2] = out[c - 2];
    }
    irq |= timer_bit[c] & irqen;
}

SAP_HOT void pokey::run(uint32_t t)
{
    while ((int32_t)(t - now) > 0) {
        uint32_t stop = (int32_t)(sample_end - t) < 0 ? sample_end : t;
        for (int c = 0; c < 4; c++)
            if (live[c] && (int32_t)(next[c] - stop) < 0)
                stop = next[c];
        acc += level * (stop - now);
        now = stop;
        bool changed = false;
        for (int c = 0; c < 4; c++)
            if (live[c] && next[c] == now) {
                underflow(c);
                changed = true;
            }
        if (changed)
            level = audible();
        if (now == sample_end) {
            if (count < (int)(sizeof buf / sizeof buf[0]))
                buf[count++] = (int32_t)acc;
            acc = 0;
            sample_end += POKEY_CYCLES;
        }
    }
}

SAP_HOT uint32_t pokey::next_irq() const
{
    uint32_t t = now + 0x40000000;
    for (int c = 0; c < 4; c++)
        if (running[c] && (irqen & timer_bit[c]) && (int32_t)(next[c] - t) < 0)
            t = next[c];
    return t;
}

SAP_HOT void pokey::update_live()
{
    for (int c = 0; c < 4; c++) {
        // heard: has volume, and not volume-only (or is, but through its high-pass filter: audible())
        bool filtered = (c == 0 && audctl & 4) || (c == 1 && audctl & 2);
        bool heard = (audc[c] & 15) && (!(audc[c] & 0x10) || filtered);
        live[c] = running[c] && (heard || (timer_bit[c] & irqen));
    }
    // a filtered channel 1 / 2 with volume is heard through its flip-flop at once, so channel 3 / 4,
    // which sets it, must be live too
    if (audctl & 4 && audc[0] & 15)
        live[2] = running[2];
    if (audctl & 2 && audc[1] & 15)
        live[3] = running[3];
}

// One channel that isn't live: its underflows up to machine cycle t (inclusive, as run() does) at
// once, leaving the output bit as the last of them set it.
SAP_HOT void pokey::skip(int c, uint32_t t)
{
    if (!running[c] || live[c] || (int32_t)(next[c] - t) > 0)
        return;
    uint32_t per = period(c), k = (t - next[c]) / per + 1;
    uint32_t first = next[c], last = first + (k - 1) * per;
    uint8_t ctl = audc[c];
    if (ctl & 0x20) { // pure tone: flips at each underflow the 5-bit noise lets through
        uint32_t flips = k;
        if (!(ctl & 0x80)) {
            if (per % 31 == 0)
                flips = poly.p5[first % 31] ? k : 0;
            else {
                flips = k / 31 * poly.p5_ones;
                for (uint32_t i = 0, n = k % 31; i < n; i++)
                    flips += poly.p5[(first + i * per) % 31];
            }
        }
        out[c] ^= flips & 1;
    } else { // noise: the value at the last underflow let through
        for (uint32_t i = 0, n = k < 31 ? k : 31; i < n; i++) {
            uint32_t at = last - i * per;
            if (ctl & 0x80 || poly.p5[at % 31]) {
                out[c] = ctl & 0x40 ? poly.p4[at % 15] : audctl & 0x80 ? poly.p9[at % 511] : poly.bit17(at);
                break;
            }
        }
    }
    next[c] = last + per;
}

// Brings the channels that aren't live up to machine cycle t. A skipped channel 3 or 4 sets its
// flip-flop from channel 1 or 2 as that was at its own last underflow (a live channel 1 / 2 has
// caught it up before each of its own underflows, so its bit is the same since then).
SAP_HOT void pokey::catch_up(uint32_t t)
{
    for (int c = 2; c < 4; c++)
        if (running[c] && !live[c] && (int32_t)(next[c] - t) <= 0) {
            uint32_t per = period(c), last = next[c] + (t - next[c]) / per * per;
            skip(c - 2, last);
            skip(c, t);
            hp[c - 2] = out[c - 2];
        }
    skip(0, t);
    skip(1, t);
}

SAP_HOT void pokey::write(uint32_t t, int reg, uint8_t v)
{
    run(t);
    catch_up(now);
    reg &= 15;
    if (reg < 8) {
        if (reg & 1)
            audc[reg >> 1] = v;
        else
            audf[reg >> 1] = v; // the divider picks it up at its next underflow, as on the chip
    } else if (reg == 8) {
        audctl = v;
        joins();
    } else if (reg == 14) { // IRQEN: a cleared bit also clears that interrupt
        irqen = v;
        irq &= v;
    } else if (reg == 9) { // STIMER
        for (int c = 0; c < 4; c++)
            next[c] = now + period(c);
    }
    update_live();
    level = audible();
}


#define LINE_CYCLES 114 // machine cycles per scan line
#define RETURN_PC 0xD210 // a routine we call returns here (I/O space, so no tune's code is there). We push
                         // RETURN_PC - 1 for its RTS; players ripped from interrupt handlers add 1 to that
                         // low byte and end with RTI, so it must not be 0xFF (0xD1FF would wrap to 0xD100)

static uint16_t hex16(const char *s) { return (uint16_t)strtoul(s, nullptr, 16); }

// A header line: a tag (capital letters, digits, _) then a space or the end of the line, which ends
// in CR LF, with no control bytes. A type R dump may follow the header without an 0xFF 0xFF.
static bool header_line(const uint8_t *d, size_t len)
{
    size_t i = 0;
    while (i < len && ((d[i] >= 'A' && d[i] <= 'Z') || (d[i] >= '0' && d[i] <= '9') || d[i] == '_'))
        i++;
    if (!i || i >= len || (d[i] != ' ' && d[i] != '\r'))
        return false;
    for (; i < len && i < 256; i++) {
        if (d[i] == '\r')
            return i + 1 < len && d[i + 1] == '\n';
        if (d[i] < 0x20)
            return false;
    }
    return false;
}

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
        if (inf.type == 'R' && !header_line(data + at, len - at))
            break; // the dump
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
        else if (!strcmp(line, "COVOX"))
            inf.covox = hex16(val) == 0xd600; // the only address there is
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
        inf.fastplay = inf.type == 'S' ? 78 : inf.ntsc ? 262 : 312;
    lines = inf.ntsc ? 262 : 312;
    clock = inf.ntsc ? 1789772 : 1773447;
    rate = clock / POKEY_CYCLES;
    frame_cycles = inf.fastplay * LINE_CYCLES;

    if (inf.type == 'R') { // the registers dump, maybe after an 0xFF 0xFF
        r_bytes = inf.stereo ? 18 : 9;
        if (len - at >= 2 && data[at] == 0xff && data[at + 1] == 0xff && (len - at) % r_bytes == 2)
            at += 2;
        bin = data + at;
        r_frames = (uint32_t)((len - at) / r_bytes);
        if (!r_frames) {
            snprintf(error, sizeof error, "no registers dump");
            return false;
        }
        inf.songs = 1;
        if (inf.time[0] <= 0)
            inf.time[0] = (float)((double)r_frames * frame_cycles / clock);
        return true;
    }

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
    if ((inf.type == 'D' || inf.type == 'S') && inf.init)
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
    if (inf.type == 'R') {
        chip[0].reset();
        chip[1].reset();
        for (int ch = 0; ch < 2; ch++)
            dc_in[ch] = dc_out[ch] = 0;
        sides = inf.stereo ? 2 : 1;
        rendered = next_frame = 0;
        r_frame = 0;
        error[0] = 0;
        return ok = true;
    }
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
    p = inf.type == 'D' || inf.type == 'S' ? 0x30 : 0x34; // D, S: interrupts allowed from the start
    sides = inf.stereo || inf.covox ? 2 : 1;
    covox[0] = covox[1] = covox[2] = covox[3] = 0x80;
    speaker = true;
    rendered = next_frame = 0;
    jump(0);
    in_routine = in_vbi = untimed = false;
    ok = true;
    error[0] = 0;
    if (inf.type == 'D' || inf.type == 'S') { // INIT is the main program, run in render()
        call(inf.init, (uint8_t)song, 0, 0);
        next_frame = 0; // the first PLAYER call before INIT's first instruction, as many players expect
        return ok;
    }
    if (inf.type == 'B') {
        call(inf.init, (uint8_t)song, 0, 0);
        ok = run_untimed(10000000);
    } else { // C: the CMC player
        call(inf.player + 3, 0x70, inf.music & 0xff, inf.music >> 8);
        ok = run_untimed(10000000);
        call(inf.player + 3, 0x00, (uint8_t)song, 0);
        ok = ok && run_untimed(10000000);
    }
    jump(0);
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
        advance(c);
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

// ANTIC's memory refresh: 9 cycles of every scan line, at 25, 29, ... 57
static inline bool refresh_slot(uint32_t pos) { return pos >= 25 && pos <= 57 && !((pos - 25) & 3); }

SAP_HOT void player::advance(int c)
{
    uint32_t pos = linepos;
    while (c-- > 0) {
        cycle++;
        if (++pos == LINE_CYCLES)
            pos = 0;
        while (refresh_slot(pos)) {
            cycle++;
            pos++;
        }
    }
    linepos = pos;
}

static inline bool before(uint32_t a, uint32_t b) { return (int32_t)(a - b) < 0; }

SAP_HOT void player::render_calls(uint32_t target)
{
    uint16_t play = inf.type == 'B' ? inf.player : inf.player + 6;
    while (ok && before(cycle, target)) {
        if (!in_routine) {
            if (!before(cycle, next_frame)) {
                call(play, 0, 0, 0);
                next_frame += frame_cycles;
            } else {
                jump(before(next_frame, target) ? next_frame : target);
                continue;
            }
        }
        int c = step();
        if (!c) {
            ok = in_routine = false;
            break;
        }
        advance(c);
        if (pc == RETURN_PC)
            in_routine = false;
        else if (cycle - routine_start > 50 * frame_cycles) {
            snprintf(error, sizeof error, "player never returns");
            ok = in_routine = false;
        }
    }
}

// An interrupt: the return address and flags on the stack, as the 6502 does it; for the frame's
// PLAYER call (D) also A, X and Y, as the Atari's VBI handler does, and a return to RETURN_PC,
// where render_main() puts them all back.
SAP_HOT void player::interrupt(uint16_t to, bool save_regs)
{
    push(pc >> 8);
    push(pc & 0xff);
    push((p & ~0x10) | 0x20);
    if (save_regs) {
        push(a);
        push(x);
        push(y);
        push((RETURN_PC - 1) >> 8);
        push((RETURN_PC - 1) & 0xff);
    }
    p |= 4;
    pc = to;
}

SAP_HOT void player::render_main(uint32_t target)
{
    int chips = sides;
    while (ok && before(cycle, target)) {
        if (!before(cycle, next_frame)) {
            next_frame += frame_cycles;
            if (inf.type == 'S') {
                if (!--ram[0x45])
                    ram[0xb07b]++;
            } else if (inf.player && !in_vbi) {
                interrupt(inf.player, true);
                in_vbi = true;
            }
        }
        bool irqs = !(p & 4) && (chip[0].irqen | chip[1].irqen);
        uint32_t due = cycle + 0x40000000; // the next timer interrupt
        if (irqs) {
            due = chip[0].next_irq();
            if (chips > 1 && before(chip[1].next_irq(), due))
                due = chip[1].next_irq();
            if (!before(cycle, due))
                for (int n = 0; n < chips; n++)
                    chip[n].run(cycle); // a timer has fired: bring the chips up to now
            if (chip[0].irq | chip[1].irq) {
                interrupt((uint16_t)(ram[0xfffe] | ram[0xffff] << 8), false);
                advance(7);
                continue;
            }
        }
        if (pc == RETURN_PC) { // INIT has returned: the CPU waits for the next interrupt
            uint32_t to = before(next_frame, target) ? next_frame : target;
            if (irqs && before(due, to))
                to = due + 1; // just past the timer's underflow, so run() sees it
            jump(before(cycle, to) ? to : cycle + 1);
            continue;
        }
        int c = step();
        if (!c) {
            ok = false;
            break;
        }
        advance(c);
        if (pc == RETURN_PC && in_vbi) { // PLAYER returned: back to the main program
            y = pull();
            x = pull();
            a = pull();
            p = (uint8_t)((pull() & ~0x10) | 0x20);
            uint8_t lo = pull();
            pc = (uint16_t)(lo | pull() << 8);
            in_vbi = false;
        }
    }
}

// R: each frame's registers written at its start; after the last frame the channels go silent.
void player::render_regs(uint32_t target)
{
    while (before(next_frame, target)) {
        for (int n = 0; n < sides; n++)
            for (int reg = 0; reg < 9; reg++) {
                uint8_t v = 0; // past the end: AUDF, AUDC and AUDCTL 0
                if (r_frame < r_frames)
                    v = bin[r_frame * r_bytes + n * 9 + reg];
                chip[n].write(next_frame, reg, v);
            }
        if (r_frame <= r_frames)
            r_frame++;
        next_frame += frame_cycles;
    }
}

void player::render()
{
    chip[0].count = chip[1].count = 0;
    uint32_t target = rendered + FRAMES * POKEY_CYCLES;
    if (inf.type == 'D' || inf.type == 'S')
        render_main(target);
    else if (inf.type == 'R')
        render_regs(target);
    else
        render_calls(target);
    int chips = sides;
    for (int n = 0; n < chips; n++)
        chip[n].run(target);
    rendered = target;
    const float k = POKEY_SCALE / POKEY_CYCLES / 8;
    for (int i = 0; i < FRAMES; i++)
        for (int ch = 0; ch < 2; ch++) {
            pokey &c = chip[sides == 2 ? ch : 0];
            float v = i < c.count ? c.buf[i] * k : 0;
            // DC blocker (about 18 Hz): POKEY outputs only positive levels
            dc_out[ch] = v - dc_in[ch] + 0.998f * dc_out[ch];
            dc_in[ch] = v;
            out[2 * i + ch] = dc_out[ch];
        }
}

// The Atari's memory map: RAM everywhere except the chips at 0xD000-0xD7FF.
SAP_HOT uint8_t player::rd(uint16_t addr)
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
        if (reg == 0x0e) { // IRQST: pending timer interrupts read as 0
            if (!untimed)
                c.run(op_cycle);
            return (uint8_t)~c.irq;
        }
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

SAP_HOT void player::wr(uint16_t addr, uint8_t v)
{
    if ((addr & 0xf800) != 0xd000) {
        ram[addr] = v;
        return;
    }
    uint32_t t = untimed ? 0 : op_cycle;
    if ((addr & 0xff00) == 0xd200) {
        if (pokey_write && (addr & 0x0f) < 9)
            pokey_write(pokey_ctx, t, inf.stereo && addr & 0x10 ? 1 : 0, addr & 0x0f, v);
        if (inf.stereo)
            chip[addr & 0x10 ? 1 : 0].write(t, addr, v);
        else
            for (int n = 0; n < sides; n++) // with COVOX the one POKEY plays on both sides
                chip[n].write(t, addr, v);
    } else if ((addr & 0xff1f) == 0xd01f) { // CONSOL: bit 3 is the console speaker
        speaker = v & 8;
        update_extra();
    } else if ((addr & 0xff00) == 0xd600 && inf.covox) {
        covox[addr & 3] = v;
        update_extra();
    } else if ((addr & 0xff0f) == 0xd40a && !untimed) { // WSYNC: wait for horizontal blank (cycle 104)
        uint32_t pos = linepos;
        cycle += pos < 104 ? 104 - pos : LINE_CYCLES + 104 - pos;
        linepos = 104;
    }
}

// COVOX and the console speaker, in the POKEY's output units (one volume step = 8): a COVOX side
// (two DACs) swings as far as a channel at volume 32, the speaker as one at volume 8.
void player::update_extra()
{
    uint32_t t = untimed ? 0 : op_cycle;
    int spk = speaker ? 64 : 0;
    if (sides == 1) {
        chip[0].set_extra(t, spk);
        return;
    }
    chip[0].set_extra(t, (covox[0] + covox[3]) / 2 + spk);
    chip[1].set_extra(t, (covox[1] + covox[2]) / 2 + spk);
}

inline void nz(uint8_t &p, uint8_t v) { p = (uint8_t)((p & ~0x82) | (v & 0x80) | (v ? 0 : 2)); }

SAP_HOT void player::adc(uint8_t m)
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

SAP_HOT void player::sbc(uint8_t m)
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

SAP_HOT int player::step()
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
    case 0x00: // BRK: an interrupt through 0xFFFE with the B flag set, returning past its padding byte
        pc++;
        push(pc >> 8);
        push(pc & 0xff);
        push(p | 0x30);
        p |= 4;
        pc = (uint16_t)(ram[0xfffe] | ram[0xffff] << 8);
        return 7;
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
    // The NMOS 6502's stable undocumented opcodes (aaabbb11), which some players use:
    // SLO RLA SRE RRA SAX LAX DCP ISC, and with an immediate ANC ALR ARR LXA AXS SBC.
    if ((op & 3) == 3) {
        int fn = op >> 5, mode = op >> 2 & 7;
        if (mode == 2) { // immediate
            uint8_t v = ram[pc++];
            switch (fn) {
            case 0: case 1: // ANC: AND, then C = N
                nz(p, a &= v);
                p = (uint8_t)((p & ~1) | a >> 7);
                return 2;
            case 2: // ALR: AND, LSR
                a &= v;
                p = (uint8_t)((p & ~1) | (a & 1));
                nz(p, a >>= 1);
                return 2;
            case 3: { // ARR: AND, ROR; C = bit 6, V = bit 6 ^ bit 5
                a &= v;
                a = (uint8_t)(a >> 1 | (p & 1) << 7);
                nz(p, a);
                p = (uint8_t)((p & ~0x41) | (a >> 6 & 1) | ((a >> 6 ^ a >> 5) & 1) << 6);
                return 2;
            }
            case 4: // ANE: unstable on the real chip
                break;
            case 5: // LXA: A = X = immediate (what most chips do)
                nz(p, a = x = v);
                return 2;
            case 6: { // AXS: X = (A AND X) - immediate
                uint8_t ax = a & x;
                p = (uint8_t)((p & ~1) | (ax >= v ? 1 : 0));
                nz(p, x = (uint8_t)(ax - v));
                return 2;
            }
            default: // 0xEB: SBC #
                sbc(v);
                return 2;
            }
        } else {
            bool lax = fn == 5, sax = fn == 4;
            switch (mode) {
            case 0: { // (zp,X)
                uint8_t z = (uint8_t)(ram[pc++] + x);
                ad = (uint16_t)(ram[z] | ram[(uint8_t)(z + 1)] << 8);
                c = lax || sax ? 6 : 8;
                break;
            }
            case 1:
                ZP();
                c = lax || sax ? 3 : 5;
                break;
            case 3:
                ABS();
                c = lax || sax ? 4 : 6;
                break;
            case 4: { // (zp),Y
                if (sax) // SHA: unstable
                    goto bad;
                uint8_t z = ram[pc++];
                uint16_t b = (uint16_t)(ram[z] | ram[(uint8_t)(z + 1)] << 8);
                ad = (uint16_t)(b + y);
                c = lax ? 5 + ((b ^ ad) & 0x100 ? 1 : 0) : 8;
                break;
            }
            case 5: // zp,X (zp,Y for SAX and LAX)
                if (lax || sax)
                    ZPY();
                else
                    ZPX();
                c = lax || sax ? 4 : 6;
                break;
            case 6:
                if (sax) // SHS: unstable
                    goto bad;
                c = lax ? 4 : 7;
                IDX(y, lax);
                break;
            default: // abs,X (abs,Y for LAX)
                if (sax) // SHA: unstable
                    goto bad;
                c = lax ? 4 : 7;
                if (lax)
                    IDX(y, true);
                else
                    IDX(x, false);
                break;
            }
            if (sax) {
                wr(ad, a & x);
                return c;
            }
            if (lax) {
                nz(p, a = x = rd(ad));
                return c;
            }
            uint8_t m = rd(ad), cin = p & 1;
            switch (fn) {
            case 0: // SLO: ASL, ORA
                p = (uint8_t)((p & ~1) | m >> 7);
                m = (uint8_t)(m << 1);
                wr(ad, m);
                nz(p, a |= m);
                break;
            case 1: // RLA: ROL, AND
                p = (uint8_t)((p & ~1) | m >> 7);
                m = (uint8_t)(m << 1 | cin);
                wr(ad, m);
                nz(p, a &= m);
                break;
            case 2: // SRE: LSR, EOR
                p = (uint8_t)((p & ~1) | (m & 1));
                m >>= 1;
                wr(ad, m);
                nz(p, a ^= m);
                break;
            case 3: // RRA: ROR, ADC
                p = (uint8_t)((p & ~1) | (m & 1));
                m = (uint8_t)(m >> 1 | cin << 7);
                wr(ad, m);
                adc(m);
                break;
            case 6: // DCP: DEC, CMP
                wr(ad, --m);
                cmp(a, m);
                break;
            default: // ISC: INC, SBC
                wr(ad, ++m);
                sbc(m);
                break;
            }
            return c;
        }
    }
bad:
    snprintf(error, sizeof error, "6502 opcode %02X at %04X", op, (uint16_t)(pc - 1));
    return 0;
}

} // namespace sap

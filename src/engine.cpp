// The VGM engine: see engine.h.
#include "engine.h"
#include <cstdio>
#include <cstring>
#include <new>

namespace vgm {

bool header::read(const uint8_t *vgm, size_t size)
{
    memset(this, 0, sizeof *this);
    if (size < 0x40 || memcmp(vgm, "Vgm ", 4))
        return false;
    version = u32(vgm + 8);
    data_at = version >= 0x150 && u32(vgm + 0x34) ? 0x34 + u32(vgm + 0x34) : 0x40;
    if (data_at > size)
        return false;
    loop_at = u32(vgm + 0x1c) ? 0x1c + u32(vgm + 0x1c) : 0;
    auto field = [&](uint32_t at) { return at + 4 <= data_at ? u32(vgm + at) : 0; };
    sn76489 = field(0x0c) & 0x3fffffff;
    sn_feedback = 0x0009, sn_width = 16;
    if (version >= 0x110) {
        if (field(0x28) & 0xffff)
            sn_feedback = field(0x28) & 0xffff;
        if (0x2a < data_at && vgm[0x2a])
            sn_width = vgm[0x2a];
        ym2612 = field(0x2c) & 0x3fffffff;
        ym2151 = field(0x30) & 0x3fffffff;
    } else { // before 1.10 the YM2413 clock was used for the YM2612 and YM2151 too: assume a YM2612
        ym2612 = field(0x10) & 0x3fffffff;
    }
    segapcm = field(0x38) & 0x3fffffff;
    segapcm_intf = field(0x3c);
    ym2203 = field(0x44) & 0x3fffffff;
    ym2610 = field(0x4c) & 0x3fffffff;
    ym2610_b = field(0x4c) >> 31;
    return true;
}

const char *header::chips(char *text, size_t len) const
{
    text[0] = 0;
    const struct { uint32_t clock; const char *name; } list[] = {
        { ym2151, "YM2151" }, { ym2612, "YM2612" }, { ym2203, "YM2203" }, { ym2610, "YM2610" },
        { sn76489, "SN76489" }, { segapcm, "SegaPCM" },
    };
    for (auto &c : list)
        if (c.clock) {
            size_t n = strlen(text);
            snprintf(text + n, len - n, "%s%s", n ? " + " : "", c.name);
        }
    return text;
}

void opm_part::generate_channels(int32_t *out, uint32_t chanmask)
{
    output_data o;
    m_fm.clock(chanmask);
    m_fm.output(o.clear(), 0, 32767, chanmask);
    out[0] = o.data[0];
    out[1] = o.data[1];
}

// As ym2612::generate, for some of the channels and without the final scaling.
void opn2_part::generate_channels(int32_t *out, uint32_t chanmask)
{
    m_fm.clock(chanmask);
    output_data temp;
    int32_t l = 0, r = 0;
    int const last_fm_channel = m_dac_enable ? 5 : 6;
    for (int chan = 0; chan < last_fm_channel; chan++)
        if (chanmask & (1u << chan)) {
            m_fm.output(temp.clear(), 5, 256, 1 << chan);
            l += dac_discontinuity(temp.data[0]);
            r += dac_discontinuity(temp.data[1]);
        }
    if (m_dac_enable && (chanmask & 0x20)) {
        int32_t dacval = dac_discontinuity(int16_t(m_dac_data << 7) >> 7);
        l += m_fm.regs().ch_output_0(0x102) ? dacval : dac_discontinuity(0);
        r += m_fm.regs().ch_output_1(0x102) ? dacval : dac_discontinuity(0);
    }
    out[0] = l;
    out[1] = r;
}

void opn_part::generate_channels(int32_t *out, uint32_t chanmask)
{
    fm_engine::output_data o;
    m_fm.clock(chanmask);
    m_fm.output(o.clear(), 0, 32767, chanmask); // OPN: 14 bits, no clipping per channel
    out[0] = out[1] = o.data[0];                // mono
}

int32_t opn_part::ssg_tick()
{
    ymfm::ssg_engine::output_data o;
    m_ssg.clock();
    m_ssg.output(o);
    return o.data[0] + o.data[1] + o.data[2];
}

bool rom_map::add(uint32_t start, uint32_t len, const uint8_t *data)
{
    if (count == sizeof pieces / sizeof pieces[0])
        return false;
    pieces[count++] = { start, len, data };
    return true;
}

void opnb_part::generate_channels(int32_t *out, uint32_t chanmask, bool adpcm)
{
    fm_engine::output_data o;
    uint32_t env_counter = m_fm.clock(chanmask);
    if (adpcm) { // as ym2610::clock_fm_and_adpcm
        if (ymfm::bitfield(env_counter, 0, 2) == 0)
            m_adpcm_a.clock(0x3f);
        m_adpcm_b.clock();
    }
    m_fm.output(o.clear(), 1, 32767, chanmask); // OPNB: 13 bits, no clipping per channel
    if (adpcm) {
        m_adpcm_a.output(o, 0x3f);
        m_adpcm_b.output(o, 1);
    }
    out[0] = o.data[0];
    out[1] = o.data[1];
}

int32_t opnb_part::ssg_tick()
{
    ymfm::ssg_engine::output_data o;
    m_ssg.clock();
    m_ssg.output(o);
    return (o.data[0] + o.data[1] + o.data[2]) * 2 / 3; // as ymfm mixes the YM2610's SSG
}

bool part::start(const uint8_t *data, size_t len, int loop_count, int idx, int cnt)
{
    vgm = data, size = len, loops = loop_count, index = idx, count = cnt;
    playing = ok = false;
    bank = bank_copy = nullptr;
    bank_size = bank_pos = 0;
    if (!hd.read(vgm, size))
        return false;
    if (hd.ym2151) {
        fm = FM_OPM;
        opm.reset();
        rate = opm.sample_rate(hd.ym2151);
        fm_mask = count == 1 ? 0xff : index == 0 ? 0x0f : 0xf0;
    } else if (hd.ym2612) {
        fm = FM_OPN2;
        opn2.reset();
        rate = opn2.sample_rate(hd.ym2612);
        fm_mask = count == 1 ? 0x3f : index == 0 ? 0x07 : 0x38;
    } else if (hd.ym2203) {
        fm = FM_OPN;
        opn.reset();
        rate = hd.ym2203 / 72; // the prescaler is 6 after a reset and in every tune so far
        fm_mask = count == 1 ? 0x07 : index == 0 ? 0x03 : 0x04;
    } else if (hd.ym2610) {
        fm = FM_OPNB;
        bool b = hd.ym2610_b; // the YM2610B has all six FM channels, the YM2610 only 2, 3, 5 and 6
        opnb.~opnb_part();
        new (&opnb) opnb_part(h, b ? 0x3f : 0x36);
        opnb.reset();
        rate = hd.ym2610 / 144;
        fm_mask = count == 1 ? (b ? 0x3f : 0x36) : index == 0 ? (b ? 0x07 : 0x06) : (b ? 0x38 : 0x30);
    } else {
        fm = FM_NONE;
        rate = 44100;
        fm_mask = 0;
    }
    extras = index == count - 1;
    if (fm == FM_NONE && !hd.sn76489 && !hd.segapcm)
        return false;
    psg.reset(hd.sn76489 ? hd.sn76489 : 3579545, rate, hd.sn_feedback, hd.sn_width);
    pcm.alloc = alloc;
    pcm.reset(hd.segapcm_intf);
    pcm_step = (uint32_t)(((uint64_t)(hd.segapcm / 128) << 16) / rate);
    pcm_pos = 0x10000 - pcm_step; // the first output sample fetches the first SegaPCM sample
    pcm_prev[0] = pcm_prev[1] = pcm_cur[0] = pcm_cur[1] = 0;
    uint32_t ssg_rate = fm == FM_OPN ? hd.ym2203 / 16 : fm == FM_OPNB ? hd.ym2610 / 32 : 0;
    ssg_step = (uint32_t)(((uint64_t)ssg_rate << 16) / rate);
    ssg_scale = fm == FM_OPNB ? NEO_SSG_SCALE : SSG_SCALE;
    h.adpcm_a.clear();
    h.adpcm_b.clear();
    ssg_pos = 0;
    ssg_in = ssg_out = 0;
    p = hd.data_at;
    wait = frac = 0;
    ok = true;
    playing = step();
    return true;
}

void part::stop()
{
    pcm.reset(0); // frees the SegaPCM ROM
    free(bank_copy);
    bank = bank_copy = nullptr;
    playing = false;
}

void part::render()
{
    for (int i = 0; i < FRAMES; i++) {
        int32_t *o = fm_out + 2 * i;
        float *e = extra + 2 * i;
        o[0] = o[1] = 0;
        e[0] = e[1] = 0;
        if (!playing)
            continue;
        if (fm == FM_OPM)
            opm.generate_channels(o, fm_mask);
        else if (fm == FM_OPN2)
            opn2.generate_channels(o, fm_mask);
        else if (fm == FM_OPN)
            opn.generate_channels(o, fm_mask);
        else if (fm == FM_OPNB)
            opnb.generate_channels(o, fm_mask, extras);
        if (extras) {
            if (hd.segapcm) { // linear interpolation between the chip's own samples
                for (pcm_pos += pcm_step; pcm_pos >= 0x10000; pcm_pos -= 0x10000) {
                    pcm_prev[0] = pcm_cur[0], pcm_prev[1] = pcm_cur[1];
                    pcm_cur[0] = pcm_cur[1] = 0;
                    pcm.sample(pcm_cur[0], pcm_cur[1]);
                }
                for (int s = 0; s < 2; s++)
                    e[s] += (pcm_prev[s] + (int32_t)((int64_t)(pcm_cur[s] - pcm_prev[s]) * pcm_pos >> 16)) * PCM_SCALE;
            }
            if (ssg_step) { // the SSG's steps in this sample, averaged, then the DC taken off
                ssg_pos += ssg_step;
                uint32_t n = ssg_pos >> 16;
                ssg_pos &= 0xffff;
                int32_t sum = 0;
                for (uint32_t t = 0; t < n; t++)
                    sum += fm == FM_OPN ? opn.ssg_tick() : opnb.ssg_tick();
                float x = n ? (float)sum / n : ssg_in;
                ssg_out = x - ssg_in + 0.9995f * ssg_out;
                ssg_in = x;
                e[0] += ssg_out * ssg_scale;
                e[1] += ssg_out * ssg_scale;
            }
            if (hd.sn76489) {
                int32_t l = 0, r = 0;
                psg.sample(l, r);
                e[0] += l * PSG_SCALE;
                e[1] += r * PSG_SCALE;
            }
        }
        // one output sample is 44100 / rate VGM ticks
        for (frac += 44100; playing && frac >= rate; frac -= rate) {
            wait--;
            playing = step();
        }
    }
}

void part::data_block()
{
    uint8_t type = vgm[p + 2];
    uint32_t len = u32(vgm + p + 3) & 0x7fffffff;
    const uint8_t *d = vgm + p + 7;
    if (p + 7 + len > size)
        len = 0;
    if (type == 0x00 && fm == FM_OPN2 && extras) { // YM2612 PCM data
        if (!bank) {
            bank = d, bank_size = len;
        } else { // add to the end of the bank
            uint8_t *both = (uint8_t *)alloc(bank_size + len);
            if (both) {
                memcpy(both, bank, bank_size);
                memcpy(both + bank_size, d, len);
                free(bank_copy);
                bank = bank_copy = both;
                bank_size += len;
            } else {
                printf("YM2612: no room for more PCM data\n");
            }
        }
    } else if ((type == 0x82 || type == 0x83) && extras && fm == FM_OPNB && len > 8) { // ADPCM-A / -B ROM
        if (!(type == 0x82 ? h.adpcm_a : h.adpcm_b).add(u32(d + 4), len - 8, d + 8))
            printf("YM2610: too many ROM pieces\n");
    } else if (type == 0x80 && extras && hd.segapcm) {
        if (!pcm.load_block(d, len))
            printf("SegaPCM: no room for the sample ROM\n");
    }
    p += 7 + len;
}

// Runs commands until the next wait. Returns false at the end of the tune (or on an error).
bool part::step()
{
    while (!wait) {
        if (p >= size)
            return false;
        uint8_t c = vgm[p];
        switch (c) {
        case 0x50: // SN76489
            if (extras)
                psg.write(vgm[p + 1]);
            p += 2;
            continue;
        case 0x52: // YM2612 port 0
            opn2.write(0, vgm[p + 1]);
            opn2.write(1, vgm[p + 2]);
            p += 3;
            continue;
        case 0x53: // YM2612 port 1
            opn2.write(2, vgm[p + 1]);
            opn2.write(3, vgm[p + 2]);
            p += 3;
            continue;
        case 0x55: // YM2203
            opn.write(0, vgm[p + 1]);
            opn.write(1, vgm[p + 2]);
            p += 3;
            continue;
        case 0x58: // YM2610 port 0
            opnb.write(0, vgm[p + 1]);
            opnb.write(1, vgm[p + 2]);
            p += 3;
            continue;
        case 0x59: // YM2610 port 1
            opnb.write(2, vgm[p + 1]);
            opnb.write(3, vgm[p + 2]);
            p += 3;
            continue;
        case 0x54: // YM2151
            opm.write_address(vgm[p + 1]);
            opm.write_data(vgm[p + 2]);
            p += 3;
            continue;
        case 0x61:
            wait = vgm[p + 1] | vgm[p + 2] << 8;
            p += 3;
            continue;
        case 0x62:
            wait = 735, p++;
            continue;
        case 0x63:
            wait = 882, p++;
            continue;
        case 0x66: // end of data
            if (!hd.loop_at || loops-- <= 0)
                return false;
            p = hd.loop_at;
            continue;
        case 0x67:
            data_block();
            continue;
        case 0xc0: // SegaPCM
            if (extras)
                pcm.write(vgm[p + 1] | vgm[p + 2] << 8, vgm[p + 3]);
            p += 4;
            continue;
        case 0xe0: // seek in the YM2612 PCM data
            bank_pos = u32(vgm + p + 1);
            p += 5;
            continue;
        }
        if ((c & 0xf0) == 0x70) {
            wait = (c & 15) + 1, p++;
        } else if ((c & 0xf0) == 0x80) { // YM2612 DAC byte from the PCM data, then wait n
            if (fm == FM_OPN2 && bank_pos < bank_size) {
                opn2.write(0, 0x2a);
                opn2.write(1, bank[bank_pos]);
            }
            bank_pos++;
            wait = c & 15, p++;
        } else if (c == 0x4f || (c >= 0x30 && c <= 0x3f)) { // GG stereo, second SN76489, ...: skipped
            p += 2;
        } else if ((c >= 0x40 && c <= 0x5f) || (c >= 0xa0 && c <= 0xbf)) {
            p += 3;
        } else if (c >= 0x90 && c <= 0x95) { // DAC stream control: not used by any tune so far
            static const uint8_t len[] = { 5, 5, 6, 11, 2, 5 };
            p += len[c - 0x90];
        } else if (c >= 0xc1 && c <= 0xdf) {
            p += 4;
        } else if (c >= 0xe1) {
            p += 5;
        } else {
            printf("Unknown VGM command %02x at %lx\n", c, (unsigned long)p);
            ok = false;
            return false;
        }
    }
    return true;
}

void mix(part *const *parts, int count, int i, float out[2])
{
    int32_t fm[2] = { 0, 0 };
    float ex[2] = { 0, 0 };
    for (int n = 0; n < count; n++)
        for (int s = 0; s < 2; s++) {
            fm[s] += parts[n]->fm_out[2 * i + s];
            ex[s] += parts[n]->extra[2 * i + s];
        }
    if (parts[0]->fm == FM_OPM || parts[0]->fm == FM_OPN) {
        ymfm::ym2151::output_data o;
        o.data[0] = fm[0], o.data[1] = fm[1];
        o.roundtrip_fp(); // the DAC's 10.3 floating point (YM3012; the YM2203 has it built in)
        fm[0] = o.data[0], fm[1] = o.data[1];
    } else if (parts[0]->fm == FM_OPNB) { // as ym2610: FM and ADPCM added, then clamped
        for (int s = 0; s < 2; s++)
            fm[s] = fm[s] > 32767 ? 32767 : fm[s] < -32768 ? -32768 : fm[s];
    } else if (parts[0]->fm == FM_OPN2) { // as ym2612::generate: the average of six channels
        for (int s = 0; s < 2; s++)
            fm[s] = (fm[s] * 128) * 64 / (6 * 65);
    }
    out[0] = fm[0] + ex[0];
    out[1] = fm[1] + ex[1];
}

} // namespace vgm

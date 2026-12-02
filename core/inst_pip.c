/* h1 - PIPPA: nine soft, calm keyboards for winding down, paired with Pippa, a gentle black Labradoodle.
 *
 *   FELT      a felt-dampened upright piano
 *   TINES     a mellow electric piano, its tremolo on WARMTH
 *   MUSICBOX  a wind-up music box, an octave up, its teeth paired for shimmer
 *   VIBES     a vibraphone with a slow motor tremolo
 *   LYRE      a soft plucked harp
 *   CLOUD     a warm, slow-blooming pad
 *   HUM       a hummed "ooh" choir
 *   FLUTE     a breathy wooden flute
 *   MARIMBA   a rosewood bar over its resonator tube, struck with a yarn mallet
 *
 *   K1 TONE    dark and soft to bright and clear                  her singing mouth & curl fluff
 *   K2 WARMTH  chorus, tremolo, detune and body                   (the picture is calm whatever it is)
 *   K3 DECAY   how long a note rings or holds
 *   K4 TOUCH   how soft or crisp a note begins (a pad's bloom, a mallet, a pluck, a breath)
 */
#include "internal.h"
#include "dsp.h"

enum { PA_FELT, PA_TINES, PA_BOX, PA_VIBES, PA_LYRE, PA_CLOUD, PA_HUM, PA_FLUTE, PA_MARIMBA };

/* a voice's state, by slot:
 *   s[0..1] filter A    s[2..3] filter B    s[4] loudness, dying away    s[5] brightness, dying away
 *   s[6] the strike/breath burst    s[7] the attack ramp    s[8] noise low-pass    s[9..10] filter C
 *   (MARIMBA: s[9] the tube's ring, dying away, s[10] how much of it has filled the tube)
 *   ph[0..4] oscillators    ph[5] a slow wobble (tremolo, vibrato, breathing)    u[0] noise */

/* a multiplier per control block that takes a level down by e in tau seconds */
static inline f32 dec_k(f32 tau, const Blk *b) { return 1.0f - onepole_k(tau, b->sr * (1.0f / (f32)CTRL)); }
/* where the note sits: -1.5 low .. +1.5 high (high notes ring shorter) */
static inline f32 reg_of(f32 pitch) { return clampf((pitch - 60.0f) * (1.0f / 24.0f), -1.5f, 1.5f); }
/* a partial that would fold back over the top fades out instead */
static inline f32 gate_of(f32 dt) { return dt < 0.42f ? sat((0.44f - dt) * 16.0f) : 0.0f; }
static inline H1_HOT f32 wrap1(f32 p) { return p >= 1.0f ? p - 1.0f : p; }

static SMALL void pip_block(const Blk *b) { (void)b; }

static SMALL void pip_note(Voice *v, const Blk *b)
{
    int i;
    if (!v->u[0])
        v->u[0] = 0x51A00001u + v->idx * 104729u;
    if (v->env < 0.001f) {                       /* a silent voice starts clean; a sounding one keeps its phases */
        for (i = 0; i < 4; i++)
            v->s[i] = 0.0f;
        v->s[8] = v->s[9] = v->s[10] = 0.0f;
        v->s[7] = 0.0f;
        v->ph[0] = 0.0f;
        v->ph[1] = v->r1;                        /* (detuned partners start apart: no phasey swell at the start) */
        v->ph[2] = v->r2;
        v->ph[3] = 0.0f;
        v->ph[4] = 0.5f * v->r1;
        v->ph[5] = b->algo == PA_CLOUD ? v->r2 : 0.0f;
    }
    if (b->algo <= PA_LYRE || b->algo == PA_MARIMBA)
        v->s[7] = 0.0f;                          /* struck and plucked: every note its own soft start */
    if (b->algo == PA_MARIMBA)
        v->s[9] = 1.0f;                          /* MARIMBA: the tube struck again (s[10], how full it is, goes on) */
    v->s[4] = 1.0f;
    v->s[5] = 1.0f;
    v->s[6] = 1.0f;
}

/* FELT: a soft upright, its hammers wrapped in felt. Two strings a little apart, a touch of the 2nd and
 * 3rd partials that fade first, and a low-pass that follows the note and closes as it rings. */
static SNUG void felt_render(Voice *v, const Blk *b, f32 *out, int n)
{
    f32 tone = b->k[0], warm = b->k[1], dec = b->k[2], touch = b->k[3];
    f32 pitch = v->pitch + b->bend, f = mtof(pitch), reg = reg_of(pitch);
    f32 dt = minf(f * b->isr, 0.42f), dt1, dt2 = dt * 2.0004f, dt3 = dt * 3.0018f, dth;
    f32 g2 = gate_of(dt2), g3 = gate_of(dt3);
    f32 amp0 = v->s[4], amp1 = amp0 * dec_k(0.72f * exp2fx(dec * 3.4f - reg * 0.65f), b);
    f32 br0 = v->s[5], br1 = br0 * dec_k((0.13f + 0.34f * tone) * exp2fx(-reg * 0.55f), b);
    f32 damp = (amp1 - amp0) / (f32)n, dbr = (br1 - br0) / (f32)n;
    f32 hi_taper = sat((92.0f - pitch) * (1.0f / 40.0f));
    f32 fm_idx = (0.10f + 0.30f * tone) * VEL_FM(v) * (0.35f + 0.65f * hi_taper);
    f32 u_mix = 0.22f + 0.68f * warm, body_w = 0.24f + 0.16f * warm, harm3_w = 0.08f + 0.10f * tone;
    f32 br_floor = 0.10f + 0.14f * tone, h_amt = (0.03f + 0.20f * touch) * VEL_FM(v);
    f32 h_dec = 1.0f - onepole_k(0.0045f + 0.003f * (1.0f - touch), b->sr);
    f32 h_env = v->s[6], att = v->s[7], hlp = v->s[8], amp = amp0, br = br0;
    f32 ph0 = v->ph[0], ph1 = v->ph[1], ph2 = v->ph[2], ph3 = v->ph[3], ph4 = v->ph[4];
    uint32_t rng = v->u[0];
    Svf flp;
    int i;
    {
        f32 det = (0.00035f + 0.0020f * warm * warm) * (1.0f + 0.3f * (v->r2 - 0.5f));
        f32 fc = clampf(f * (1.7f + 6.0f * tone * tone + 4.0f * br0 * (0.35f + 0.65f * tone)), 220.0f, 10000.0f);
        dt1 = dt * (1.0f + det);
        dth = clampf(f * 2.4f, 220.0f, 1700.0f) * b->isr;
        svf_set(&flp, fc, 0.707f, b->isr);
    }
    for (i = 0; i < n; i++) {
        f32 s2 = g2 > 0.0f ? tsin(ph2) : 0.0f, s3 = g3 > 0.0f ? tsin(ph3) : 0.0f;
        f32 br_e = br_floor + (1.0f - br_floor) * br;
        f32 mod = br_e * fm_idx * (0.68f * s2 + 0.32f * s3);
        f32 sa = tsin(ph0 + mod * 0.15f), sb = tsin(ph1 + mod * 0.11f);
        f32 sig = (1.0f - u_mix) * sa + u_mix * (0.54f * sa + 0.46f * sb), lp, bp;
        sig += body_w * (0.35f + 0.65f * br_e) * s2 * g2 + harm3_w * br_e * s3 * g3;
        if (h_env > 0.001f) {
            hlp += (noise_s(&rng) - hlp) * 0.20f;
            sig += h_env * h_amt * (0.62f * tsin(ph4) + 0.38f * hlp);
            h_env *= h_dec;
        }
        SVF_TICK(flp, &v->s[0], sig, lp, bp);
        (void)bp;
        att += (1.0f - att) * 0.045f;
        out[i] = lp * amp * att * 0.88f;
        amp += damp;
        br += dbr;
        ph0 = wrap1(ph0 + dt); ph1 = wrap1(ph1 + dt1); ph2 = wrap1(ph2 + dt2); ph3 = wrap1(ph3 + dt3); ph4 = wrap1(ph4 + dth);
    }
    v->ph[0] = ph0; v->ph[1] = ph1; v->ph[2] = ph2; v->ph[3] = ph3; v->ph[4] = ph4;
    v->s[4] = amp1; v->s[5] = br1; v->s[6] = h_env; v->s[7] = att; v->s[8] = hlp;
    v->u[0] = rng;
}

/* TINES: an electric piano. A sine phase-modulated by its own pitch, the modulation dying fast (the bark),
 * a faint high tine ping at the start, and a slow amplitude tremolo with WARMTH. */
static SNUG void tines_render(Voice *v, const Blk *b, f32 *out, int n)
{
    f32 tone = b->k[0], warm = b->k[1], dec = b->k[2], touch = b->k[3];
    f32 pitch = v->pitch + b->bend, f = mtof(pitch), reg = reg_of(pitch);
    f32 dt = minf(f * b->isr, 0.42f), dt1 = dt * (1.0f + 0.0011f * warm), dt3 = dt * 7.0f, g3 = gate_of(dt3);
    f32 amp0 = v->s[4], amp1 = amp0 * dec_k(0.9f * exp2fx(dec * 2.6f - reg * 0.6f), b);
    f32 ix0 = v->s[5], ix1 = ix0 * dec_k(0.12f + 0.30f * tone, b);
    f32 pg0 = v->s[6], pg1 = pg0 * dec_k(0.05f, b);
    f32 damp = (amp1 - amp0) / (f32)n, dix = (ix1 - ix0) / (f32)n, dpg = (pg1 - pg0) / (f32)n;
    f32 depth = (0.03f + 0.22f * tone) * VEL_FM(v) * sat((96.0f - pitch) * (1.0f / 36.0f));
    f32 ping = (0.03f + 0.09f * touch) * g3;
    f32 tr_d = 0.38f * warm, ph5 = v->ph[5], tr0, tr1, dtr;
    f32 ka = 0.02f + 0.08f * touch, att = v->s[7], amp = amp0, ix = ix0, pg = pg0;
    f32 ph0 = v->ph[0], ph1 = v->ph[1], ph2 = v->ph[2], ph3 = v->ph[3];
    int i;
    tr0 = 1.0f - tr_d * (0.5f + 0.5f * tsin(ph5));
    ph5 = fractf(ph5 + (3.6f + 1.6f * warm) * (f32)n * b->isr);
    tr1 = 1.0f - tr_d * (0.5f + 0.5f * tsin(ph5));
    dtr = (tr1 - tr0) / (f32)n;
    for (i = 0; i < n; i++) {
        f32 m = tsin(ph2) * depth * (0.25f + 0.75f * ix);
        f32 c = (1.0f - 0.35f * warm) * tsin(ph0 + m) + 0.35f * warm * tsin(ph1 + m * 0.8f);
        f32 x = c + (g3 > 0.0f ? ping * pg * tsin(ph3) : 0.0f);
        att += (1.0f - att) * ka;
        out[i] = x * amp * att * tr0 * 0.7f;
        amp += damp; ix += dix; pg += dpg; tr0 += dtr;
        ph0 = wrap1(ph0 + dt); ph1 = wrap1(ph1 + dt1); ph2 = wrap1(ph2 + dt); ph3 = wrap1(ph3 + dt3);
    }
    v->ph[0] = ph0; v->ph[1] = ph1; v->ph[2] = ph2; v->ph[3] = ph3; v->ph[5] = ph5;
    v->s[4] = amp1; v->s[5] = ix1; v->s[6] = pg1; v->s[7] = att;
}

/* MUSICBOX: a comb's tooth, an octave up: the fundamental and two inharmonic partials that fade first, a
 * tiny pluck click, and a second tooth tuned a hair apart for the shimmer of a real cylinder (WARMTH). */
static SNUG void box_render(Voice *v, const Blk *b, f32 *out, int n)
{
    f32 tone = b->k[0], warm = b->k[1], dec = b->k[2], touch = b->k[3];
    f32 pitch = v->pitch + b->bend + 12.0f, f = mtof(pitch), reg = reg_of(pitch);
    f32 dt = minf(f * b->isr, 0.42f), dt1 = dt * (1.0f + 0.0016f * warm), dt2 = dt * 3.01f, dt3 = dt * 5.94f;
    f32 g2 = gate_of(dt2), g3 = gate_of(dt3);
    f32 amp0 = v->s[4], amp1 = amp0 * dec_k(0.55f * exp2fx(dec * 2.6f - reg * 0.5f), b);
    f32 br0 = v->s[5], br1 = br0 * dec_k(0.10f + 0.22f * tone, b);
    f32 damp = (amp1 - amp0) / (f32)n, dbr = (br1 - br0) / (f32)n;
    f32 w2 = 0.30f * (0.4f + 0.6f * tone) * VEL_FM(v) * g2, w3 = 0.13f * tone * VEL_FM(v) * g3, w1 = 0.45f * warm;
    f32 clk = (0.04f + 0.14f * touch), cdec = 1.0f - onepole_k(0.004f, b->sr);
    f32 c_env = v->s[6], hlp = v->s[8], att = v->s[7], amp = amp0, br = br0;
    f32 ph0 = v->ph[0], ph1 = v->ph[1], ph2 = v->ph[2], ph3 = v->ph[3];
    uint32_t rng = v->u[0];
    int i;
    for (i = 0; i < n; i++) {
        f32 x = tsin(ph0) + w1 * tsin(ph1);
        x += br * (w2 * tsin(ph2) + w3 * tsin(ph3));
        if (c_env > 0.001f) {
            f32 nz = noise_s(&rng);
            hlp += (nz - hlp) * 0.35f;
            x += c_env * clk * (nz - hlp);           /* (the click's highs only: a tick, not a thud) */
            c_env *= cdec;
        }
        att += (1.0f - att) * 0.25f;
        out[i] = x * amp * att * 0.7f;
        amp += damp; br += dbr;
        ph0 = wrap1(ph0 + dt); ph1 = wrap1(ph1 + dt1); ph2 = wrap1(ph2 + dt2); ph3 = wrap1(ph3 + dt3);
    }
    v->ph[0] = ph0; v->ph[1] = ph1; v->ph[2] = ph2; v->ph[3] = ph3;
    v->s[4] = amp1; v->s[5] = br1; v->s[6] = c_env; v->s[7] = att; v->s[8] = hlp;
    v->u[0] = rng;
}

/* VIBES: a vibraphone bar (partials at 1, 4 and 10), a soft mallet's thump, and the motor's slow tremolo
 * on WARMTH. */
static SNUG void vibes_render(Voice *v, const Blk *b, f32 *out, int n)
{
    f32 tone = b->k[0], warm = b->k[1], dec = b->k[2], touch = b->k[3];
    f32 pitch = v->pitch + b->bend, f = mtof(pitch), reg = reg_of(pitch);
    f32 dt = minf(f * b->isr, 0.42f), dt2 = dt * 3.99f, dt3 = dt * 9.95f, g2 = gate_of(dt2), g3 = gate_of(dt3);
    f32 amp0 = v->s[4], amp1 = amp0 * dec_k(1.2f * exp2fx(dec * 2.6f - reg * 0.5f), b);
    f32 br0 = v->s[5], br1 = br0 * dec_k(0.18f + 0.40f * tone, b);
    f32 damp = (amp1 - amp0) / (f32)n, dbr = (br1 - br0) / (f32)n;
    f32 w2 = 0.24f * (0.3f + 0.7f * tone) * VEL_FM(v) * g2, w3 = 0.06f * tone * VEL_FM(v) * g3;
    f32 thump = 0.05f + 0.22f * touch, tdec = 1.0f - onepole_k(0.008f, b->sr);
    f32 tr_d = 0.5f * warm, ph5 = v->ph[5], tr0, tr1, dtr;
    f32 ka = 0.03f + 0.17f * touch, t_env = v->s[6], hlp = v->s[8], att = v->s[7], amp = amp0, br = br0;
    f32 ph0 = v->ph[0], ph2 = v->ph[2], ph3 = v->ph[3];
    uint32_t rng = v->u[0];
    int i;
    tr0 = 1.0f - tr_d * (0.5f + 0.5f * tsin(ph5));
    ph5 = fractf(ph5 + 4.2f * (f32)n * b->isr);
    tr1 = 1.0f - tr_d * (0.5f + 0.5f * tsin(ph5));
    dtr = (tr1 - tr0) / (f32)n;
    for (i = 0; i < n; i++) {
        f32 x = tsin(ph0) + br * (w2 * tsin(ph2) + w3 * tsin(ph3));
        if (t_env > 0.001f) {
            hlp += (noise_s(&rng) - hlp) * 0.06f;   /* (a dark, felt thump) */
            x += t_env * thump * hlp * 3.0f;
            t_env *= tdec;
        }
        att += (1.0f - att) * ka;
        out[i] = x * amp * att * tr0 * 0.55f;
        amp += damp; br += dbr; tr0 += dtr;
        ph0 = wrap1(ph0 + dt); ph2 = wrap1(ph2 + dt2); ph3 = wrap1(ph3 + dt3);
    }
    v->ph[0] = ph0; v->ph[2] = ph2; v->ph[3] = ph3; v->ph[5] = ph5;
    v->s[4] = amp1; v->s[5] = br1; v->s[6] = t_env; v->s[7] = att; v->s[8] = hlp;
    v->u[0] = rng;
}

/* LYRE: a plucked gut string, as a saw through a low-pass that closes as the note rings (TONE: how bright
 * the pluck, TOUCH: how sharp), a second string a hair apart on WARMTH. */
static SNUG void lyre_render(Voice *v, const Blk *b, f32 *out, int n)
{
    f32 tone = b->k[0], warm = b->k[1], dec = b->k[2], touch = b->k[3];
    f32 pitch = v->pitch + b->bend, f = mtof(pitch), reg = reg_of(pitch);
    f32 dt = minf(f * b->isr, 0.42f), dt1 = dt * (1.0f + 0.0025f * warm);
    f32 amp0 = v->s[4], amp1 = amp0 * dec_k(0.55f * exp2fx(dec * 2.8f - reg * 0.7f), b);
    f32 br0 = v->s[5], br1 = br0 * dec_k(0.08f + 0.35f * tone, b);
    f32 damp = (amp1 - amp0) / (f32)n;
    f32 fc = clampf(f * (1.3f + (2.0f + 14.0f * tone * VEL_FM(v)) * (0.4f + 0.6f * touch) * br0), 120.0f, 12000.0f);
    f32 w1 = 0.6f * warm, ka = 0.05f + 0.35f * touch, att = v->s[7], amp = amp0;
    f32 ph0 = v->ph[0], ph1 = v->ph[1];
    Svf flp;
    int i;
    svf_set(&flp, fc, 0.6f, b->isr);
    for (i = 0; i < n; i++) {
        f32 x = (saw_bl(ph0, dt) + w1 * saw_bl(ph1, dt1)) * (1.0f / (1.0f + 0.6f)), lp, bp;
        SVF_TICK(flp, &v->s[0], x, lp, bp);
        (void)bp;
        att += (1.0f - att) * ka;
        out[i] = lp * amp * att * 1.6f;
        amp += damp;
        ph0 = wrap1(ph0 + dt); ph1 = wrap1(ph1 + dt1);
    }
    v->ph[0] = ph0; v->ph[1] = ph1;
    v->s[4] = amp1; v->s[5] = br1; v->s[7] = att;
}

/* CLOUD: three saws spread apart (WARMTH: how far), a soft sub an octave down, a low-pass that breathes
 * slowly, and a bloom on TOUCH (soft: two seconds; crisp: a quarter of one). DECAY: how slowly it fades
 * while held. */
static SNUG void cloud_render(Voice *v, const Blk *b, f32 *out, int n)
{
    f32 tone = b->k[0], warm = b->k[1], dec = b->k[2], touch = b->k[3];
    f32 pitch = v->pitch + b->bend, f = mtof(pitch);
    f32 dt = minf(f * b->isr, 0.42f), cents = 3.0f + 13.0f * warm;
    f32 dt1 = dt * (1.0f + cents * 0.000578f), dt2 = dt * (1.0f - cents * 0.000578f), dt3 = dt * 0.5f;
    f32 amp0 = v->s[4], amp1 = amp0 * dec_k(3.0f * exp2fx(dec * 4.0f), b);
    f32 damp = (amp1 - amp0) / (f32)n;
    f32 ph5 = fractf(v->ph[5] + 0.17f * (f32)n * b->isr);
    f32 fc = clampf(f * (1.4f + 5.0f * tone * tone) * (1.0f + 0.18f * tsin(ph5)), 140.0f, 9000.0f);
    f32 ka = b->isr / lerpf(2.0f, 0.25f, touch), sub = 0.15f + 0.25f * warm, att = v->s[7], amp = amp0;
    f32 ph0 = v->ph[0], ph1 = v->ph[1], ph2 = v->ph[2], ph3 = v->ph[3];
    Svf flp;
    int i;
    svf_set(&flp, fc, 0.75f, b->isr);
    for (i = 0; i < n; i++) {
        f32 x = (saw_bl(ph0, dt) + saw_bl(ph1, dt1) + saw_bl(ph2, dt2)) * 0.33f, lp, bp;
        SVF_TICK(flp, &v->s[0], x, lp, bp);
        (void)bp;
        lp += sub * tsin(ph3);
        att += (1.0f - att) * ka;
        out[i] = lp * amp * att * att * 1.9f;    /* (att squared: the bloom eases in) */
        amp += damp;
        ph0 = wrap1(ph0 + dt); ph1 = wrap1(ph1 + dt1); ph2 = wrap1(ph2 + dt2); ph3 = wrap1(ph3 + dt3);
    }
    v->ph[0] = ph0; v->ph[1] = ph1; v->ph[2] = ph2; v->ph[3] = ph3; v->ph[5] = ph5;
    v->s[4] = amp1; v->s[7] = att;
}

/* HUM: a soft choir's "ooh", opening to "oh" and "ah" with TONE: a saw (and a second singer on WARMTH)
 * through two vowel formants, a slow vibrato that comes in late, a breath of air. */
static SNUG void hum_render(Voice *v, const Blk *b, f32 *out, int n)
{
    f32 tone = b->k[0], warm = b->k[1], dec = b->k[2], touch = b->k[3];
    f32 ph5 = v->ph[5], vib;
    f32 pitch, f, dt, dt1;
    f32 amp0 = v->s[4], amp1 = amp0 * dec_k(4.0f * exp2fx(dec * 3.5f), b);
    f32 damp = (amp1 - amp0) / (f32)n;
    f32 f1 = lerpf(330.0f, 680.0f, tone), f2 = lerpf(760.0f, 1100.0f, tone);
    f32 ka = b->isr / lerpf(1.1f, 0.10f, touch), w1 = 0.7f * warm, att = v->s[7], amp = amp0;
    f32 ph0 = v->ph[0], ph1 = v->ph[1];
    uint32_t rng = v->u[0];
    Svf sf1, sf2, slp;
    int i;
    ph5 = fractf(ph5 + 4.8f * (f32)n * b->isr);
    vib = 0.13f * smooth01((v->age - 0.35f) * 1.5f) * tsin(ph5);
    pitch = v->pitch + b->bend + vib;
    f = mtof(pitch);
    dt = minf(f * b->isr, 0.42f);
    dt1 = dt * 1.0042f;                          /* (seven cents: the second singer) */
    svf_set(&sf1, f1, 5.0f, b->isr);
    svf_set(&sf2, f2, 6.0f, b->isr);
    svf_set(&slp, clampf(f * 3.0f + 900.0f * tone, 300.0f, 4000.0f), 0.7f, b->isr);
    for (i = 0; i < n; i++) {
        f32 x = (saw_bl(ph0, dt) + w1 * saw_bl(ph1, dt1)) * (1.0f / 1.7f) + 0.04f * noise_s(&rng);
        f32 lp0, bp0, lp1, bp1, lp2, bp2, y;
        SVF_TICK(slp, &v->s[0], x, lp0, bp0);
        SVF_TICK(sf1, &v->s[2], lp0, lp1, bp1);
        SVF_TICK(sf2, &v->s[9], lp0, lp2, bp2);
        (void)bp0; (void)lp2;
        y = bp1 * 0.20f + bp2 * 0.10f + lp1 * 0.25f; /* (a band-pass peaks at its Q: 0.2 x 5, 0.1 x 6) */
        att += (1.0f - att) * ka;
        out[i] = y * amp * att * att * 2.4f;
        amp += damp;
        ph0 = wrap1(ph0 + dt); ph1 = wrap1(ph1 + dt1);
    }
    v->ph[0] = ph0; v->ph[1] = ph1; v->ph[5] = ph5;
    v->s[4] = amp1; v->s[7] = att;
    v->u[0] = rng;
}

/* FLUTE: a near-sine with a little of its 2nd and 3rd (TONE), a breath around the note, a chiff at the
 * start (TOUCH), and a vibrato that comes in late (WARMTH). */
static SNUG void flute_render(Voice *v, const Blk *b, f32 *out, int n)
{
    f32 tone = b->k[0], warm = b->k[1], dec = b->k[2], touch = b->k[3];
    f32 ph5 = fractf(v->ph[5] + 5.0f * (f32)n * b->isr);
    f32 vib = (0.03f + 0.22f * warm) * smooth01((v->age - 0.3f) * 2.0f) * tsin(ph5);
    f32 pitch = v->pitch + b->bend + vib, f = mtof(pitch);
    f32 dt = minf(f * b->isr, 0.42f), g2 = gate_of(dt * 2.0f), g3 = gate_of(dt * 3.0f);
    f32 amp0 = v->s[4], amp1 = amp0 * dec_k(4.0f * exp2fx(dec * 3.5f), b);
    f32 damp = (amp1 - amp0) / (f32)n;
    f32 w2 = 0.16f * tone * g2, w3 = 0.06f * tone * g3, air = 0.05f + 0.05f * (1.0f - tone);
    f32 chiff = 0.10f + 0.45f * touch, cdec = 1.0f - onepole_k(0.035f, b->sr);
    f32 ka = b->isr / lerpf(0.22f, 0.025f, touch), c_env = v->s[6], att = v->s[7], amp = amp0;
    f32 ph0 = v->ph[0];
    uint32_t rng = v->u[0];
    Svf sbp;
    int i;
    svf_set(&sbp, clampf(f * 2.0f, 300.0f, 9000.0f), 1.6f, b->isr);
    for (i = 0; i < n; i++) {
        f32 nz = noise_s(&rng), lp, bp, x;
        SVF_TICK(sbp, &v->s[0], nz, lp, bp);
        (void)lp;
        x = tsin(ph0) + w2 * tsin(ph0 * 2.0f) + w3 * tsin(ph0 * 3.0f);
        x += bp * (1.0f / 1.6f) * (air + chiff * c_env);
        c_env *= cdec;
        att += (1.0f - att) * ka;
        out[i] = x * amp * att * 0.5f;
        amp += damp;
        ph0 = wrap1(ph0 + dt);
    }
    v->ph[0] = ph0; v->ph[5] = ph5;
    v->s[4] = amp1; v->s[6] = c_env; v->s[7] = att;
    v->u[0] = rng;
}

/* MARIMBA: a rosewood bar, its underside cut away so its modes sit at 1, 4 and about 9.9 times the note,
 * and the higher a mode the faster the wood damps it. The tube under the bar rings with the fundamental:
 * it fills a few milliseconds after the strike and holds on past the bar (WARMTH: how much tube). TOUCH is
 * the mallet, from soft yarn (a dark thump, few overtones) to hard (a woody knock that wakes them); TONE how
 * bright the bar, DECAY how long it rings. High notes die quickly, as on the real thing. */
static SNUG void marimba_render(Voice *v, const Blk *b, f32 *out, int n)
{
    f32 tone = b->k[0], warm = b->k[1], dec = b->k[2], touch = b->k[3];
    f32 pitch = v->pitch + b->bend, f = mtof(pitch), reg = reg_of(pitch);
    f32 dt = minf(f * b->isr, 0.42f), dt2 = dt * 3.98f, dt3 = dt * 9.88f, g2 = gate_of(dt2), g3 = gate_of(dt3);
    f32 tau = 0.20f * exp2fx(dec * 2.5f - reg * 1.0f);
    f32 amp0 = v->s[4], amp1 = amp0 * dec_k(tau, b);
    f32 rs0 = v->s[9], rs1 = rs0 * dec_k(tau * (1.4f + 0.8f * warm), b);
    f32 br0 = v->s[5], br1 = br0 * dec_k((0.035f + 0.08f * tone) * exp2fx(-reg * 0.5f), b);
    f32 damp = (amp1 - amp0) / (f32)n, drs = (rs1 - rs0) / (f32)n, dbr = (br1 - br0) / (f32)n;
    f32 hard = (0.35f + 0.65f * touch) * VEL_FM(v);
    f32 w2 = (0.10f + 0.30f * tone) * hard * g2, w3 = (0.03f + 0.12f * tone) * hard * touch * g3;
    f32 tube = 0.15f + 0.65f * warm, kf = onepole_k(0.012f, b->sr);
    f32 knock = (0.06f + 0.30f * touch) * VEL_FM(v), kn = 0.05f + 0.35f * touch;
    f32 tdec = 1.0f - onepole_k(0.003f + 0.004f * (1.0f - touch), b->sr), ka = 0.05f + 0.35f * touch;
    f32 t_env = v->s[6], att = v->s[7], hlp = v->s[8], fill = v->s[10], amp = amp0, rs = rs0, br = br0;
    f32 ph0 = v->ph[0], ph2 = v->ph[2], ph3 = v->ph[3];
    uint32_t rng = v->u[0];
    int i;
    for (i = 0; i < n; i++) {
        f32 x = (amp + tube * rs * fill) * tsin(ph0) + br * (w2 * tsin(ph2) + w3 * br * tsin(ph3));
        if (t_env > 0.001f) {
            hlp += (noise_s(&rng) - hlp) * kn;   /* (the mallet: a thump when soft, a knock when hard) */
            x += t_env * knock * hlp;
            t_env *= tdec;
        }
        fill += (1.0f - fill) * kf;
        att += (1.0f - att) * ka;
        out[i] = x * att * 0.6f;
        amp += damp; rs += drs; br += dbr;
        ph0 = wrap1(ph0 + dt); ph2 = wrap1(ph2 + dt2); ph3 = wrap1(ph3 + dt3);
    }
    v->ph[0] = ph0; v->ph[2] = ph2; v->ph[3] = ph3;
    v->s[4] = amp1; v->s[5] = br1; v->s[6] = t_env; v->s[7] = att; v->s[8] = hlp; v->s[9] = rs1; v->s[10] = fill;
    v->u[0] = rng;
}

static void pip_render(Voice *v, const Blk *b, f32 *out, int n)
{
    switch (b->algo) {
    default:
    case PA_FELT:  felt_render(v, b, out, n); break;
    case PA_TINES: tines_render(v, b, out, n); break;
    case PA_BOX:   box_render(v, b, out, n); break;
    case PA_VIBES: vibes_render(v, b, out, n); break;
    case PA_LYRE:  lyre_render(v, b, out, n); break;
    case PA_CLOUD: cloud_render(v, b, out, n); break;
    case PA_HUM:   hum_render(v, b, out, n); break;
    case PA_FLUTE: flute_render(v, b, out, n); break;
    case PA_MARIMBA: marimba_render(v, b, out, n); break;
    }
}

/* ---- picture: PIPPA — a calm, gentle black Labradoodle on a clean white screen ----------- */
#define NFX 10
enum { FX_Z };

/* Pippa is drawn bigger than her numbers: every stroke of her goes through z_*, which scales it by ZS about
 * her middle (zx) and the soles of her feet (Z_FEET), and puts her feet at Z_GROUND. The room, the shadow's
 * ground and the scope are not scaled. */
#define ZS 1.28f
#define Z_FEET 207.0f
#define Z_GROUND 221.0f
static f32 zx = 120.0f;
static inline f32 zpx(f32 x) { return zx + (x - zx) * ZS; }
static inline f32 zpy(f32 y) { return Z_GROUND + (y - Z_FEET) * ZS; }
static APART void z_line(f32 x0, f32 y0, f32 x1, f32 y1, f32 w, f32 a) { g_line(zpx(x0), zpy(y0), zpx(x1), zpy(y1), w * ZS, a); }
static APART void z_disc(f32 x, f32 y, f32 r, f32 a) { g_disc(zpx(x), zpy(y), r * ZS, a); }
static APART void z_ellipse(f32 x, f32 y, f32 rx, f32 ry, f32 w, f32 a) { g_ellipse(zpx(x), zpy(y), rx * ZS, ry * ZS, w * ZS, a); }
static APART void z_arc(f32 x, f32 y, f32 r, f32 t0, f32 t1, f32 w, f32 a) { g_arc(zpx(x), zpy(y), r * ZS, t0, t1, w * ZS, a); }

static struct { f32 x, y, vx, vy, age, life; uint8_t kind; } fx[NFX];
static f32 nod, nodv, blink, look_x, look_v, ear_b, ear_v;
static f32 px, px_v, walk_ph, idle_t, sleep_a, happy_t, tilt, tap_l, tap_r;
static uint32_t seen;
static int tap_side;

static APART void spawn_fx(uint8_t kind, f32 x, f32 y, f32 vx, f32 vy, f32 life)
{
    int i, best = 0;
    f32 bu = -1.0f;
    for (i = 0; i < NFX; i++) {
        f32 u = fx[i].life > 0.0f ? fx[i].age / fx[i].life : 2.0f;
        if (u > bu) { bu = u; best = i; }
    }
    fx[best].kind = kind;
    fx[best].x = x; fx[best].y = y;
    fx[best].vx = vx; fx[best].vy = vy;
    fx[best].age = 0.0f; fx[best].life = life;
}

/* Curly black Labradoodle fur puff-ring: crisp white curly stroke around jet-black coat */
static APART void draw_fluff(f32 cx, f32 cy, f32 rx, f32 ry, int n, f32 pr)
{
    int i;
    for (i = 0; i < n; i++) {
        f32 an = (f32)i / (f32)n;
        z_disc(cx + cos_turns(an) * rx, cy + sin_turns(an) * ry, pr, 1.0f);
    }
    for (i = 0; i < n; i++) {
        f32 an = (f32)i / (f32)n;
        z_disc(cx + cos_turns(an) * (rx * 0.94f), cy + sin_turns(an) * (ry * 0.94f), maxf(1.2f, pr - 1.9f), 0.0f);
    }
    z_ellipse(cx, cy, maxf(1.0f, rx * 0.98f), maxf(1.0f, ry * 0.98f), 0.0f, 0.0f);
}

static SMALL void pip_draw(const Vis *vis)
{
    f32 dt = vis->dt, t = vis->t, lvl = 0.0f;
    f32 cx, by, hx, hy, sx, sy, breath, key_pos, drift_tgt, tilt_tgt, step_amp;
    int i, held = 0, blinking, sleeping, happy;

    if (vis->fresh) {
        nod = nodv = 0.0f;
        ear_b = ear_v = px = px_v = walk_ph = idle_t = sleep_a = happy_t = tilt = 0.0f;
        look_x = look_v = tap_l = tap_r = 0.0f;
        tap_side = 0;
        blink = 2.5f;
        seen = vis->notes;
        for (i = 0; i < NFX; i++) fx[i].life = 0.0f;
    }
    for (i = 0; i < NVOICE; i++)
        if (vis->v[i].on) {
            if (vis->v[i].env > lvl) lvl = vis->v[i].env;
            if (vis->v[i].gate) held++;
        }

    if (held > 0 || lvl > 0.03f)
        idle_t = 0.0f;
    else
        idle_t += dt;

    /* calm nod + crisp alternating left/right tippy-taps in time with every key press! */
    if (vis->notes != seen) {
        seen = vis->notes;
        nodv += 22.0f;
        ear_v += 10.0f;
        tap_side ^= 1;
        if (tap_side) {
            tap_l = 1.0f;
            tap_r *= 0.25f;
        } else {
            tap_r = 1.0f;
            tap_l *= 0.25f;
        }
        if (held >= 3)
            happy_t = maxf(happy_t, 1.4f);
    }

    happy_t = maxf(0.0f, happy_t - dt);
    tap_l = maxf(0.0f, tap_l - dt * 4.2f);
    tap_r = maxf(0.0f, tap_r - dt * 4.2f);

    /* smooth, slow lay-down when idle for > 7.5s, gentle stand-up when playing resumes */
    sleep_a += ((idle_t > 7.5f ? 1.0f : 0.0f) - sleep_a) * minf(1.0f, dt * 1.8f);

    /* slow, smooth horizontal drift following which side of the keyboard is played (MIDI 53..77, center 65) */
    key_pos = vis->notes ? clampf((vis->last_pitch - 65.0f) / 12.0f, -1.0f, 1.0f) : 0.0f;
    drift_tgt = key_pos * 30.0f;               /* (bigger now: she drifts less, and stays on the screen) */
    spring(&px, &px_v, drift_tgt, 2.0f, dt);

    /* slow gentle eye gaze & slight curious head tilt toward the side she is drifting */
    spring(&look_x, &look_v, key_pos * 0.85f * (1.0f - sleep_a), 4.0f, dt);
    tilt_tgt = (1.0f - sleep_a) * (key_pos * 0.42f + 0.14f * sin_turns(t * 0.11f));
    tilt += (tilt_tgt - tilt) * minf(1.0f, dt * 1.8f);

    /* very subtle, soft walking cadence only while slowly drifting */
    step_amp = clampf(absf(px_v) * 0.09f, 0.0f, 1.0f) * (1.0f - sleep_a);
    walk_ph = fractf(walk_ph + dt * (0.4f + absf(px_v) * 0.045f));

    /* soft critically-damped nod & ear settle (no abrupt bounce) */
    spring(&nod, &nodv, 0.0f, 6.5f, dt);
    nod = clampf(nod, -5.0f, 5.0f);
    spring(&ear_b, &ear_v, nod * 0.6f, 6.0f, dt);

    blink -= dt;
    if (blink < -0.15f) blink = 2.6f + 3.2f * rng_f(vis->rng);
    sleeping = (sleep_a > 0.72f);
    blinking = (blink < 0.0f);
    happy = (happy_t > 0.0f);

    if (sleeping && fractf(t * 0.42f) < dt * 0.45f)
        spawn_fx(FX_Z, 152.0f + px, 108.0f, 5.0f, -14.0f, 2.2f);

    /* Fill screen crisp white (matching ui_frame's name fade-in smoothly via fast 32-bit word fill) */
    {
        f32 bg_a = vis->enter < 0.55f ? 0.3f : 0.3f + 0.7f * smooth01((vis->enter - 0.55f) / 0.4f);
        uint32_t bg = (uint32_t)(bg_a * 255.0f + 0.5f) * 0x01010101u;
        for (i = 0; i < FB_W * FB_H / 4; i++)
            g_fb_w[i] = bg;
    }
    g_mode(G_PAINT);

    /* gentle breathing & smooth standing <-> curled-up nap interpolation */
    breath = sin_turns(t * (sleeping ? 0.28f : 0.36f));
    sx = 1.0f + 0.012f * breath;
    sy = 1.0f - 0.012f * breath;
    cx = 120.0f + px + 1.8f * sin_turns(t * 0.16f) * (1.0f - sleep_a);
    by = 138.0f + nod * 0.45f + sleep_a * 36.0f + 1.6f * breath;
    zx = cx;                                     /* (she grows about her own middle, wherever she has drifted) */
    hx = cx + look_x * 5.0f + tilt * 4.0f;
    hy = by - lerpf(56.0f * sy, 16.0f, sleep_a) + nod * 0.85f;

    /* soft light-gray ground shadow on the white backdrop */
    z_ellipse(cx, 205.0f, 54.0f, 7.2f, 0.0f, 0.83f);

    /* 1. Big curly black body + connected longer Labradoodle legs (soft slow steps when drifting) */
    {
        f32 bw = lerpf(43.0f, 54.0f, sleep_a) * sx;
        f32 bh = lerpf(34.0f, 28.0f, sleep_a) * sy;
        draw_fluff(cx, by, bw, bh, 12, 10.4f + vis->k[0] * 1.4f);
        if (sleep_a < 0.75f) {
            f32 leg_s = 1.0f - smooth01((sleep_a - 0.15f) / 0.6f);
            f32 step_l = 14.5f * (tap_l * (2.0f - tap_l)) * leg_s + maxf(0.0f, sin_turns(walk_ph)) * 4.5f * step_amp;
            f32 step_r = 14.5f * (tap_r * (2.0f - tap_r)) * leg_s + maxf(0.0f, -sin_turns(walk_ph)) * 4.5f * step_amp;
            for (i = -1; i <= 1; i += 2) {
                f32 lift = i < 0 ? step_l : step_r;
                f32 lx = cx + (f32)i * (22.0f * sx);
                f32 ly = by + 24.0f + 36.0f * leg_s - lift;
                f32 px2 = lx + (f32)i * 2.5f * sx;
                z_line(lx, by + 20.0f, lx, ly, 12.2f, 0.0f);
                z_disc(lx - 3.4f * sx, by + 20.0f + 19.0f * leg_s - lift * 0.45f, 4.8f, 0.0f);
                z_disc(lx + 3.4f * sx, by + 20.0f + 24.0f * leg_s - lift * 0.45f, 4.8f, 0.0f);
                z_ellipse(px2, ly + 2.5f, 10.0f * sx, 6.0f, 0.0f, 0.0f);
                z_disc(px2 - 5.4f * sx, ly + 4.0f, 3.8f, 0.0f);
                z_disc(px2, ly + 5.0f, 4.0f, 0.0f);
                z_disc(px2 + 5.4f * sx, ly + 4.0f, 3.8f, 0.0f);
                z_line(px2 - 2.6f * sx, ly + 3.0f, px2 - 2.6f * sx, ly + 7.4f, 1.5f, 1.0f);
                z_line(px2 + 2.6f * sx, ly + 3.0f, px2 + 2.6f * sx, ly + 7.4f, 1.5f, 1.0f);
                z_arc(lx, by + 20.0f + 12.0f * leg_s - lift * 0.3f, 6.8f * sx, 0.08f, 0.42f, 1.7f, 1.0f);
            }
            /* subtle white curly fur-tuft strokes & collar tag on her black chest */
            z_disc(cx, by - 4.0f * sy, 4.6f, 1.0f);
            z_arc(cx - 13.0f * sx, by + 8.0f, 7.5f * sx, 0.08f, 0.42f, 1.8f, 1.0f);
            z_arc(cx + 13.0f * sx, by + 13.0f, 7.0f * sx, 0.08f, 0.42f, 1.8f, 1.0f);
            z_arc(cx - 1.5f * sx, by + 21.0f, 6.5f * sx, 0.08f, 0.42f, 1.8f, 1.0f);
        }
    }

    /* 2. Fluffy curly black Labradoodle head, soft floppy ears, long shaggy nose fur & calm face */
    {
        f32 hw = 39.0f * sx, hh = 34.0f * sy;
        f32 mx = hx + look_x * 6.5f, my = hy + 17.5f * sy;
        /* fluffy floppy curly poodle ears on left & right */
        for (i = -1; i <= 1; i += 2) {
            f32 ex = hx + (f32)i * (41.0f * sx + ear_b * 0.35f);
            f32 ey = hy + 10.0f - ear_b * 0.45f + (f32)i * tilt * 5.0f + sleep_a * 6.0f;
            draw_fluff(ex, ey, 12.5f * sx, 24.5f * sy, 8, 8.2f);
        }
        /* curly black head with crisp white separating stroke */
        draw_fluff(hx, hy, hw, hh, 12, 9.8f + vis->k[0] * 1.4f);

        /* longer shaggy Labradoodle fur around her nose (sweeping fluffy mustache cheeks + longer beard) */
        {
            z_ellipse(mx, my + 1.2f * sy, 27.0f * sx, 13.8f * sy, 0.0f, 1.0f);
            z_disc(mx - 19.5f * sx, my + 6.0f * sy, 9.4f, 1.0f);
            z_disc(mx + 19.5f * sx, my + 6.0f * sy, 9.4f, 1.0f);
            z_disc(mx - 11.0f * sx, my + 13.0f * sy, 9.6f, 1.0f);
            z_disc(mx + 11.0f * sx, my + 13.0f * sy, 9.6f, 1.0f);
            z_disc(mx, my + 16.5f * sy, 10.2f, 1.0f);
            z_ellipse(mx, my + 1.2f * sy, 24.8f * sx, 11.8f * sy, 0.0f, 0.0f);
            z_disc(mx - 18.8f * sx, my + 6.0f * sy, 7.4f, 0.0f);
            z_disc(mx + 18.8f * sx, my + 6.0f * sy, 7.4f, 0.0f);
            z_disc(mx - 10.6f * sx, my + 12.5f * sy, 7.6f, 0.0f);
            z_disc(mx + 10.6f * sx, my + 12.5f * sy, 7.6f, 0.0f);
            z_disc(mx, my + 15.8f * sy, 8.2f, 0.0f);
            z_ellipse(mx, my + 6.0f * sy, 20.5f * sx, 12.5f * sy, 0.0f, 0.0f);
            z_line(mx - 11.5f * sx, my - 2.5f * sy, mx - 21.5f * sx, my + 2.0f * sy, 1.5f, 1.0f);
            z_line(mx + 11.5f * sx, my - 2.5f * sy, mx + 21.5f * sx, my + 2.0f * sy, 1.5f, 1.0f);
        }

        /* gentle expressive puppy eyes (calm gaze, soft ^ ^ on warm chords, - - blinking/sleeping) */
        {
            f32 ex_off = 15.5f * sx, lx = look_x * 5.2f;
            for (i = -1; i <= 1; i += 2) {
                f32 ex = hx + (f32)i * ex_off + lx;
                f32 ey = hy - 8.0f * sy + (f32)i * tilt * 3.5f;
                if (sleeping || blinking) {
                    z_line(ex - 6.5f, ey, ex + 6.5f, ey, 2.6f, 1.0f);
                } else if (happy) {
                    z_line(ex - 6.2f, ey + 2.2f, ex, ey - 4.2f, 2.8f, 1.0f);
                    z_line(ex, ey - 4.2f, ex + 6.2f, ey + 2.2f, 2.8f, 1.0f);
                } else {
                    z_disc(ex, ey, 7.0f, 1.0f);
                    z_disc(ex + look_x * 2.0f, ey + 0.8f, 3.9f, 0.0f);
                    z_disc(ex - 2.0f, ey - 2.1f, 1.9f, 1.0f);
                }
            }
        }

        /* shiny black button nose with crisp white outline & highlight */
        {
            f32 nx = hx + look_x * 7.0f, ny = hy + 10.5f * sy;
            z_ellipse(nx, ny, 7.6f, 6.0f, 0.0f, 1.0f);
            z_ellipse(nx, ny + 0.4f, 5.6f, 4.3f, 0.0f, 0.0f);
            z_disc(nx - 2.0f, ny - 1.3f, 1.7f, 1.0f);

            /* a calm, closed puppy smile :3 (asleep: none) */
            if (!sleeping) {
                z_arc(nx - 5.2f, ny + 8.0f, 5.2f, 0.05f, 0.45f, 2.0f, 1.0f);
                z_arc(nx + 5.2f, ny + 8.0f, 5.2f, 0.05f, 0.45f, 2.0f, 1.0f);
            }
        }
    }

    /* sleepy Zzz while she naps */
    for (i = 0; i < NFX; i++) {
        f32 u, ink;
        if (fx[i].life <= 0.0f || fx[i].age >= fx[i].life) continue;
        fx[i].age += dt;
        fx[i].x += fx[i].vx * dt;
        fx[i].y += fx[i].vy * dt;
        u = fx[i].age / fx[i].life;
        ink = 0.25f + 0.75f * u * u;
        g_text(zpx(fx[i].x + 3.0f * sin_turns(u)), zpy(fx[i].y), "Z", (9.0f + 3.0f * u) * ZS, 1.7f * ZS, ink, 1);
    }

    /* clean smooth piano waveform along the bottom (crisp black on white) */
    if (vis->level <= 0.004f) {
        g_line(0.0f, 233.0f, 240.0f, 233.0f, 2.0f, 0.62f);
    } else {
        f32 px0 = 0.0f, py0 = 233.0f, gain = 40.0f;  /* (low and small: under her paws) */
        int start = 0, span = 300, nstep = 48;
        for (i = 1; i < 160; i++) {
            f32 a = vis->scope[(vis->scope_pos + i - 1) & (SCOPE_N - 1)], c = vis->scope[(vis->scope_pos + i) & (SCOPE_N - 1)];
            if (a < 0.0f && c >= 0.0f) { start = i; break; }
        }
        for (i = 0; i <= nstep; i++) {
            int idx = (vis->scope_pos + start + i * span / nstep) & (SCOPE_N - 1);
            f32 xx = (f32)i * (240.0f / (f32)nstep);
            f32 yy = 233.0f - clampf(vis->scope[idx] * gain, -6.0f, 6.0f);
            if (i > 0)
                g_line(px0, py0, xx, yy, 2.0f, 0.0f);
            px0 = xx; py0 = yy;
        }
    }
}

const InstDef inst_pip = {
    "PIPPA",
    {255, 255, 255},
    {"TONE", "WARMTH", "DECAY", "TOUCH"},
    {"FELT", "TINES", "MUSICBOX", "VIBES", "LYRE", "CLOUD", "HUM", "FLUTE", "MARIMBA"},
    {{45, 40, 55, 40}, 0, {0, 62, 82, 55}, {0, 55, 0, 0}, {14, 4, 36, 48}, {0, 3, 1, 60}, {0, 0, 0}},
    0.34f,
    pip_block, pip_note, pip_render, 0, pip_draw,
};

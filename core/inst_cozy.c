/* h1 - HERMOSA (inst_cozy): dog-themed vocal & synth instrument paired with two playful short-haired
 * dogs in a cozy living room with two windows. Algorithms: WOOF, GROWL, HOWL, YIP, BOOF, SQUEAK,
 * WAVE (80s new wave techno bark-drone), and MEOW (sad melodic cat).
 *
 *   K1 BITE    throat rasp, growl grit & filter bite    sunbeam motes drift across the living room
 *   K2 ZOOM    pitch swoop, excitement & techno pulse   bouncier toys, wilder jumps and ear flop
 *   K3 COZY    snug closed-muzzle warmth & blanket LP   window curtains draw closed, room dims cozy
 *   K4 WAG     stereo spread, 80s chorus & cry vibrato  breeze sways curtains, bunting, and motes
 */
#include "internal.h"
#include "dsp.h"

/* ---- sound ------------------------------------------------------------------------------ */
enum { HA_WOOF, HA_GROWL, HA_HOWL, HA_YIP, HA_BOOF, HA_SQUEAK, HA_WAVE, HA_MEOW };

static struct {
    int algo;
    f32 bite, zoom, cozy, wag, trem;
} C;
static f32 trem_ph, lp_l[2], lp_r[2];

static SMALL void cozy_block(const Blk *b)
{
    f32 dt = b->step;
    C.algo = b->algo;
    C.bite = b->k[0];
    C.zoom = b->k[1];
    C.cozy = b->k[2];
    C.wag = b->k[3];
    trem_ph = fractf(trem_ph + (3.0f + 2.8f * C.wag) * dt);
    C.trem = tsin(trem_ph);
}

static SMALL void cozy_note(Voice *v, const Blk *b)
{
    int i, algo = b->algo;
    if (!v->u[0]) v->u[0] = 0xC0270001u + v->idx * 7919u;
    if (v->env < 0.001f) {
        for (i = 0; i < 12; i++)
            v->s[i] = 0.0f;
        for (i = 0; i < 6; i++)
            v->ph[i] = 0.0f;
    }
    v->ph[0] = 0.0f;
    v->ph[1] = 0.0f;
    v->ph[2] = v->r1;
    v->ph[3] = 0.0f;
    v->ph[4] = v->r2;
    v->s[8] = 1.0f;                              /* cycle pitch jitter / rattle state */
    v->s[9] = 1.0f;                              /* cycle amplitude shimmer */
    v->s[12] = 0.0f;                             /* local bark/hit age */
    v->s[13] = (algo == HA_SQUEAK) ? 1.0f : 0.0f; /* SQUEAK: previous gate; bark/wave: beat count */
    v->u[1] = 0u;                                 /* glottal cycle parity */
    v->u[2] = 0u;
    if (algo == HA_WOOF || algo == HA_YIP || algo == HA_BOOF) {
        v->pan = (v->r1 - 0.5f) * 1.2f * b->k[3];
    } else {
        v->pan = (v->r1 - 0.5f) * 0.7f * b->k[3];
    }
}

/* Fleshy asymmetric canine glottal pulse (ph in 0..1, open quotient oq) */
static inline H1_HOT f32 dog_glottal(f32 ph, f32 oq, f32 bite, f32 *open_gate)
{
    if (ph < oq) {
        f32 t = ph / oq;
        f32 s1 = tsin(t * 0.5f);
        f32 base = (1.15f * tsin(t) - (0.75f + 0.35f * bite) * tsin(t * 2.0f) * t) * 0.62f;
        f32 snap = bite * 0.34f * t * t * (1.0f - t) * tsin(t * 3.0f);
        *open_gate = s1;
        return base + s1 * s1 * 0.35f + snap;
    }
    *open_gate = 0.04f;
    {
        f32 r = (ph - oq) / (1.0f - oq);
        return -0.22f * (1.0f - r) * (1.0f - r);
    }
}

/* The sound of each algorithm is a function of its own, built small (SNUG: there is no room in the app slot
 * for all eight built for speed). What their sample loops call is always inlined, so they make no calls. */
#define NOINL SNUG

/* Core melodic canine bark engine shared by WOOF (0), YIP (1), and BOOF (2).
 * Exact 12-TET tuning with an explosive canine bark transient that locks cleanly onto
 * the played note and blooms into a tuned vocal/harmonic decay (zero idle drone!).
 *   mode 0 — WOOF: warm woody Rhodes/brass-like vocal resonance
 *   mode 1 — YIP:  snappy puppy-marimba harmonic pluck
 *   mode 2 — BOOF: deep closed-muzzle 808 sub-dog bass
 */
static NOINL void bark_core(Voice *v, const Blk *b, f32 *out, int n, int mode)
{
    f32 isr = b->isr, dt = (f32)n * isr;
    f32 k_bite = C.bite, k_zoom = C.zoom, k_cozy = C.cozy, k_wag = C.wag;
    f32 vsc = VEL_FM(v);
    f32 pitch = v->pitch + b->bend;
    f32 sz = mode == 1 ? 0.12f : (mode == 2 ? 0.92f : clampf((72.0f - pitch) * (1.0f / 32.0f), 0.15f, 0.85f));
    f32 small = sat((0.45f - sz) * (1.0f / 0.45f));
    f32 b_dur = (mode == 1 ? 0.088f : (mode == 2 ? 0.155f : 0.130f)) * (0.94f + 0.12f * v->r1);
    f32 b_age = v->s[12], u = b_age / b_dur;
    f32 tail_dec, tail_env, b_env, onset_air, jaw, onset_g;
    f32 flick_up, flick_pre, sw, dp, vib, f0, f_pure;
    f32 vt, muf_sc, f1, f2, f3, tilt_fc, tilt_k, rasp, oq, bite;
    f32 p0, p_body, p_sub, cyc_p, cyc_a, tilt, dc;
    uint32_t cyc;
    Svf sf1, sf2, sf3;
    int i;

    /* Excited hold-repeat barks when ZOOM > 55% */
    if (v->gate && k_zoom > 0.55f) {
        f32 rep_gap = lerpf(0.28f, 0.10f, sat((k_zoom - 0.55f) * (1.0f / 0.45f))) * lerpf(0.75f, 1.18f, sz);
        if (b_age > b_dur + rep_gap) {
            b_age = 0.0f; u = 0.0f;
            v->s[13] += 1.0f;
            v->r1 = rng_f(&v->u[0]);
            v->r2 = rng_f(&v->u[0]);
            v->ph[0] = 0.0f;
        }
    }

    tail_dec = (mode == 1 ? 7.2f : (mode == 2 ? 4.0f : 4.6f)) * (0.85f + 0.35f * k_zoom);
    tail_env = smooth01(b_age * 24.0f) * exp2fx(-b_age * tail_dec);

    /* Completely silent once the tuned decay finishes (zero drone!) */
    if (tail_env < 0.0005f && u > 1.35f) {
        for (i = 0; i < n; i++)
            out[i] = 0.0f;
        v->s[12] = b_age + dt;
        return;
    }

    /* 1. Musical canine pitch: fast upward bark flick, then LOCKS cleanly on 0.0 st! */
    sw = 0.65f + 0.70f * minf(k_zoom * 1.4f, 1.0f);
    flick_up = smooth01(u * 7.0f) * (1.0f - smooth01((u - 0.16f) * 3.2f));
    flick_pre = -1.2f * (1.0f - smooth01(u * 9.0f));
    dp = (flick_pre + (mode == 1 ? 2.4f : (mode == 2 ? 1.5f : 2.0f)) * flick_up) * sw;
    vib = smooth01((b_age - 0.08f) * 5.0f) * (0.04f + 0.22f * k_wag) * tsin(v->ph[4]);

    /* Exact 12-TET tuning across the keyboard! */
    f0 = mtof(clampf(pitch + dp + vib, 24.0f, 100.0f));
    f_pure = mtof(clampf(pitch + vib, 24.0f, 100.0f));

    /* 2. Canine vocal-tract formants tracking gently with note pitch */
    b_env = (u < 1.35f) ? (smooth01((u - 0.01f) * 18.0f) * exp2fx(-maxf(0.0f, u - 0.12f) * 4.8f)
                           * (1.0f - smooth01((u - 0.80f) * 5.0f))) : 0.0f;
    onset_air = (u < 0.7f) ? (smooth01(u * 38.0f) * exp2fx(-u * 18.0f) * (mode == 1 ? 0.24f : 0.75f)) : 0.0f;
    jaw = (u < 1.3f) ? (smooth01(u * 6.5f) * (1.0f - 0.65f * smooth01((u - 0.28f) * 1.8f))) : 0.35f;
    onset_g = (u < 0.6f) ? (1.0f - smooth01(u * 5.0f)) : 0.0f;

    vt = clampf(exp2fx((pitch - 60.0f) * (1.0f / 42.0f)), 0.72f, 1.40f);
    muf_sc = exp2fx(-maxf(0.0f, k_cozy - 0.15f) * 0.85f) * (mode == 2 ? 0.58f : 1.0f);

    f1 = clampf(lerpf(lerpf(420.0f, 250.0f, sz), lerpf(860.0f, 510.0f, sz), jaw) * vt * muf_sc, 150.0f, 2000.0f);
    f2 = clampf((lerpf(lerpf(980.0f, 500.0f, sz), lerpf(1620.0f, 960.0f, sz), jaw)
                 + small * onset_g * 720.0f) * vt * muf_sc, 340.0f, 4200.0f);
    f3 = clampf(lerpf(2550.0f, 1650.0f, sz) * vt * muf_sc, 900.0f, 6200.0f);

    svf_set(&sf1, f1, 2.8f + 0.6f * jaw, isr);
    svf_set(&sf2, f2, 3.4f + 0.8f * jaw, isr);
    svf_set(&sf3, f3, 2.5f, isr);

    tilt_fc = clampf(lerpf(3600.0f, 1300.0f, sz) * (0.68f + 0.50f * jaw) * muf_sc, 380.0f, 6000.0f);
    tilt_k = onepole_k(1.0f / (H1_TAU * tilt_fc), b->sr);

    rasp = clampf((mode == 1 ? 0.14f : (mode == 2 ? 0.34f : 0.28f)) + 0.52f * k_bite, 0.10f, 1.15f);
    oq = clampf(lerpf(0.54f, 0.66f, sz) - 0.14f * jaw, 0.36f, 0.72f);
    bite = clampf((0.85f + 0.45f * k_bite) * vsc, 0.25f, 1.35f);

    p0 = v->ph[0]; p_body = v->ph[1]; p_sub = v->ph[2];
    cyc_p = v->s[8] > 0.5f ? v->s[8] : 1.0f;
    cyc_a = v->s[9] > 0.2f ? v->s[9] : 1.0f;
    tilt = v->s[10]; dc = v->s[11];
    cyc = v->u[1];

    for (i = 0; i < n; i++) {
        f32 nz = noise_s(&v->u[0]);
        f32 d0 = clampf(f0 * cyc_p * isr, 0.0005f, 0.38f);
        f32 dpure = clampf(f_pure * isr, 0.0005f, 0.42f);
        f32 open_g = 0.0f, glot, b_src, tract_in, lo1, bp1, lo2, bp2, lo3, bp3, vocal, body, x;

        glot = dog_glottal(p0, oq, bite, &open_g) * cyc_a;
        b_src = glot * (b_env * 1.18f + tail_env * 0.46f)
              + nz * (0.14f + 0.42f * rasp) * (0.25f + 0.75f * open_g) * b_env
              + nz * onset_air * 0.48f;

        tilt += (b_src - tilt) * tilt_k;
        tract_in = tilt * 0.86f + b_src * 0.20f;

        SVF_TICK(sf1, &v->s[0], tract_in, lo1, bp1);
        SVF_TICK(sf2, &v->s[2], tract_in * 0.62f + bp1 * 0.50f, lo2, bp2);
        SVF_TICK(sf3, &v->s[4], tract_in, lo3, bp3);

        vocal = (lo1 * (0.30f + 0.45f * sz) + bp1 * 1.05f + bp2 * 1.02f + bp3 * 0.28f) * 0.50f;

        if (mode == 0) {
            /* WOOF: warm woody Rhodes/brass-like vocal resonance */
            body = (tsin(p_body) * 0.64f + 0.24f * tsin(p_body * 2.0f) * tail_env
                    + 0.10f * tsin(p_body * 3.0f) * b_env) * tail_env * 0.52f;
        } else if (mode == 1) {
            /* YIP: crisp sparkling puppy-marimba harmonic ring */
            body = (tsin(p_body) * 0.58f + 0.32f * tsin(p_body * 2.0f) * tail_env
                    + 0.16f * tsin(p_body * 4.0f) * b_env) * tail_env * 0.56f;
        } else {
            /* BOOF: fat 808 sub-dog bass fundamental + warm octave */
            body = (tsin(p_sub) * 0.72f + 0.22f * tsin(p_body)) * tail_env * 0.72f;
        }

        x = vocal * 0.86f + body;
        x = softclip((x + 0.06f * x * x) * (1.16f + 0.40f * k_bite));
        dc += (x - dc) * 0.002f;
        out[i] = (x - dc) * 0.88f * vsc;

        p0 += d0;
        if (p0 >= 1.0f) {
            f32 alt;
            p0 -= 1.0f;
            cyc++;
            alt = (cyc & 1u) ? 1.0f : -1.0f;
            /* Tight pitch jitter (±2.5%) keeps melodies in tune; shimmer keeps canine throat rasp! */
            cyc_p = clampf(1.0f + rng_s(&v->u[0]) * (0.014f + 0.028f * rasp * b_env), 0.94f, 1.06f);
            cyc_a = clampf(1.0f + (rng_s(&v->u[0]) * 0.16f + alt * 0.24f * rasp) * b_env, 0.42f, 1.48f);
        }
        p_body += dpure; if (p_body >= 1.0f) p_body -= 1.0f;
        p_sub += dpure * 0.5f; if (p_sub >= 1.0f) p_sub -= 1.0f;
    }

    v->ph[0] = p0; v->ph[1] = p_body; v->ph[2] = p_sub;
    v->ph[4] = fractf(v->ph[4] + (5.2f + 2.5f * k_wag) * dt);
    v->s[8] = cyc_p; v->s[9] = cyc_a; v->s[10] = tilt; v->s[11] = dc;
    v->s[12] = b_age + dt;
    v->u[1] = cyc;
}

/* Algo 2 — HOWL: singing husky / timber wolf "AWOOOO!" (melodic sustained vocal-tract synth) */
static NOINL void howl_render(Voice *v, const Blk *b, f32 *out, int n)
{
    f32 isr = b->isr, dt = (f32)n * isr, vsc = VEL_FM(v);
    f32 k_bite = C.bite, k_zoom = C.zoom, k_cozy = C.cozy, k_wag = C.wag;
    f32 scoop_rate = 3.2f + 5.5f * k_zoom;
    f32 scoop = -(4.5f + 3.5f * k_zoom) * exp2fx(-v->age * scoop_rate);
    f32 vib_env = smooth01((v->age - 0.12f) * 3.0f);
    f32 vib = vib_env * (0.12f + 0.45f * k_wag) * tsin(v->ph[4]);
    f32 pitch = v->pitch + b->bend + scoop + vib;
    f32 f0 = mtof(pitch);
    /* Jaw starts slightly open ("A-W") and rounds into a warm hollow "OOOO" */
    f32 round = smooth01(v->age * (2.5f + 2.5f * k_zoom));
    f32 vt = clampf(exp2fx((pitch - 60.0f) * (1.0f / 36.0f)), 0.72f, 1.45f);
    f32 muf_sc = exp2fx(-maxf(0.0f, k_cozy - 0.15f) * 0.85f);
    f32 f1 = clampf(lerpf(520.0f, 340.0f, round) * vt * muf_sc, 190.0f, 1400.0f);
    f32 f2 = clampf(lerpf(1180.0f, 740.0f, round) * vt * muf_sc, 450.0f, 2800.0f);
    f32 f3 = clampf(2350.0f * vt * muf_sc, 1100.0f, 5200.0f);
    f32 att = smooth01(v->age * (5.5f + 4.5f * k_zoom));
    f32 breath = (0.08f + 0.28f * k_bite) * (0.4f + 0.6f * (1.0f - round)) * att;
    f32 p0 = v->ph[0], psub = v->ph[1], tilt = v->s[10], dc = v->s[11];
    f32 tilt_k = onepole_k(1.0f / (H1_TAU * clampf(1800.0f * vt * muf_sc, 500.0f, 4000.0f)), b->sr);
    Svf sf1, sf2, sf3;
    int i;

    svf_set(&sf1, f1, 4.2f, isr);
    svf_set(&sf2, f2, 4.8f, isr);
    svf_set(&sf3, f3, 3.0f, isr);

    for (i = 0; i < n; i++) {
        f32 nz = noise_s(&v->u[0]);
        f32 d0 = clampf(f0 * (1.0f + 0.012f * k_bite * tsin(psub)) * isr, 0.0005f, 0.38f);
        f32 open_g = 0.0f, glot, raw_src, lo1, bp1, lo2, bp2, lo3, bp3, x;

        glot = dog_glottal(p0, 0.68f - 0.12f * k_bite, 0.35f + 0.55f * k_bite, &open_g);
        raw_src = glot * (1.0f + 0.16f * k_bite * tsin(psub)) + nz * breath * (0.4f + 0.6f * open_g);
        tilt += (raw_src - tilt) * tilt_k;

        SVF_TICK(sf1, &v->s[0], tilt, lo1, bp1);
        SVF_TICK(sf2, &v->s[2], tilt * 0.65f + bp1 * 0.45f, lo2, bp2);
        SVF_TICK(sf3, &v->s[4], tilt, lo3, bp3);

        x = (lo1 * 0.48f + bp1 * 0.95f + bp2 * 0.58f + bp3 * 0.16f) * 0.55f * att;
        x = softclip(x * (1.15f + 0.45f * k_bite));
        dc += (x - dc) * 0.002f;
        out[i] = (x - dc) * 0.85f * vsc;

        p0 += d0; if (p0 >= 1.0f) p0 -= 1.0f;
        psub += d0 * 0.5f; if (psub >= 1.0f) psub -= 1.0f;
    }

    v->ph[0] = p0; v->ph[1] = psub;
    v->ph[4] = fractf(v->ph[4] + (4.5f + 2.6f * k_wag) * dt);
    v->s[10] = tilt; v->s[11] = dc;
}

/* Algo 1 — GROWL: playful tug-of-war sustained vocal-fold rumble bass ("GRRRRRR...") */
static NOINL void growl_render(Voice *v, const Blk *b, f32 *out, int n)
{
    f32 isr = b->isr, dt = (f32)n * isr, vsc = VEL_FM(v);
    f32 k_bite = C.bite, k_zoom = C.zoom, k_cozy = C.cozy, k_wag = C.wag;
    f32 pitch = v->pitch + b->bend - 12.0f;
    f32 f0 = mtof(clampf(pitch, 28.0f, 68.0f));
    f32 bite_att = exp2fx(-v->age * 16.0f);       /* playful snarl snap right on attack */
    f32 rat_hz = (20.0f + 22.0f * k_zoom) * (0.9f + 0.2f * v->r1);
    f32 muf_sc = exp2fx(-maxf(0.0f, k_cozy - 0.10f) * 0.95f);
    f32 f1 = clampf((230.0f + 120.0f * bite_att + 60.0f * k_bite) * muf_sc, 130.0f, 900.0f);
    f32 f2 = clampf((620.0f + 340.0f * bite_att + 220.0f * k_bite) * muf_sc, 320.0f, 2200.0f);
    f32 p0 = v->ph[0], psub = v->ph[1], prat = v->ph[3], pwag = v->ph[4];
    f32 drat = rat_hz * isr, dc = v->s[11];
    Svf sf1, sf2;
    int i;

    svf_set(&sf1, f1, 2.5f + 1.0f * k_bite, isr);
    svf_set(&sf2, f2, 3.0f + 1.2f * k_bite, isr);

    for (i = 0; i < n; i++) {
        f32 nz = noise_s(&v->u[0]);
        /* Rattle wave: sharp vocal-tract flap creating the "R-R-R-R" growl purr */
        f32 r_sin = tsin(prat);
        f32 rattle = 0.42f + 0.58f * (0.5f + 0.5f * r_sin) * (0.5f + 0.5f * r_sin);
        f32 d0 = clampf(f0 * (1.0f + 0.06f * r_sin + 0.025f * k_wag * tsin(pwag)) * isr, 0.0004f, 0.30f);
        f32 open_g = 0.0f, glot, raw_src, lo1, bp1, lo2, bp2, x;

        glot = dog_glottal(p0, 0.62f, 0.55f + 0.65f * k_bite, &open_g);
        raw_src = (glot * 1.15f + 0.48f * tsin(psub) + nz * (0.20f + 0.38f * k_bite + 0.35f * bite_att) * (0.3f + 0.7f * open_g)) * rattle;

        SVF_TICK(sf1, &v->s[0], raw_src, lo1, bp1);
        SVF_TICK(sf2, &v->s[2], raw_src * 0.6f + bp1 * 0.5f, lo2, bp2);

        x = (lo1 * 0.65f + bp1 * 0.90f + bp2 * (0.65f + 0.45f * k_bite)) * 0.55f;
        x = softclip((x + 0.12f * x * x) * (1.45f + 1.15f * k_bite));
        dc += (x - dc) * 0.002f;
        out[i] = (x - dc) * 0.85f * vsc;

        p0 += d0; if (p0 >= 1.0f) p0 -= 1.0f;
        psub += d0 * 0.5f; if (psub >= 1.0f) psub -= 1.0f;
        prat += drat; if (prat >= 1.0f) prat -= 1.0f;
    }

    v->ph[0] = p0; v->ph[1] = psub; v->ph[3] = prat;
    v->ph[4] = fractf(pwag + (3.5f + 3.0f * k_wag) * dt);
    v->s[11] = dc;
}

/* Algo 5 — SQUEAK: rubber squeaky toy (squeeze chirp on press + optional re-inflate squeak on release!) */
static NOINL void squeak_render(Voice *v, const Blk *b, f32 *out, int n, f32 pitch_in, int allow_reinflate)
{
    f32 isr = b->isr, dt = (f32)n * isr, vsc = VEL_FM(v);
    f32 k_bite = C.bite, k_zoom = C.zoom, k_cozy = C.cozy, k_wag = C.wag;
    f32 b_age = v->s[12];
    int reinflate = (int)v->ph[5];
    f32 dur, u, env, dp, f0, res_fc, p0, p1, dc, air;
    Svf sres;
    int i;

    /* On key release (when ZOOM > 35%), trigger the cute toy re-inflate "squee-oop!" */
    if (allow_reinflate && v->s[13] > 0.5f && !v->gate) {
        v->s[13] = 0.0f;
        if (k_zoom > 0.35f) {
            b_age = 0.0f;
            reinflate = 1;
            v->ph[5] = 1.0f;
        }
    }

    dur = (reinflate ? 0.095f : (0.14f + 0.09f * (1.0f - k_zoom))) * (0.92f + 0.16f * v->r1);
    u = b_age / dur;
    if (u > 1.25f) {
        for (i = 0; i < n; i++)
            out[i] = 0.0f;
        v->s[12] = b_age + dt;
        return;
    }

    env = smooth01(u * 14.0f) * exp2fx(-maxf(0.0f, u - 0.14f) * 4.5f) * (1.0f - smooth01((u - 0.85f) * 5.0f));
    if (reinflate) env *= 0.62f;

    /* Rubber reed squeeze contour: quick upward chirp + gentle sag; reinflate sweeps upward */
    if (reinflate)
        dp = lerpf(-2.0f, 4.5f, smooth01(u * 1.4f));
    else
        dp = (-3.0f + (5.2f + 3.0f * k_zoom) * smooth01(u * 6.5f) - (3.5f + 2.0f * k_zoom) * smooth01((u - 0.25f) * 1.8f));

    f0 = mtof(clampf(pitch_in + 12.0f + dp + 0.45f * k_wag * tsin(v->ph[4]), 52.0f, 102.0f));
    res_fc = clampf(f0 * (2.2f + 1.2f * k_bite) * exp2fx(-k_cozy * 1.1f), 900.0f, 6800.0f);
    svf_set(&sres, res_fc, 2.4f + 1.6f * k_bite, isr);

    p0 = v->ph[0]; p1 = v->ph[1]; dc = v->s[11];
    air = (0.08f + 0.14f * k_bite) * smooth01(u * 20.0f);   /* (once a block: u does not move in the loop) */
    for (i = 0; i < n; i++) {
        f32 d0 = minf(f0 * isr, 0.42f);
        f32 nz = noise_s(&v->u[0]);
        /* Free-reed rubber buzz (narrow pulse + slight FM squawk + valve air) */
        f32 reed = pulse_bl(p0, d0, 0.24f + 0.10f * k_cozy) * 0.55f
                 + tsin(p0 + (0.28f + 0.55f * k_bite) * env * tsin(p1)) * 0.70f
                 + nz * air;
        f32 lo, bp, x;
        SVF_TICK(sres, &v->s[0], reed * env, lo, bp);
        x = (reed * env * 0.35f + bp * 0.72f + lo * 0.28f) * 0.72f;
        x = softclip(x * (1.15f + 0.35f * k_bite));
        dc += (x - dc) * 0.003f;
        out[i] = (x - dc) * 0.90f * vsc;

        p0 += d0; if (p0 >= 1.0f) p0 -= 1.0f;
        p1 += d0 * 2.01f; if (p1 >= 1.0f) p1 -= 1.0f;
    }

    v->ph[0] = p0; v->ph[1] = p1;
    v->ph[4] = fractf(v->ph[4] + (9.0f + 5.0f * k_wag) * dt);
    v->s[11] = dc;
    v->s[12] = b_age + dt;
}

/* Algo 6 — WAVE: 80s new wave techno synth drone layered with legit dog barks & canine overtones!
 * Hold keys for a lush detuned Juno/Prophet PWM synth bed pulsing in tempo with subtle canine-formant
 * overtones while unmistakable, punchy dog barks groove over the top.
 *   K1 BITE   resonant 80s analog filter sparkle & fierce dog bark rasp
 *   K2 ZOOM   techno pulse depth & syncopated tempo-synced dog barks while held
 *   K3 COZY   warm analog filter & closed-muzzle darkness
 *   K4 WAG    80s chorus detune & stereo shimmer
 */
static NOINL void wave_render(Voice *v, const Blk *b, f32 *out, int n)
{
    f32 isr = b->isr, dt = (f32)n * isr, vsc = VEL_FM(v);
    f32 k_bite = C.bite, k_zoom = C.zoom, k_cozy = C.cozy, k_wag = C.wag;
    f32 pitch = v->pitch + b->bend;
    f32 f_syn = mtof(pitch);
    f32 det = 1.0f + 0.0045f + 0.015f * k_wag;
    f32 d0 = minf(f_syn * isr, 0.42f);
    f32 d1 = minf(f_syn * det * isr, 0.42f);
    f32 dsub = d0 * 0.5f;

    /* Tempo-synced 80s techno pulse (8th notes at b->bpm) */
    f32 bps = clampf(b->bpm, 60.0f, 200.0f) * (1.0f / 60.0f);
    f32 p_clk = v->ph[4];
    f32 clk_next = p_clk + bps * 2.0f * dt;
    f32 pulse_wave = 0.5f + 0.5f * tsin(p_clk - 0.25f);
    f32 pulse_env = 1.0f - (0.14f + 0.56f * k_zoom) * (1.0f - pulse_wave * pulse_wave);

    /* Re-trigger rhythmic dog barks over the 80s drone while held!
     * Low-mid ZOOM: bark every 2 beats; high ZOOM: funky syncopated "WOOF ... ARF-ARF!" */
    f32 b_age = v->s[12];
    if (clk_next >= 1.0f) {
        clk_next -= (f32)(int)clk_next;
        v->s[13] += 1.0f;
        if (v->gate && k_zoom > 0.15f) {
            int step = (int)v->s[13] & 7;
            int fire = (step == 0 || step == 4);
            if (k_zoom > 0.58f && step == 3) fire = 1;  /* syncopated double-bark! */
            if (k_zoom > 0.82f && step == 7) fire = 1;
            if (fire) {
                b_age = 0.0f;
                v->r1 = rng_f(&v->u[0]);
                v->r2 = rng_f(&v->u[0]);
                v->ph[5] = 0.0f;
            }
        }
    }

    /* 80s Juno PWM & resonant lowpass filter */
    f32 pw = 0.50f + (0.14f + 0.28f * k_wag) * tsin(v->ph[3]);
    f32 muf_sc = exp2fx(-k_cozy * 2.1f);
    f32 syn_fc = clampf((380.0f + 2200.0f * k_bite + 1850.0f * pulse_wave * k_zoom
                         + 2200.0f * exp2fx(-v->age * 5.0f)) * muf_sc * (0.65f + 0.45f * vsc),
                        160.0f, 9500.0f);
    Svf sf_syn, sf1, sf2, sf3;
    svf_set(&sf_syn, syn_fc, 1.4f + 2.5f * k_bite, isr);

    /* Full 3-formant canine bark + subtle canine-formant overtone resonator on the 80s bed */
    f32 sz = clampf((74.0f - pitch) * (1.0f / 32.0f), 0.0f, 1.0f);
    f32 small = sat((0.45f - sz) * (1.0f / 0.45f));
    f32 b_dur = lerpf(0.095f, 0.185f, sz) * (0.92f + 0.16f * v->r1);
    f32 u = b_age / b_dur;
    int do_bark = u <= 1.25f;
    f32 b_env = 0.0f, b_f0 = f_syn, b_rasp = 0.0f, b_end = 0.0f;
    f32 onset_air = 0.0f, tail_air = 0.0f, jaw = 0.25f + 0.35f * pulse_wave;
    f32 fm_sc = exp2fx(-maxf(0.0f, k_cozy - 0.15f) * 0.85f);
    f32 tilt_k;

    if (do_bark) {
        f32 rise = smooth01(u * 5.4f);
        f32 fall = smooth01((u - 0.18f) * 1.55f);
        f32 dp = -1.4f + lerpf(3.4f, 4.0f, sz) * rise - lerpf(3.8f, 5.6f, sz) * fall;
        f32 p_eff = pitch;
        if (p_eff < 44.0f) p_eff = 44.0f + (p_eff - 44.0f) * 0.45f;
        if (p_eff > 74.0f) p_eff = 74.0f + (p_eff - 74.0f) * 0.48f;
        b_f0 = mtof(p_eff + dp);
        jaw = smooth01(u * 6.0f) * (1.0f - 0.80f * smooth01((u - 0.26f) * 1.60f));
        b_env = smooth01((u - 0.012f) * 15.0f) * exp2fx(-maxf(0.0f, u - 0.13f) * lerpf(4.8f, 3.6f, sz))
              * (1.0f - smooth01((u - 0.70f) * 4.8f));
        b_end = 1.0f - smooth01((u - 0.90f) * 5.0f);
        onset_air = smooth01(u * 38.0f) * exp2fx(-u * 16.0f) * lerpf(0.28f, 0.95f, sz);
        tail_air = smooth01((u - 0.46f) * 5.0f) * exp2fx(-maxf(0.0f, u - 0.54f) * 8.5f) * lerpf(0.18f, 0.65f, sz);
        b_rasp = clampf(lerpf(0.22f, 0.78f, sz) + 0.55f * k_bite, 0.14f, 1.30f);
    }

    {
        f32 onset_g = do_bark ? (1.0f - smooth01(u * 4.8f)) : 0.0f;
        f32 f1 = clampf(lerpf(lerpf(420.0f, 245.0f, sz), lerpf(890.0f, 515.0f, sz), jaw) * fm_sc, 150.0f, 2000.0f);
        f32 f2 = clampf((lerpf(lerpf(980.0f, 490.0f, sz), lerpf(1640.0f, 980.0f, sz), jaw)
                         + small * onset_g * 780.0f) * fm_sc, 340.0f, 4300.0f);
        f32 f3 = clampf(lerpf(lerpf(2650.0f, 1620.0f, sz), lerpf(3500.0f, 2220.0f, sz), jaw) * fm_sc, 950.0f, 6600.0f);
        f32 tilt_fc = clampf(lerpf(3600.0f, 1200.0f, sz) * (0.68f + 0.52f * jaw) * fm_sc, 400.0f, 5800.0f);
        svf_set(&sf1, f1, lerpf(3.2f, 2.3f, sz) + 0.7f * jaw, isr);
        svf_set(&sf2, f2, lerpf(3.8f, 2.7f, sz) + 0.9f * jaw, isr);
        svf_set(&sf3, f3, 2.5f, isr);
        tilt_k = onepole_k(1.0f / (H1_TAU * tilt_fc), b->sr);
    }

    {
        f32 p0 = v->ph[0], p1 = v->ph[1], psub = v->ph[2], pb = v->ph[5];
        f32 cyc_p = v->s[8] > 0.5f ? v->s[8] : 1.0f;
        f32 cyc_a = v->s[9] > 0.2f ? v->s[9] : 1.0f;
        f32 tilt = v->s[10], dc = v->s[11];
        uint32_t cyc = v->u[1];
        f32 syn_att = smooth01(v->age * 16.0f);
        f32 oq = clampf(lerpf(0.52f, 0.66f, sz) - 0.15f * jaw, 0.35f, 0.72f);
        f32 bite_g = clampf((1.05f - sz * 0.62f + 0.38f * k_bite) * vsc, 0.25f, 1.35f);
        int i;

        for (i = 0; i < n; i++) {
            f32 nz = noise_s(&v->u[0]);
            /* 1. Lush 80s new wave detuned saw + PWM pulse + analog sub drone */
            f32 s_raw = saw_bl(p0, d0) * 0.52f + pulse_bl(p1, d1, pw) * 0.45f
                      + (tsin(psub) * 0.45f + pulse_bl(psub, dsub, 0.5f) * 0.18f);
            f32 slo, sbp, syn_x, bsrc = 0.0f, tract_in, lo1, bp1, lo2, bp2, lo3, bp3, dog_x, x;
            SVF_TICK(sf_syn, &v->s[0], s_raw, slo, sbp);
            syn_x = (slo * 0.85f + sbp * (0.20f + 0.35f * k_bite)) * pulse_env * syn_att;

            /* 2. Legitimate canine vocal-tract bark + subtle vocoded dog-formant synth overtones */
            if (do_bark) {
                f32 db = clampf(b_f0 * cyc_p * isr, 0.0005f, 0.35f);
                f32 open_g = 0.0f, glot, turb, growl;
                glot = dog_glottal(pb, oq, bite_g, &open_g) * cyc_a;
                turb = nz * (0.22f + 0.85f * open_g) * (lerpf(0.18f, 0.65f, sz) + 0.40f * k_bite) * b_env;
                growl = 1.0f + 0.40f * b_rasp * tsin(pb * 0.5f);
                bsrc = (glot * b_env * growl * 1.40f) + turb + nz * (onset_air * 0.55f + tail_air * 0.30f);

                pb += db;
                if (pb >= 1.0f) {
                    f32 alt;
                    pb -= 1.0f;
                    cyc++;
                    alt = (cyc & 1u) ? 1.0f : -1.0f;
                    cyc_p = clampf(1.0f + rng_s(&v->u[0]) * (0.035f + 0.085f * b_rasp) + alt * 0.038f * b_rasp, 0.76f, 1.28f);
                    cyc_a = clampf(1.0f + rng_s(&v->u[0]) * (0.12f + 0.20f * b_rasp) + alt * (0.14f + 0.26f * b_rasp), 0.36f, 1.55f);
                }
            }
            /* Feed a subtle slice of the 80s synth into the canine formants so the drone carries
             * living dog-bark vowel overtones even between bark hits! */
            bsrc += s_raw * (0.16f + 0.20f * pulse_wave * k_bite) * syn_att;
            tilt += (bsrc - tilt) * tilt_k;
            tract_in = tilt * 0.86f + bsrc * 0.20f;

            SVF_TICK(sf1, &v->s[2], tract_in, lo1, bp1);
            SVF_TICK(sf2, &v->s[4], tract_in * 0.62f + (lo1 * 0.42f + bp1 * 0.58f) * 0.55f, lo2, bp2);
            SVF_TICK(sf3, &v->s[6], tract_in, lo3, bp3);

            dog_x = (lo1 * (0.28f + 0.50f * sz) + bp1 * (1.10f + 0.30f * sz)
                   + bp2 * (1.12f + 0.22f * small) + bp3 * (0.34f + 0.22f * small)) * 0.52f;
            /* Gate cleanly to bark envelope + subtle synth-overtone bed */
            dog_x *= (do_bark ? (0.24f + 0.88f * b_end) : 0.24f);

            /* Duck the drone slightly during each bark so the dog punches right out front */
            x = syn_x * (0.56f - 0.26f * b_env) + dog_x * 1.28f;
            x = softclip((x + 0.06f * x * x) * (1.18f + 0.38f * k_bite));
            dc += (x - dc) * 0.002f;
            out[i] = (x - dc) * 0.88f * vsc;

            p0 += d0; if (p0 >= 1.0f) p0 -= 1.0f;
            p1 += d1; if (p1 >= 1.0f) p1 -= 1.0f;
            psub += dsub; if (psub >= 1.0f) psub -= 1.0f;
        }

        v->ph[0] = p0; v->ph[1] = p1; v->ph[2] = psub; v->ph[5] = pb;
        v->ph[3] = fractf(v->ph[3] + (0.55f + 1.35f * k_wag) * dt);
        v->ph[4] = clk_next;
        v->s[8] = cyc_p; v->s[9] = cyc_a; v->s[10] = tilt; v->s[11] = dc;
        v->s[12] = b_age + dt;
        v->u[1] = cyc;
    }
}

/* Algo 7 — MEOW: sad, melodic singing cat ("m-EEE-aa-ooow...")!
 * Expressive "M -> EE -> AE -> AA -> OO" formant glide with plaintive upward cry,
 * sad musical droop right into the played note, and tender feline cry-quiver vibrato.
 *   K1 BITE   sweet silky sad kitten (0%) -> emotional raspy alley-cat yowl (100%)
 *   K2 ZOOM   mournful slow drawl (0%) -> quick dramatic "mEOW!" (100%)
 *   K3 COZY   cozy warm blanket softness
 *   K4 WAG    tender cry-quiver vibrato & stereo drift
 */
static NOINL void meow_render(Voice *v, const Blk *b, f32 *out, int n)
{
    f32 isr = b->isr, dt = (f32)n * isr, vsc = VEL_FM(v);
    f32 k_bite = C.bite, k_zoom = C.zoom, k_cozy = C.cozy, k_wag = C.wag;
    /* Meow glide duration: slow heartbreaking drawl at low ZOOM, quicker cry at high ZOOM */
    f32 dur = lerpf(0.76f, 0.28f, k_zoom) * (0.94f + 0.12f * v->r1);
    f32 u = minf(v->age / dur, 1.0f);

    /* 1. Sad melodic pitch contour:
     *    "m-" starts -1.6 st below -> rises pleadingly to +1.7..+2.4 st on "EEE" ->
     *    sighs down cleanly onto the played note, with a tiny mournful drift if held! */
    f32 cry_up = smooth01(u * 4.2f);
    f32 cry_dn = smooth01((u - 0.22f) * 1.45f);
    f32 hold_sigh = -0.35f * smooth01((v->age - dur * 0.85f) * 0.9f);
    f32 cry_amt = 0.72f + 0.58f * k_zoom;
    f32 vib_env = smooth01((v->age - 0.10f) * 3.8f);
    f32 vib_s = tsin(v->ph[4]);
    f32 vib = vib_env * (0.10f + 0.36f * k_wag) * vib_s;
    f32 dp = (-1.6f + (3.3f + 0.8f * k_zoom) * cry_up - (1.7f + 0.8f * k_zoom) * cry_dn) * cry_amt + hold_sigh + vib;

    f32 pitch = v->pitch + b->bend;
    f32 f0 = mtof(clampf(pitch + dp, 34.0f, 96.0f));

    /* 2. Feline vowel formant glide: "M" (nasal) -> "EE/AE" (high F2 cry!) -> "AA/OO" (sad close) */
    /* Nasal onset ("m-"): closed 0..0.12, blooms into open meow */
    f32 m_open = smooth01(u * 6.5f);
    /* "EE" peak around u = 0.24, then slowly rounds into mournful "AA -> OO" by u = 1.0 */
    f32 ee_peak = smooth01(u * 5.2f) * (1.0f - smooth01((u - 0.24f) * 1.45f));
    /* Vocal tract scales naturally from sad deep tomcat (low keys) to tender kitten (high keys) */
    f32 vt = clampf(exp2fx((pitch - 64.0f) * (1.0f / 32.0f)), 0.70f, 1.38f);
    f32 muf_sc = exp2fx(-maxf(0.0f, k_cozy - 0.10f) * 0.90f);

    /* F1: nasal 340 -> open "EE/AE" 740 -> sad "OO/AA" 450 Hz */
    f32 f1 = lerpf(340.0f, lerpf(450.0f, 740.0f, ee_peak), m_open);
    /* F2: nasal 1100 -> plaintive feline "EEE" 2320 -> mournful falling "OO" 980 Hz! */
    f32 f2 = lerpf(1100.0f, lerpf(980.0f, 2320.0f, ee_peak), m_open);
    /* F3: warm plaintive edge 2500 -> 3350 -> 2300 Hz */
    f32 f3 = lerpf(2500.0f, lerpf(2300.0f, 3350.0f, ee_peak), m_open);

    f1 = clampf(f1 * vt * muf_sc, 190.0f, 2000.0f);
    f2 = clampf(f2 * vt * muf_sc, 460.0f, 4400.0f);
    f3 = clampf(f3 * vt * muf_sc, 1050.0f, 6400.0f);

    Svf sf1, sf2, sf3;
    svf_set(&sf1, f1, 4.2f + 0.9f * ee_peak, isr);
    svf_set(&sf2, f2, 4.8f + 1.2f * ee_peak, isr);
    svf_set(&sf3, f3, 3.3f, isr);

    /* Soft nasal onset bloom + delicate quivering amplitude shimmer + natural gentle fade if held long */
    f32 att = smooth01(v->age * (9.0f + 8.0f * k_zoom));
    f32 nasal_bloom = 0.52f + 0.48f * m_open;
    f32 quiver = 1.0f - vib_env * (0.06f + 0.14f * k_wag) * (0.5f + 0.5f * vib_s);
    f32 long_fade = 0.28f + 0.72f * exp2fx(-maxf(0.0f, v->age - dur * 0.75f) * 0.85f);
    f32 env = att * nasal_bloom * quiver * long_fade;

    /* Warm feline glottal tilt: silky smooth, zero harsh buzz */
    f32 tilt_fc = clampf(lerpf(2200.0f, 4400.0f, ee_peak) * vt * muf_sc, 650.0f, 7500.0f);
    f32 tilt_k = onepole_k(1.0f / (H1_TAU * tilt_fc), b->sr);
    f32 breath_lvl = (0.045f + 0.16f * k_bite) * (0.35f + 0.65f * ee_peak) * att;
    f32 rasp = k_bite * k_bite * 0.45f;

    {
        f32 p0 = v->ph[0], psub = v->ph[1], tilt = v->s[10], dc = v->s[11];
        int i;

        for (i = 0; i < n; i++) {
            f32 nz = noise_s(&v->u[0]);
            f32 d0 = clampf(f0 * (1.0f + 0.018f * rasp * tsin(psub)) * isr, 0.0005f, 0.40f);
            /* Silky, bright harmonic-rich feline voice source */
            f32 voice = saw_bl(p0, d0) * 0.68f + tsin(p0) * 0.42f - 0.18f * tsin(p0 * 2.0f);
            /* Optional alley-cat throat rasp/yowl when BITE is up */
            f32 raw_src = voice * (1.0f + 0.30f * rasp * tsin(psub)) + nz * breath_lvl;
            f32 lo1, bp1, lo2, bp2, lo3, bp3, x;

            tilt += (raw_src - tilt) * tilt_k;
            SVF_TICK(sf1, &v->s[0], tilt, lo1, bp1);
            SVF_TICK(sf2, &v->s[2], tilt * 0.60f + bp1 * 0.50f, lo2, bp2);
            SVF_TICK(sf3, &v->s[4], tilt, lo3, bp3);

            /* Blend F1/F2/F3 with subtle warm nasal chest so "M-EE-AA-OO" sings heartbreakingly clearly */
            x = (lo1 * (0.32f + 0.25f * (1.0f - m_open))
                 + bp1 * 0.92f
                 + bp2 * (0.78f + 0.45f * ee_peak)
                 + bp3 * (0.20f + 0.22f * ee_peak)) * 0.48f * env;
            x = softclip(x * (1.12f + 0.45f * k_bite));
            dc += (x - dc) * 0.002f;
            out[i] = (x - dc) * 0.88f * vsc;

            p0 += d0; if (p0 >= 1.0f) p0 -= 1.0f;
            psub += d0 * 0.5f; if (psub >= 1.0f) psub -= 1.0f;
        }

        v->ph[0] = p0; v->ph[1] = psub;
        v->ph[4] = fractf(v->ph[4] + (5.6f + 2.4f * k_wag) * dt);
        v->s[10] = tilt; v->s[11] = dc;
    }
}

static void cozy_render(Voice *v, const Blk *b, f32 *out, int n)
{
    f32 pitch = v->pitch + b->bend;
    switch (C.algo) {
    default:
    case HA_WOOF:                                /* WOOF: melodic canine Rhodes / bark-keys */
        bark_core(v, b, out, n, 0);
        break;
    case HA_GROWL:                               /* GROWL: playful tug-of-war sustained rumble bass */
        growl_render(v, b, out, n);
        break;
    case HA_HOWL:                                /* HOWL: singing husky / wolf melodic howl */
        howl_render(v, b, out, n);
        break;
    case HA_YIP:                                 /* YIP: melodic puppy-marimba bark pluck */
        bark_core(v, b, out, n, 1);
        break;
    case HA_BOOF:                                /* BOOF: melodic 808 sub-dog bass */
        bark_core(v, b, out, n, 2);
        break;
    case HA_SQUEAK:                              /* SQUEAK: rubber squeaky toy synth */
        squeak_render(v, b, out, n, pitch, 1);
        break;
    case HA_WAVE:                                /* WAVE: 80s new wave techno bark-drone */
        wave_render(v, b, out, n);
        break;
    case HA_MEOW:                                /* MEOW: sad, melodic cat meowing */
        meow_render(v, b, out, n);
        break;
    }
}

static void cozy_post(const Blk *b, f32 *l, f32 *r, int n)
{
    /* Clean, ZERO-drone cozy room warmth + subtle tail-wag stereo motion */
    f32 cut = 16000.0f * exp2fx(-C.cozy * 3.8f);
    f32 k = onepole_k(1.0f / (H1_TAU * cut), b->sr);
    f32 depth = C.wag * ((C.algo == HA_GROWL || C.algo == HA_HOWL || C.algo == HA_WAVE || C.algo == HA_MEOW) ? 0.42f : 0.22f);
    f32 tl = 1.0f - depth * (0.5f + 0.5f * C.trem);
    f32 tr = 1.0f - depth * (0.5f - 0.5f * C.trem);
    int i;
    for (i = 0; i < n; i++) {
        l[i] *= tl;
        r[i] *= tr;
        lp_l[0] += (l[i] - lp_l[0]) * k; lp_l[1] += (lp_l[0] - lp_l[1]) * k;
        lp_r[0] += (r[i] - lp_r[0]) * k; lp_r[1] += (lp_r[0] - lp_r[1]) * k;
        l[i] = lp_l[1];
        r[i] = lp_r[1];
    }
}

/* ---- picture: HERMOSA — two bigger short-haired dogs in a cozy living room -------------- */
#define WIN_Y0 36.0f
#define WIN_Y1 96.0f
#define FLOOR_Y 132.0f
#define GROUND_MIN 154.0f
#define GROUND_MAX 218.0f
#define NTOY 3
#define NPART 18
#define NTREAT 8
#define NBUB 6

enum {
    D_IDLE, D_CHASE, D_PLAYBOW, D_WRESTLE, D_TUG,
    D_ZOOM, D_HOWL, D_SQUIRREL, D_NAP, D_CELEB
};
enum {
    P_DUST, P_HEART, P_STAR, P_CONFETTI, P_Z, P_NOTE, P_SQUEAK, P_SPLASH
};
enum { T_PLUSH, T_SHOE, T_SOCK };

typedef struct Dog {
    f32 x, y, vx, vy, z, vz;
    f32 dir, tx, ty;
    f32 run_ph, wag_ph;
    f32 ear_flop, ear_v, tilt, tilt_v;
    f32 bark_t, happy_t, state_t, blink_t, nap_t, circle_t;
    int state, toy_idx;          /* toy_idx: -1 none, else 0..NTOY-1 */
} Dog;

typedef struct Toy {
    f32 x, y, z, vx, vy, vz, rot, vrot, squeak;
    int holder;                  /* -1 free, 0 dog0, 1 dog1, 2 tug-of-war */
    f32 tug_x, tug_v;
} Toy;

typedef struct Part {
    f32 x, y, vx, vy, age, life, sz;
    uint8_t kind;
} Part;

typedef struct Treat {
    f32 x, y, z, vx, vy, vz;
    uint8_t active;
} Treat;

typedef struct Bub {
    f32 x, y, r, ph, vy;
    uint8_t on;
} Bub;

static Dog dogs[2];
static Toy toys[NTOY];
static int active_toy;           /* which toy (0 plush, 1 shoe, 2 sock) is currently the focus */
static Part parts[NPART];
static Treat treats[NTREAT];
static Bub bubs[NBUB];

static uint32_t seen_notes, seen_hand;
static f32 quiet_t, excite, sway_a, sway_v, cur_c;
static f32 hold1_t;
static f32 tumble_t, tumble_x, tumble_y;
static f32 bday_t;
static int bday_hist[6], bday_n;
static f32 sq_t, sq_x, sq_dir;
static int rise_n, rise_last;
static f32 fast_t, bowl_splash;
static f32 jar_x, jar_y, jar_v, jar_t, jar_p, jar_idle;
static int jar_done;

static f32 hsh(uint32_t n)
{
    n = (n ^ 61u) ^ (n >> 16);
    n *= 9u;
    n ^= n >> 4;
    n *= 0x27d4eb2du;
    n ^= n >> 15;
    return (f32)(n & 0xFFFFu) * (1.0f / 65536.0f);
}

static APART void spawn_part(uint8_t kind, f32 x, f32 y, f32 vx, f32 vy, f32 life, f32 sz)
{
    int i, best = 0;
    f32 best_u = -1.0f;
    for (i = 0; i < NPART; i++) {
        f32 u = parts[i].life > 0.0f ? parts[i].age / parts[i].life : 2.0f;
        if (u > best_u) { best_u = u; best = i; }
    }
    parts[best].kind = kind;
    parts[best].x = x; parts[best].y = y;
    parts[best].vx = vx; parts[best].vy = vy;
    parts[best].age = 0.0f; parts[best].life = life;
    parts[best].sz = sz;
}

static APART void spawn_burst(uint8_t kind, f32 x, f32 y, int n, f32 spd, f32 life, f32 sz, uint32_t *rng)
{
    int i;
    for (i = 0; i < n; i++) {
        f32 an = (f32)i / (f32)n + rng_f(rng) * 0.15f;
        f32 sp = spd * (0.5f + 0.7f * rng_f(rng));
        spawn_part(kind, x, y, cos_turns(an) * sp, sin_turns(an) * sp - 18.0f, life * (0.7f + 0.5f * rng_f(rng)), sz);
    }
}

static APART void reset_scene(const Vis *vis)
{
    int i;
    seen_notes = vis->notes;
    seen_hand = vis->hand;
    quiet_t = 0.0f;
    excite = 0.28f;
    sway_a = sway_v = 0.0f;
    cur_c = vis->k[2];
    hold1_t = tumble_t = bday_t = sq_t = fast_t = bowl_splash = 0.0f;
    bday_n = rise_n = 0; rise_last = -99;
    jar_x = jar_y = jar_v = jar_t = jar_idle = 0.0f;
    jar_done = 0; jar_p = -1.0f;
    for (i = 0; i < NPART; i++) parts[i].life = 0.0f;
    for (i = 0; i < NTREAT; i++) treats[i].active = 0;
    for (i = 0; i < NBUB; i++) bubs[i].on = 0;
    for (i = 0; i < 2; i++) {
        Dog *d = &dogs[i];
        d->x = i == 0 ? 74.0f : 164.0f;
        d->y = i == 0 ? 186.0f : 190.0f;
        d->vx = d->vy = d->z = d->vz = 0.0f;
        d->dir = i == 0 ? 1.0f : -1.0f;
        d->tx = d->x; d->ty = d->y;
        d->run_ph = (f32)i * 0.5f;
        d->wag_ph = (f32)i * 0.37f;
        d->ear_flop = d->ear_v = d->tilt = d->tilt_v = 0.0f;
        d->bark_t = 0.0f;
        d->happy_t = 1.2f;
        d->state_t = 1.4f + (f32)i * 0.5f;
        d->blink_t = 2.0f + (f32)i * 1.3f;
        d->nap_t = d->circle_t = 0.0f;
        d->state = i == 0 ? D_PLAYBOW : D_IDLE;
        d->toy_idx = -1;
    }
    /* 3 indoor toys: stuffed bear (center), stolen sneaker (right), floppy sock (left) */
    for (i = 0; i < NTOY; i++) {
        toys[i].x = i == T_PLUSH ? 120.0f : (i == T_SHOE ? 186.0f : 42.0f);
        toys[i].y = i == T_PLUSH ? 190.0f : (i == T_SHOE ? 174.0f : 168.0f);
        toys[i].z = i == T_PLUSH ? 18.0f : 0.0f;
        toys[i].vx = i == T_PLUSH ? 14.0f : 0.0f;
        toys[i].vy = 0.0f;
        toys[i].vz = i == T_PLUSH ? 50.0f : 0.0f;
        toys[i].rot = toys[i].vrot = toys[i].squeak = 0.0f;
        toys[i].holder = -1;
        toys[i].tug_x = 120.0f; toys[i].tug_v = 0.0f;
    }
    active_toy = T_PLUSH;
}

/* ---- shared cute shapes ----------------------------------------------------------------- */
static APART void draw_heart(f32 x, f32 y, f32 s, f32 a)
{
    f32 tri[6];
    g_disc(x - s * 0.48f, y - s * 0.25f, s * 0.56f, a);
    g_disc(x + s * 0.48f, y - s * 0.25f, s * 0.56f, a);
    tri[0] = x - s * 0.98f; tri[1] = y - s * 0.05f;
    tri[2] = x + s * 0.98f; tri[3] = y - s * 0.05f;
    tri[4] = x;             tri[5] = y + s * 1.15f;
    g_fill(tri, 3, a);
}

static APART void draw_star(f32 x, f32 y, f32 r, f32 ang, f32 a)
{
    int i;
    for (i = 0; i < 4; i++) {
        f32 an = ang + (f32)i * 0.125f, c = cos_turns(an) * r, s = sin_turns(an) * r;
        g_line(x - c, y - s, x + c, y + s, 1.3f, a);
    }
}

/* cute round stuffed bear plushie (used on floor, in mouth, and in nap dream bubble!) */
static APART void draw_plush_bear(f32 x, f32 y, f32 sc, f32 a)
{
    /* black halo behind plush so it pops cleanly */
    g_mode(G_PAINT);
    g_disc(x, y - 4.0f * sc, 5.2f * sc, 0.0f);
    g_ellipse(x, y + 3.2f * sc, 5.8f * sc, 5.2f * sc, 0.0f, 0.0f);
    g_mode(G_MAX);
    /* round bear ears */
    g_disc(x - 3.6f * sc, y - 7.6f * sc, 2.2f * sc, a * 0.9f);
    g_disc(x + 3.6f * sc, y - 7.6f * sc, 2.2f * sc, a * 0.9f);
    /* stubby plush arms & feet */
    g_disc(x - 5.4f * sc, y + 1.2f * sc, 2.1f * sc, a * 0.85f);
    g_disc(x + 5.4f * sc, y + 1.2f * sc, 2.1f * sc, a * 0.85f);
    g_disc(x - 3.4f * sc, y + 6.8f * sc, 2.3f * sc, a * 0.88f);
    g_disc(x + 3.4f * sc, y + 6.8f * sc, 2.3f * sc, a * 0.88f);
    /* plush body & head */
    g_ellipse(x, y + 3.2f * sc, 4.8f * sc, 4.4f * sc, 0.0f, a * 0.88f);
    g_disc(x, y - 3.8f * sc, 4.4f * sc, a * 0.96f);
    /* tummy patch + stitched button eyes & nose */
    g_mode(G_PAINT);
    g_ellipse(x, y + 3.6f * sc, 2.4f * sc, 2.2f * sc, 0.0f, a * 0.48f);
    g_disc(x - 1.5f * sc, y - 4.5f * sc, 0.9f * sc, 0.05f);
    g_disc(x + 1.5f * sc, y - 4.5f * sc, 0.9f * sc, 0.05f);
    g_disc(x, y - 2.6f * sc, 1.1f * sc, 0.05f);
    g_mode(G_MAX);
}

/* side-profile stolen sneaker / shoe */
static APART void draw_shoe(f32 x, f32 y, f32 sc, f32 a)
{
    f32 body[8];
    g_mode(G_PAINT);
    g_rect(x - 9.0f * sc, y - 5.5f * sc, 18.0f * sc, 10.0f * sc, 0.0f);
    g_mode(G_MAX);
    /* shoe upper */
    body[0] = x - 7.5f * sc; body[1] = y - 4.5f * sc;
    body[2] = x - 1.0f * sc; body[3] = y - 4.5f * sc;
    body[4] = x + 7.2f * sc; body[5] = y + 1.5f * sc;
    body[6] = x - 7.5f * sc; body[7] = y + 1.5f * sc;
    g_fill(body, 4, a * 0.72f);
    /* rounded toe cap */
    g_ellipse(x + 4.8f * sc, y + 0.5f * sc, 3.8f * sc, 2.6f * sc, 0.0f, a * 0.95f);
    /* thick sneaker sole */
    g_line(x - 7.6f * sc, y + 2.6f * sc, x + 8.0f * sc, y + 2.6f * sc, 2.5f * sc, a);
    /* collar outline + little laces */
    g_line(x - 7.5f * sc, y - 4.5f * sc, x - 7.5f * sc, y + 2.0f * sc, 1.2f, a * 0.95f);
    g_line(x - 0.5f * sc, y - 3.6f * sc, x + 1.6f * sc, y - 2.2f * sc, 1.2f, a);
    g_line(x + 1.2f * sc, y - 2.2f * sc, x + 3.4f * sc, y - 0.8f * sc, 1.2f, a);
    /* dangling shoelace loop */
    g_arc(x - 0.8f * sc, y - 5.2f * sc, 2.2f * sc, 0.45f, 1.05f, 1.0f, a * 0.9f);
}

/* floppy crew sock with stripes */
static APART void draw_sock(f32 x, f32 y, f32 sc, f32 a)
{
    g_mode(G_PAINT);
    g_line(x - 3.5f * sc, y - 6.0f * sc, x - 2.0f * sc, y + 2.0f * sc, 6.2f * sc, 0.0f);
    g_line(x - 2.0f * sc, y + 2.0f * sc, x + 6.5f * sc, y + 2.8f * sc, 6.0f * sc, 0.0f);
    g_mode(G_MAX);
    /* tube + foot */
    g_line(x - 3.5f * sc, y - 5.8f * sc, x - 2.0f * sc, y + 1.8f * sc, 4.8f * sc, a * 0.92f);
    g_line(x - 2.0f * sc, y + 1.8f * sc, x + 6.2f * sc, y + 2.6f * sc, 4.6f * sc, a * 0.92f);
    /* cuff stripes + heel & toe accent */
    g_mode(G_PAINT);
    g_line(x - 5.6f * sc, y - 4.8f * sc, x - 1.2f * sc, y - 5.4f * sc, 1.3f, 0.18f);
    g_line(x - 5.2f * sc, y - 2.8f * sc, x - 0.8f * sc, y - 3.4f * sc, 1.2f, 0.18f);
    g_disc(x - 2.6f * sc, y + 2.2f * sc, 1.9f * sc, a * 0.52f);
    g_disc(x + 6.5f * sc, y + 2.6f * sc, 2.0f * sc, a * 0.52f);
    g_mode(G_MAX);
}

/* smug cat peeking through a living room window (MEOW / cat mode!) */
static APART void draw_window_cat(f32 cx, f32 by, f32 sc, f32 t, f32 ph, f32 lev)
{
    f32 sw = sin_turns(t * (0.45f + 0.55f * lev) + ph);
    f32 ear[6], tx[10];
    int i;
    /* lazily swishing S-curved cat tail behind body */
    for (i = 0; i < 5; i++) {
        f32 u = (f32)i / 4.0f;
        tx[2 * i] = cx + (9.0f * u + sw * 7.5f * u * u) * sc;
        tx[2 * i + 1] = by - (3.0f + 19.0f * u) * sc;
    }
    g_poly(tx, 5, 0, 2.2f * sc, 0.85f);
    /* sitting cat body + round head */
    g_ellipse(cx, by - 7.5f * sc, 7.2f * sc, 8.2f * sc, 0.0f, 0.88f);
    g_disc(cx, by - 17.5f * sc, 5.8f * sc, 0.95f);
    /* pointy triangular cat ears */
    for (i = -1; i <= 1; i += 2) {
        ear[0] = cx + (f32)i * 1.6f * sc; ear[1] = by - 21.5f * sc;
        ear[2] = cx + (f32)i * 5.6f * sc; ear[3] = by - 20.0f * sc;
        ear[4] = cx + (f32)i * 5.2f * sc; ear[5] = by - 27.5f * sc;
        g_fill(ear, 3, 0.95f);
    }
    /* whiskers sticking out both cheeks */
    for (i = -1; i <= 1; i += 2) {
        g_line(cx + (f32)i * 4.5f * sc, by - 16.5f * sc, cx + (f32)i * 10.5f * sc, by - 17.4f * sc, 1.0f, 0.72f);
        g_line(cx + (f32)i * 4.5f * sc, by - 15.2f * sc, cx + (f32)i * 10.2f * sc, by - 14.5f * sc, 1.0f, 0.72f);
    }
    /* unbothered smug cat eyes + tiny nose */
    g_mode(G_PAINT);
    g_disc(cx - 2.3f * sc, by - 18.2f * sc, 1.4f * sc, 0.04f);
    g_disc(cx + 2.3f * sc, by - 18.2f * sc, 1.4f * sc, 0.04f);
    g_disc(cx, by - 16.0f * sc, 1.0f * sc, 0.06f);
    g_mode(G_MAX);
}

/* ---- indoor living room with two windows, couch, wall art, rug & bowls ------------------ */
static APART void draw_window(f32 wx0, f32 wx1, int which, const Vis *vis, f32 breeze)
{
    f32 t = vis->t, W = wx1 - wx0, H = WIN_Y1 - WIN_Y0;
    int algo = vis->algo, i, j;

    /* outdoor sky visible through this window */
    if (algo == 0 || algo == 1 || algo == 3 || algo == 8) {
        /* sunny sky: sun in left window, gentle clouds drifting past both */
        if (which == 0) {
            f32 sx = wx0 + 22.0f, sy = WIN_Y0 + 20.0f + cur_c * 10.0f;
            g_disc(sx, sy, 8.5f, 0.85f);
            for (i = 0; i < 8; i++) {
                f32 an = (f32)i * 0.125f + t * 0.03f;
                g_line(sx + cos_turns(an) * 10.5f, sy + sin_turns(an) * 10.5f,
                       sx + cos_turns(an) * (13.5f + 2.0f * (f32)(i & 1)),
                       sy + sin_turns(an) * (13.5f + 2.0f * (f32)(i & 1)), 1.1f, 0.65f);
            }
        }
        {
            f32 cx = wx0 + 14.0f + fractf(0.25f + (f32)which * 0.45f + t * 0.025f) * (W - 28.0f);
            f32 cy = WIN_Y0 + (which == 0 ? 40.0f : 22.0f);
            g_arc(cx - 6.0f, cy, 4.8f, 0.50f, 0.90f, 1.1f, 0.5f);
            g_arc(cx + 1.0f, cy - 2.0f, 6.2f, 0.56f, 0.94f, 1.1f, 0.55f);
            g_arc(cx + 8.0f, cy, 4.5f, 0.60f, 1.00f, 1.1f, 0.5f);
            g_line(cx - 10.5f, cy + 1.2f, cx + 12.2f, cy + 1.2f, 1.0f, 0.42f);
        }
    } else if (algo == 2 || algo == 4 || algo == 5 || algo == 7) {
        /* evening / night sky: moon in right window, stars in both */
        if (which == 1 && algo != 7) {
            f32 mx = wx1 - 22.0f, my = WIN_Y0 + 19.0f;
            g_disc(mx, my, 9.0f, 0.9f);
            g_mode(G_PAINT);
            g_disc(mx + 3.8f, my - 2.6f, 7.8f, 0.0f);
            g_mode(G_MAX);
        }
        for (i = 0; i < 6; i++) {
            f32 sx = wx0 + 8.0f + hsh((uint32_t)(i + which * 13) + 201u) * (W - 16.0f);
            f32 sy = WIN_Y0 + 8.0f + hsh((uint32_t)(i + which * 13) + 241u) * (H - 18.0f);
            f32 tw = 0.4f + 0.6f * sin_turns(t * 0.35f + (f32)(i + which * 3) * 0.23f);
            g_disc(sx, sy, 0.9f, 0.7f * tw);
        }
    }

    /* outside tree/hedge silhouette along bottom of window */
    for (i = 0; i < 4; i++) {
        f32 bx = wx0 + 10.0f + (f32)i * 16.0f;
        g_arc(bx, WIN_Y1 - 2.0f, 9.0f + 2.0f * (f32)(i & 1), 0.52f, 0.98f, 1.2f, 0.28f);
    }

    /* MEOW (algo 7): smug cats sitting right behind BOTH windows taunting the dogs! */
    if (algo == 7) {
        f32 lev = sat(vis->level * 3.0f);
        f32 bob0 = absf(sin_turns(t * 1.4f + (f32)which * 0.3f)) * (1.2f + 2.5f * lev);
        f32 bob1 = absf(sin_turns(t * 1.7f + (f32)which * 0.6f + 0.2f)) * (1.0f + 2.2f * lev);
        if (which == 0) {
            draw_window_cat(wx0 + 23.0f, WIN_Y1 - 1.0f - bob0, 1.0f, t, 0.0f, lev);
            draw_window_cat(wx0 + 47.0f, WIN_Y1 - 1.0f - bob1, 0.82f, t, 0.38f, lev);
        } else {
            draw_window_cat(wx0 + 17.0f, WIN_Y1 - 1.0f - bob1, 0.90f, t, 0.19f, lev);
            draw_window_cat(wx0 + 35.0f, WIN_Y1 - 1.0f - bob0, 0.76f, t, 0.61f, lev);
        }
    }

    /* cheeky squirrel running outside the glass along the window sill! */
    if (sq_t > 0.0f && sq_x > wx0 + 4.0f && sq_x < wx1 - 4.0f) {
        f32 hop = absf(sin_turns(t * 4.5f)) * 4.0f;
        f32 sy = WIN_Y1 - 4.0f - hop, tx[10];
        for (i = 0; i < 5; i++) {
            f32 u = (f32)i / 4.0f;
            tx[2 * i] = sq_x - sq_dir * (3.5f + 5.8f * u - 1.8f * sin_turns(u * 0.6f));
            tx[2 * i + 1] = sy - 2.0f - 9.0f * u;
        }
        g_poly(tx, 5, 0, 3.2f, 0.92f);
        g_ellipse(sq_x, sy - 2.0f, 4.6f, 3.2f, 0.0f, 0.95f);
        g_disc(sq_x + sq_dir * 4.5f, sy - 4.6f, 2.8f, 0.95f);
    }

    /* MUFFLE (K3): window curtains on left & right of each window */
    {
        f32 cw = 7.0f + cur_c * (W * 0.5f - 6.5f);
        for (j = 0; j < 2; j++) {
            f32 x0 = j ? wx1 - cw : wx0, dir = j ? -1.0f : 1.0f;
            int folds = 2 + (int)(cw / 9.0f);
            g_mode(G_PAINT);
            g_rect(x0, WIN_Y0, cw, H, 0.0f);
            g_mode(G_MAX);
            for (i = 0; i <= folds; i++) {
                f32 u = (f32)i / (f32)folds;
                f32 x = (j ? wx1 : wx0) + dir * cw * u;
                f32 sw = (breeze * 2.5f + 1.0f * sin_turns(t * 0.14f + u * 0.7f + (f32)j * 0.3f)) * u;
                g_line(x, WIN_Y0 + 1.0f, x + sw, WIN_Y1 - 2.0f, i == folds ? 1.5f : 1.0f, i == folds ? 0.85f : 0.35f + 0.15f * (f32)(i & 1));
            }
        }
    }

    /* crisp window frame, center cross panes, curtain rod & sill */
    g_line(wx0, WIN_Y0, wx1, WIN_Y0, 1.8f, 0.88f);
    g_line(wx0, WIN_Y0, wx0, WIN_Y1, 1.8f, 0.88f);
    g_line(wx1, WIN_Y0, wx1, WIN_Y1, 1.8f, 0.88f);
    if (cur_c < 0.90f) {
        f32 cw = 7.0f + cur_c * (W * 0.5f - 6.5f);
        g_line(wx0 + cw, 0.5f * (WIN_Y0 + WIN_Y1), wx1 - cw, 0.5f * (WIN_Y0 + WIN_Y1), 1.2f, 0.65f);
        g_line(0.5f * (wx0 + wx1), WIN_Y0, 0.5f * (wx0 + wx1), WIN_Y1, 1.2f, 0.65f);
    }
    g_line(wx0 - 5.0f, WIN_Y1 + 1.0f, wx1 + 5.0f, WIN_Y1 + 1.0f, 2.5f, 0.95f);  /* sill */
    g_line(wx0 - 6.0f, WIN_Y0 - 4.5f, wx1 + 6.0f, WIN_Y0 - 4.5f, 1.3f, 0.75f);  /* rod */
    g_disc(wx0 - 7.0f, WIN_Y0 - 4.5f, 1.8f, 0.75f);
    g_disc(wx1 + 7.0f, WIN_Y0 - 4.5f, 1.8f, 0.75f);
}

static APART void draw_backdrop(const Vis *vis, f32 breeze)
{
    f32 t = vis->t;
    int algo = vis->algo, i;

    /* two cozy living room windows */
    draw_window(16.0f, 84.0f, 0, vis, breeze);
    draw_window(156.0f, 224.0f, 1, vis, breeze);

    /* between the two windows: warm pendant lamp (FELT) or framed paw-print wall picture! */
    if (algo == 2) {
        f32 lx = 120.0f + breeze * 10.0f, ly = 44.0f, q[8];
        g_line(120.0f, 0.0f, lx, ly, 1.1f, 0.7f);
        q[0] = lx - 4.5f; q[1] = ly; q[2] = lx + 4.5f; q[3] = ly;
        q[4] = lx + 14.0f; q[5] = ly + 10.0f; q[6] = lx - 14.0f; q[7] = ly + 10.0f;
        g_fill(q, 4, 0.85f);
        g_disc(lx, ly + 11.5f, 2.8f, 0.95f);
        g_line(lx - 13.0f, ly + 11.0f, lx - 40.0f, FLOOR_Y, 1.0f, 0.16f);
        g_line(lx + 13.0f, ly + 11.0f, lx + 40.0f, FLOOR_Y, 1.0f, 0.16f);
    } else {
        /* framed mountainous landscape of rolling hills on the living room wall */
        f32 px = 120.0f, py = 62.0f, x0 = px - 18.0f, x1 = px + 18.0f, y0 = py - 12.0f, y1 = py + 12.0f;
        f32 m1[6] = { x0 + 2.0f, y1 - 6.0f, x0 + 18.0f, y1 - 6.0f, x0 + 10.0f, y0 + 4.0f };
        f32 m2[6] = { x0 + 11.0f, y1 - 5.0f, x1 - 5.0f, y1 - 5.0f, x0 + 21.0f, y0 + 2.5f };
        f32 h1[12], h2[12];
        g_mode(G_PAINT);
        g_rect(x0, y0, x1 - x0, y1 - y0, 0.0f);
        g_mode(G_MAX);
        /* tiny sun above the distant mountains */
        g_disc(x1 - 6.0f, y0 + 5.5f, 1.9f, 0.72f);
        /* distant mountain peaks */
        g_fill(m1, 3, 0.34f);
        g_fill(m2, 3, 0.44f);
        g_line(m1[0], m1[1], m1[4], m1[5], 1.0f, 0.55f);
        g_line(m1[4], m1[5], m1[2], m1[3], 1.0f, 0.45f);
        g_line(m2[0], m2[1], m2[4], m2[5], 1.0f, 0.65f);
        g_line(m2[4], m2[5], m2[2], m2[3], 1.0f, 0.52f);
        /* two layered rolling hills across the foreground */
        for (i = 0; i < 6; i++) {
            f32 u = (f32)i / 5.0f, hx = lerpf(x0 + 1.0f, x1 - 1.0f, u);
            h1[2 * i] = hx;
            h1[2 * i + 1] = y1 - 5.5f - 3.2f * sin_turns(u * 0.55f + 0.05f);
            h2[2 * i] = hx;
            h2[2 * i + 1] = y1 - 2.5f - 2.6f * sin_turns(u * 0.6f + 0.42f);
        }
        g_poly(h1, 6, 0, 1.6f, 0.62f);
        g_poly(h2, 6, 0, 1.8f, 0.80f);
        /* crisp landscape picture frame */
        g_line(x0, y0, x1, y0, 1.4f, 0.72f);
        g_line(x0, y1, x1, y1, 1.4f, 0.72f);
        g_line(x0, y0, x0, y1, 1.4f, 0.72f);
        g_line(x1, y0, x1, y1, 1.4f, 0.72f);
    }

    /* twinkling Christmas string lights across the living room wall (Christmas Mode only!) */
    if (bday_t > 0.0f) {
        f32 ba = sat(bday_t * 2.0f);
        for (i = 0; i < 10; i++) {
            f32 u0 = (f32)i / 10.0f, u1 = (f32)(i + 1) / 10.0f, um = 0.5f * (u0 + u1);
            f32 x0 = u0 * 240.0f, x1 = u1 * 240.0f, xm = um * 240.0f;
            f32 y0 = 26.0f + 18.0f * u0 * (1.0f - u0), y1 = 26.0f + 18.0f * u1 * (1.0f - u1);
            f32 ym = 26.0f + 18.0f * um * (1.0f - um);
            f32 tw = 0.55f + 0.45f * sin_turns(t * 1.8f + (f32)i * 0.27f);
            g_line(x0, y0, x1, y1, 1.1f, 0.55f * ba);
            g_line(xm, ym, xm + breeze * 2.0f, ym + 4.0f, 1.0f, 0.6f * ba);
            g_disc(xm + breeze * 2.0f, ym + 5.5f, 2.1f, (0.45f + 0.55f * tw) * ba);
            if (bday_t > 0.0f && (i & 1) == 0) {
                g_mode(G_ADD);
                g_glow(xm + breeze * 2.0f, ym + 5.5f, 6.5f, 0.38f * tw * ba);
                g_mode(G_MAX);
            }
        }
    }

    /* living room floor baseboard */
    g_line(0.0f, FLOOR_Y - 5.0f, 240.0f, FLOOR_Y - 5.0f, 1.0f, 0.25f);
    g_line(0.0f, FLOOR_Y, 240.0f, FLOOR_Y, 1.6f, 0.55f);

    /* cozy living room sofa / couch against the center wall */
    {
        f32 sx0 = 84.0f, sx1 = 156.0f, sy = FLOOR_Y;
        g_mode(G_PAINT);
        g_rect(sx0, sy - 28.0f, sx1 - sx0, 27.0f, 0.0f);
        g_mode(G_MAX);
        /* backrest cushions */
        g_line(sx0 + 6.0f, sy - 27.0f, sx1 - 6.0f, sy - 27.0f, 1.4f, 0.52f);
        g_line(0.5f * (sx0 + sx1), sy - 27.0f, 0.5f * (sx0 + sx1), sy - 11.0f, 1.1f, 0.4f);
        /* seat & base */
        g_line(sx0 + 6.0f, sy - 11.0f, sx1 - 6.0f, sy - 11.0f, 1.4f, 0.52f);
        g_line(sx0, sy - 4.0f, sx1, sy - 4.0f, 1.4f, 0.55f);
        /* left & right armrests */
        g_line(sx0, sy - 18.0f, sx0 + 7.0f, sy - 18.0f, 1.5f, 0.58f);
        g_line(sx0, sy - 18.0f, sx0, sy - 4.0f, 1.5f, 0.58f);
        g_line(sx0 + 7.0f, sy - 27.0f, sx0 + 7.0f, sy - 11.0f, 1.2f, 0.45f);
        g_line(sx1 - 7.0f, sy - 18.0f, sx1, sy - 18.0f, 1.5f, 0.58f);
        g_line(sx1, sy - 18.0f, sx1, sy - 4.0f, 1.5f, 0.58f);
        g_line(sx1 - 7.0f, sy - 27.0f, sx1 - 7.0f, sy - 11.0f, 1.2f, 0.45f);
        /* wooden couch legs */
        g_line(sx0 + 4.0f, sy - 4.0f, sx0 + 4.0f, sy, 2.0f, 0.6f);
        g_line(sx1 - 4.0f, sy - 4.0f, sx1 - 4.0f, sy, 2.0f, 0.6f);
    }

    /* cozy fringed living room area rug on the left floor */
    {
        f32 rx0 = 16.0f, rx1 = 96.0f, ry0 = 186.0f, ry1 = 216.0f;
        g_line(rx0 + 6.0f, ry0, rx1 - 6.0f, ry0, 1.3f, 0.36f);
        g_line(rx0, ry1, rx1, ry1, 1.3f, 0.36f);
        g_line(rx0 + 6.0f, ry0, rx0, ry1, 1.3f, 0.36f);
        g_line(rx1 - 6.0f, ry0, rx1, ry1, 1.3f, 0.36f);
        /* inner rug trim + cute side fringe tassels */
        g_line(rx0 + 10.0f, ry0 + 4.0f, rx1 - 10.0f, ry0 + 4.0f, 1.0f, 0.22f);
        g_line(rx0 + 5.0f, ry1 - 4.0f, rx1 - 5.0f, ry1 - 4.0f, 1.0f, 0.22f);
        for (i = 0; i < 4; i++) {
            f32 u = ((f32)i + 0.5f) / 4.0f, fy = lerpf(ry0, ry1, u);
            f32 lx = lerpf(rx0 + 6.0f, rx0, u), rx = lerpf(rx1 - 6.0f, rx1, u);
            g_line(lx, fy, lx - 3.5f, fy, 1.0f, 0.28f);
            g_line(rx, fy, rx + 3.5f, fy, 1.0f, 0.28f);
        }
    }

    /* food & water bowls in the bottom right corner */
    {
        f32 bx = 206.0f, by = 217.0f, q[8];
        q[0] = bx - 12.0f; q[1] = by - 5.0f; q[2] = bx + 12.0f; q[3] = by - 5.0f;
        q[4] = bx + 14.0f; q[5] = by + 4.0f; q[6] = bx - 14.0f; q[7] = by + 4.0f;
        g_fill(q, 4, 0.35f);
        g_ellipse(bx, by - 5.0f, 12.0f, 3.6f, 1.3f, 0.8f);
        g_line(bx - 14.0f, by + 4.0f, bx + 14.0f, by + 4.0f, 1.4f, 0.7f);
        bx = 174.0f; by = 221.0f;
        q[0] = bx - 10.0f; q[1] = by - 4.0f; q[2] = bx + 10.0f; q[3] = by - 4.0f;
        q[4] = bx + 12.0f; q[5] = by + 4.0f; q[6] = bx - 12.0f; q[7] = by + 4.0f;
        g_fill(q, 4, 0.28f);
        g_ellipse(bx, by - 4.0f, 10.0f, 3.0f, 1.2f, 0.72f);
        g_disc(bx - 3.0f, by - 5.5f, 1.6f, 0.75f);
        g_disc(bx + 1.0f, by - 6.2f, 1.7f, 0.85f);
        g_disc(bx + 4.0f, by - 5.2f, 1.5f, 0.7f);
    }

    /* DUST knob (K1): gentle floating sunbeam dust motes in the living room */
    if (vis->k[0] > 0.04f) {
        int nm = (int)(vis->k[0] * 16.0f);
        for (i = 0; i < nm; i++) {
            f32 u = fractf(hsh((uint32_t)i + 701u) + t * (0.018f + 0.02f * hsh((uint32_t)i + 711u)));
            f32 mx = fractf(hsh((uint32_t)i + 721u) + breeze * 0.2f + t * 0.012f) * 228.0f + 6.0f;
            f32 my = 40.0f + u * 160.0f + 4.0f * sin_turns(t * 0.35f + (f32)i * 0.31f);
            f32 tw = 0.5f + 0.5f * sin_turns(t * 0.7f + (f32)i * 0.43f);
            g_disc(mx, my, 0.75f + 0.65f * tw, (0.25f + 0.5f * tw) * sat(vis->k[0] * 2.0f));
        }
    }

    /* DUSK (algo 5): glowing fireflies / light motes floating indoors */
    if (algo == 5) {
        for (i = 0; i < 5; i++) {
            f32 fx = 36.0f + hsh((uint32_t)i + 301u) * 168.0f + 20.0f * sin_turns(t * (0.22f + 0.07f * (f32)i) + (f32)i * 0.3f);
            f32 fy = 136.0f + hsh((uint32_t)i + 321u) * 56.0f + 12.0f * cos_turns(t * (0.31f + 0.06f * (f32)i) + (f32)i * 0.4f);
            f32 br = 0.45f + 0.55f * sin_turns(t * 1.4f + (f32)i * 0.27f);
            g_mode(G_ADD);
            g_glow(fx, fy, 6.0f, 0.5f * br);
            g_mode(G_MAX);
            g_disc(fx, fy, 1.5f, 0.95f * br);
        }
    }
}

/* ---- Easter egg #1: Treat Jar on the right window sill (triggers CUE_COZY!) ------------- */
static APART void update_jar(const Vis *vis)
{
    int i;
    f32 dt = vis->dt;
    if (vis->hand != seen_hand) {
        if (jar_idle > 3.0f) jar_done = 0;
        if (vis->hand_pitch == jar_p && !jar_done && jar_v == 0.0f && EGGS_ON)
            jar_x += 2.6f;
        jar_p = vis->hand_pitch;
        jar_idle = 0.0f;
    }
    jar_idle += dt;
    jar_x = maxf(0.0f, jar_x - dt * (jar_v == 0.0f ? 1.2f : 0.0f));
    if (jar_x > 24.0f || jar_v != 0.0f) {
        jar_v += 600.0f * dt;
        jar_y += jar_v * dt;
        if (jar_y > 58.0f) {
            jar_v = jar_x = jar_y = 0.0f;
            jar_t = 1.0f;
            jar_done = 1;
            eng_cue(CUE_COZY);
            for (i = 0; i < NTREAT; i++) {
                treats[i].active = 1;
                treats[i].x = 202.0f;
                treats[i].y = 160.0f + (f32)(i % 3) * 10.0f;
                treats[i].z = 12.0f + 8.0f * hsh((uint32_t)i + 61u);
                treats[i].vx = -40.0f - 110.0f * hsh((uint32_t)i + 71u);
                treats[i].vy = (hsh((uint32_t)i + 81u) - 0.35f) * 55.0f;
                treats[i].vz = 70.0f + 70.0f * hsh((uint32_t)i + 91u);
            }
            spawn_burst(P_STAR, 206.0f, 152.0f, 6, 55.0f, 0.7f, 4.0f, vis->rng);
            for (i = 0; i < 2; i++) {
                dogs[i].state = D_CHASE;
                dogs[i].state_t = 3.5f;
                dogs[i].happy_t = 3.0f;
                dogs[i].bark_t = 0.4f;
                dogs[i].vz = maxf(dogs[i].vz, 95.0f);
            }
        }
    }
    jar_t = maxf(0.0f, jar_t - dt * 0.14f);
}

static APART void draw_jar(const Vis *vis)
{
    int i;
    if (jar_t > 0.86f) {
        f32 u = (1.0f - jar_t) * 7.0f;
        for (i = 0; i < 6; i++) {
            f32 an = -0.1f - 0.35f * hsh((uint32_t)i + 640u);
            f32 r = (10.0f + 26.0f * hsh((uint32_t)i + 650u)) * u;
            f32 sx = 208.0f + cos_turns(an) * r, sy = 152.0f + sin_turns(an) * r + 45.0f * u * u;
            g_line(sx, sy, sx + 4.0f * cos_turns(an * 3.0f + u), sy + 4.0f * sin_turns(an * 3.0f + u), 1.5f, 1.0f - u * 0.7f);
        }
    }
    if (jar_t < 0.25f) {
        f32 wob = jar_x > 1.0f ? sin_turns(vis->t * 6.5f) * minf(2.2f, jar_x * 0.15f) : 0.0f;
        f32 jx = 204.0f - jar_x * 0.65f + 130.0f * jar_t + wob;
        f32 jy = WIN_Y1 - 1.0f + jar_y;
        g_mode(G_PAINT);
        g_rect(jx - 7.5f, jy - 18.0f, 15.0f, 18.0f, 0.0f);
        g_mode(G_MAX);
        g_line(jx - 6.5f, jy, jx + 6.5f, jy, 1.4f, 0.9f);
        g_line(jx - 6.5f, jy, jx - 6.5f, jy - 13.0f, 1.3f, 0.85f);
        g_line(jx + 6.5f, jy, jx + 6.5f, jy - 13.0f, 1.3f, 0.85f);
        g_rect(jx - 5.5f, jy - 16.5f, 11.0f, 3.0f, 0.95f);
        g_disc(jx, jy - 18.0f, 1.8f, 0.95f);
        /* little round dog biscuits visible inside the treat jar */
        g_disc(jx - 2.4f, jy - 3.6f, 2.0f, 0.72f);
        g_disc(jx + 2.2f, jy - 3.8f, 2.0f, 0.78f);
        g_disc(jx, jy - 7.2f, 2.0f, 0.82f);
    }
}

/* ---- Decorated Christmas Tree with glowing star, ornaments & wrapped presents ----------- */
static APART void draw_xmas_tree(f32 x, f32 y, f32 a, f32 t)
{
    int i;
    f32 tri[6];
    if (a < 0.02f) return;
    /* clean occlusion behind the tree */
    g_mode(G_PAINT);
    tri[0] = x - 22.0f; tri[1] = y - 6.0f;
    tri[2] = x + 22.0f; tri[3] = y - 6.0f;
    tri[4] = x;         tri[5] = y - 52.0f;
    g_fill(tri, 3, 0.0f);
    g_rect(x - 19.0f, y - 9.0f, 38.0f, 11.0f, 0.0f);
    g_mode(G_MAX);
    /* tree trunk & subtle base */
    g_rect(x - 3.5f, y - 8.5f, 7.0f, 8.5f, 0.48f * a);
    /* three layered evergreen boughs */
    for (i = 0; i < 3; i++) {
        f32 w = 20.0f - (f32)i * 4.5f;
        f32 yb = y - 8.0f - (f32)i * 11.5f;
        f32 yt = yb - (17.0f - (f32)i * 1.5f);
        tri[0] = x - w; tri[1] = yb;
        tri[2] = x + w; tri[3] = yb;
        tri[4] = x;     tri[5] = yt;
        g_fill(tri, 3, (0.48f + (f32)i * 0.08f) * a);
        g_line(x - w + 3.0f, yb - 2.5f, x + w - 4.0f, yb - 6.0f, 1.2f, 0.78f * a);
    }
    /* twinkling ornaments on the branches */
    for (i = 0; i < 6; i++) {
        static const f32 ox[6] = {-9.0f, 8.0f, -6.0f, 5.5f, -3.5f, 2.5f};
        static const f32 oy[6] = {-13.0f, -15.0f, -24.0f, -26.0f, -35.0f, -38.0f};
        f32 tw = 0.55f + 0.45f * sin_turns(t * 2.2f + (f32)i * 0.23f);
        g_disc(x + ox[i], y + oy[i], 2.1f, tw * a);
    }
    /* glowing Christmas tree topper star */
    draw_star(x, y - 49.0f, 5.2f, t * 0.25f, a);
    g_mode(G_ADD);
    g_glow(x, y - 49.0f, 10.0f, 0.5f * a);
    g_mode(G_MAX);
    /* two little wrapped presents under the tree */
    g_rect(x - 16.0f, y - 8.0f, 9.0f, 8.0f, 0.72f * a);
    g_line(x - 11.5f, y - 8.0f, x - 11.5f, y, 1.3f, a);
    g_line(x - 16.0f, y - 4.0f, x - 7.0f, y - 4.0f, 1.3f, a);
    g_rect(x + 7.0f, y - 7.0f, 8.0f, 7.0f, 0.85f * a);
    g_line(x + 11.0f, y - 7.0f, x + 11.0f, y, 1.2f, 0.3f * a);
}

/* ---- draw our two yellow short-haired dogs (Dog 0: chunky all-yellow; Dog 1: skinny yellow w/ black face) ---- */
static APART void draw_dog(const Dog *dog, int id, const Vis *vis)
{
    f32 d = dog->dir >= 0.0f ? 1.0f : -1.0f;
    f32 t = vis->t;
    int chunky = (id == 0);
    f32 coat = chunky ? 0.93f : 0.83f;
    f32 back_coat = chunky ? 0.60f : 0.50f;
    f32 x = dog->x, gy = dog->y - dog->z;
    f32 spd = sqrtfx(dog->vx * dog->vx + dog->vy * dog->vy);
    f32 breath = sin_turns(t * 0.45f + (f32)id * 0.3f) * 0.6f;

    /* soft ground shadow */
    {
        f32 sh = clampf(1.0f - dog->z * 0.011f, 0.35f, 1.0f);
        g_ellipse(x, dog->y + 1.5f, (chunky ? 22.0f : 19.5f) * sh, 4.4f * sh, 0.0f, 0.16f * sh);
    }

    /* curled-up napping pose on the living room rug */
    if (dog->state == D_NAP && dog->circle_t <= 0.0f) {
        f32 bx = x, by = gy - (chunky ? 8.5f : 6.8f);
        f32 br = 1.0f + 0.04f * sin_turns(t * 0.32f + (f32)id * 0.4f);
        f32 tw = sin_turns(t * 5.0f) * (fractf(t * 0.23f + (f32)id * 0.5f) > 0.85f ? 2.2f : 0.0f);
        f32 rx0 = chunky ? 17.5f : 14.8f, ry0 = chunky ? 10.2f : 7.8f;
        f32 hr = chunky ? 7.5f : 6.6f;
        /* clean black separation halo so the two yellow dogs read apart when snuggled! */
        g_mode(G_PAINT);
        g_ellipse(bx, by, (rx0 + 2.0f) * br, (ry0 + 2.0f) * br, 0.0f, 0.0f);
        g_disc(bx + d * (rx0 * 0.62f), by + 1.5f, hr + 2.0f, 0.0f);
        g_ellipse(bx + d * (rx0 * 0.98f), by + 3.0f, 5.8f, 3.8f, 0.0f, 0.0f);
        /* curled yellow body + head + snout */
        g_ellipse(bx, by, rx0 * br, ry0 * br, 0.0f, coat);
        g_disc(bx + d * (rx0 * 0.62f), by + 1.5f, hr, coat);
        g_ellipse(bx + d * (rx0 * 0.98f), by + 3.0f, 4.6f, 2.6f, 0.0f, chunky ? coat : 0.20f);
        if (!chunky) {
            /* black fur around face & muzzle on the skinnier dog */
            g_ellipse(bx + d * (rx0 * 0.82f), by + 1.8f, 4.2f, 3.0f, 0.0f, 0.24f);
        }
        g_mode(G_MAX);
        /* short tail on chunky Dog 0, longer curved saber tail on skinny Dog 1 */
        if (chunky)
            g_line(bx - d * (rx0 - 2.0f), by - 1.0f, bx - d * (rx0 + 2.2f), by - 5.2f, 3.0f, coat);
        else
            g_arc(bx - d * (rx0 * 0.58f), by + 1.0f, 7.0f, d > 0.0f ? 0.25f : 0.75f, d > 0.0f ? 0.68f : 1.18f, 2.2f, coat);
        /* tucked front paw */
        g_ellipse(bx + d * (rx0 * 0.92f), by + (chunky ? 7.5f : 6.0f) + tw * 0.4f, 4.4f, 2.2f, 0.0f, coat);
        /* relaxed pointed ear folded back while napping */
        {
            f32 hx0 = bx + d * (rx0 * 0.62f), hy0 = by + 1.5f;
            f32 ear[6] = {
                hx0 - d * 3.5f, hy0 - 4.5f,
                hx0 + d * 0.5f, hy0 - 3.0f,
                hx0 - d * 7.5f, hy0 - 0.5f
            };
            g_mode(G_PAINT);
            g_fill(ear, 3, chunky ? 0.68f : 0.30f);
            g_disc(bx + d * (rx0 * 0.98f + 3.8f), by + 2.4f, 1.8f, 0.04f);
            g_line(hx0 + d * 1.2f, hy0 - 0.5f, hx0 + d * 4.0f, hy0 - 0.1f, 1.3f, 0.04f);
            g_mode(G_MAX);
        }
        /* dreaming of the stuffed bear! */
        if (id == 0 && dog->nap_t > 1.5f && EGGS_ON) {
            f32 da = sat((dog->nap_t - 1.5f) * 0.9f);
            f32 dbx = bx + 16.0f, dby = by - 38.0f + 2.0f * sin_turns(t * 0.4f);
            g_disc(bx + 12.0f, by - 13.0f, 1.6f, 0.6f * da);
            g_disc(bx + 14.0f, by - 21.0f, 2.5f, 0.7f * da);
            g_mode(G_PAINT);
            g_ellipse(dbx, dby, 15.5f, 12.0f, 0.0f, 0.0f);
            g_mode(G_MAX);
            g_ellipse(dbx, dby, 15.0f, 11.5f, 1.3f, 0.85f * da);
            draw_plush_bear(dbx, dby + 1.0f, 0.85f, da);
        }
        return;
    }

    /* standing / running / leaping / wrestling body rig:
     * Dog 0: chunkier, rounder chest & belly, stockier legs, all-yellow
     * Dog 1: leaner, skinnier waist, slender athletic legs, yellow with black facial mask */
    {
        f32 by = gy - (chunky ? 22.8f : 24.0f) + breath * 0.5f;
        f32 tilt = dog->tilt;
        f32 chest_dx = (chunky ? 10.6f : 10.0f) * d, chest_dy = -1.5f - tilt * 13.0f;
        f32 rump_dx = (chunky ? -10.6f : -10.0f) * d, rump_dy = 0.0f + tilt * 11.0f;
        f32 chest_rx = chunky ? 10.6f : 8.8f, chest_ry = chunky ? 9.4f : 7.0f;
        f32 rump_rx  = chunky ? 9.8f  : 7.8f, rump_ry  = chunky ? 8.8f : 6.1f;
        f32 head_r   = chunky ? 8.2f  : 7.3f;
        f32 cx, cy, rx, ry, hx, hy;
        f32 head_pitch = 0.0f;
        f32 torso[8], nx_t, ny_t, inv_l;
        f32 snx, sny, nox, noy, flop;
        int sitting = (dog->state == D_HOWL);
        int bow = (dog->state == D_PLAYBOW);
        int rear = (dog->state == D_WRESTLE && sin_turns(t * 2.6f + (f32)id * 0.5f) > -0.15f);
        int in_air = (dog->z > 2.5f);

        if (bow) {
            chest_dy += 10.0f;
            rump_dy -= 3.0f;
            by += 1.5f;
        } else if (sitting) {
            chest_dx = 5.0f * d; chest_dy = -9.0f;
            rump_dx = -6.0f * d; rump_dy = 11.0f;
            head_pitch = 0.14f;
        } else if (rear) {
            chest_dx = 5.0f * d; chest_dy = -12.0f;
            rump_dx = -5.5f * d; rump_dy = 6.5f;
        } else if (dog->state == D_TUG) {
            f32 pull = sin_turns(t * 4.2f + (f32)id * 0.5f);
            chest_dy += 4.0f + pull * 1.4f;
            rump_dy += 3.0f;
        }

        cx = x + chest_dx; cy = by + chest_dy;
        rx = x + rump_dx;  ry = by + rump_dy;

        inv_l = rsqrtf((cx - rx) * (cx - rx) + (cy - ry) * (cy - ry) + 0.01f);
        nx_t = -(cy - ry) * inv_l;
        ny_t = (cx - rx) * inv_l;

        /* head & sleek tapered snout */
        hx = cx + d * (sitting ? 4.5f : (rear ? 4.5f : 9.2f));
        hy = cy - (sitting ? 12.2f : (bow ? 7.2f : (chunky ? 11.5f : 12.2f)));
        if (dog->state == D_TUG) {
            hy += 3.5f + sin_turns(t * 6.5f + (f32)id * 0.5f) * 1.8f;
            hx += d * 1.5f;
        } else if (dog->state == D_SQUIRREL) {
            head_pitch = 0.12f;
            hy -= 2.5f;
        } else if (dog->bark_t > 0.0f) {
            hy -= 1.8f * sat(dog->bark_t * 4.0f);
            head_pitch += 0.05f * sat(dog->bark_t * 4.0f);
        }
        snx = hx + d * (chunky ? 8.2f : 8.6f) * cos_turns(head_pitch);
        sny = hy + 1.6f - 9.0f * sin_turns(head_pitch);
        nox = hx + d * (chunky ? 13.0f : 13.4f) * cos_turns(head_pitch);
        noy = hy + 0.2f - 13.4f * sin_turns(head_pitch);
        flop = clampf(dog->ear_flop, -3.0f, 5.5f);

        /* 1. Clean black occlusion silhouette so the two yellow dogs separate crisply when overlapping */
        g_mode(G_PAINT);
        torso[0] = cx + nx_t * (chest_ry + 1.6f); torso[1] = cy + ny_t * (chest_ry + 1.6f);
        torso[2] = rx + nx_t * (rump_ry + 1.6f);  torso[3] = ry + ny_t * (rump_ry + 1.6f);
        torso[4] = rx - nx_t * (rump_ry + 1.4f);  torso[5] = ry - ny_t * (rump_ry + 1.4f);
        torso[6] = cx - nx_t * (chest_ry + 1.6f); torso[7] = cy - ny_t * (chest_ry + 1.6f);
        g_fill(torso, 4, 0.0f);
        g_ellipse(cx, cy, chest_rx + 1.8f, chest_ry + 1.8f, 0.0f, 0.0f);
        g_ellipse(rx, ry, rump_rx + 1.8f, rump_ry + 1.8f, 0.0f, 0.0f);
        g_line(cx + d * 3.0f, cy - 3.5f, hx - d * 1.5f, hy + 3.0f, (chunky ? 12.0f : 9.6f), 0.0f);
        g_disc(hx, hy, head_r + 1.8f, 0.0f);
        g_ellipse(snx, sny, 6.8f, 4.5f, 0.0f, 0.0f);
        g_mode(G_MAX);

        /* 2. Short waggy tail on chunky Dog 0; longer curved Carolina-dog hook tail on skinny Dog 1 */
        {
            f32 wag_amp = (dog->happy_t > 0.0f || bday_t > 0.0f || dog->state == D_PLAYBOW || dog->state == D_CELEB) ? 1.0f : (0.35f + 0.65f * excite);
            f32 w = sin_turns(dog->wag_ph) * wag_amp;
            if (chunky) {
                f32 tx0 = rx - d * 7.8f, ty0 = ry - 2.5f;
                f32 tx1 = rx - d * (12.8f - w * 2.4f), ty1 = ry - 6.8f + absf(w) * 1.4f;
                g_line(tx0, ty0, tx1, ty1, 3.4f, coat);
            } else {
                f32 tx[10];
                int i;
                for (i = 0; i < 5; i++) {
                    f32 u = (f32)i / 4.0f;
                    tx[2 * i] = rx - d * (6.0f + 11.5f * u - 3.2f * u * u - w * 4.5f * u * u);
                    tx[2 * i + 1] = ry - 2.0f + 2.5f * u - 11.5f * u * u + absf(w) * 2.2f * u;
                }
                g_poly(tx, 5, 0, 2.5f, coat);
            }
        }

        /* 3. Articulated legs (stockier on chunky Dog 0, sleek & slender on skinny Dog 1) + torso */
        {
            int pass;
            f32 stride = sat(spd * 0.020f);
            f32 uw_f = chunky ? 4.2f : 3.1f, lw_f = chunky ? 3.2f : 2.3f;
            f32 uw_b = chunky ? 4.7f : 3.5f, lw_b = chunky ? 3.3f : 2.4f;
            for (pass = 0; pass < 2; pass++) {
                f32 lc = pass == 0 ? back_coat : coat;
                f32 off_x = pass == 0 ? d * 2.8f : -d * 1.5f;
                f32 ph_f = dog->run_ph + (pass == 0 ? 0.5f : 0.0f);
                f32 ph_b = dog->run_ph + (pass == 0 ? 0.12f : 0.62f);
                f32 fx0 = cx + off_x, fy0 = cy + (chunky ? 5.0f : 3.5f);
                f32 bx0 = rx + off_x * 0.8f, by0 = ry + (chunky ? 4.8f : 3.5f);
                f32 fx1, fy1, bx1, by1, fmx, fmy, bmx, bmy;

                if (in_air) {
                    f32 up = clampf(dog->vz * 0.045f, -5.0f, 6.0f);
                    fx1 = fx0 + d * (12.0f + (pass ? 2.5f : -1.5f));
                    fy1 = fy0 + 13.0f - up;
                    bx1 = bx0 - d * (13.0f + (pass ? -1.5f : 2.5f));
                    by1 = by0 + 14.0f + up * 0.4f;
                } else if (rear) {
                    f32 bat = sin_turns(t * 5.0f + (f32)pass * 0.5f + (f32)id * 0.3f);
                    fx1 = fx0 + d * (13.0f + bat * 4.5f);
                    fy1 = fy0 + 2.0f - bat * 5.0f;
                    bx1 = bx0 + d * (pass ? 2.5f : -2.5f);
                    by1 = gy;
                } else if (sitting) {
                    fx1 = fx0 + d * 5.5f; fy1 = gy;
                    bx1 = bx0 + d * 8.0f; by1 = gy;
                } else if (bow) {
                    fx1 = fx0 + d * 12.5f; fy1 = gy;
                    bx1 = bx0 - d * 3.0f;  by1 = gy;
                } else if (dog->state == D_TUG) {
                    fx1 = fx0 + d * 9.0f;  fy1 = gy;
                    bx1 = bx0 - d * 8.5f;  by1 = gy;
                } else {
                    f32 sw_f = sin_turns(ph_f) * 12.0f * stride;
                    f32 lf_f = maxf(0.0f, -cos_turns(ph_f)) * 7.0f * stride;
                    f32 sw_b = sin_turns(ph_b) * 12.5f * stride;
                    f32 lf_b = maxf(0.0f, -cos_turns(ph_b)) * 7.0f * stride;
                    fx1 = fx0 + sw_f + d * 1.5f;
                    fy1 = gy - lf_f;
                    bx1 = bx0 + sw_b - d * 1.5f;
                    by1 = gy - lf_b;
                }

                fmx = 0.5f * (fx0 + fx1) + d * (in_air || rear ? 2.2f : -1.5f);
                fmy = 0.5f * (fy0 + fy1) - 1.2f;
                bmx = 0.5f * (bx0 + bx1) - d * 3.4f;
                bmy = 0.5f * (by0 + by1) - 0.8f;

                if (pass == 0) {
                    g_line(fx0, fy0, fmx, fmy, uw_f, lc);
                    g_line(fmx, fmy, fx1, fy1, lw_f, lc);
                    g_disc(fx1 + d * 1.2f, fy1, chunky ? 2.4f : 2.0f, lc);
                    g_line(bx0, by0, bmx, bmy, uw_b, lc);
                    g_line(bmx, bmy, bx1, by1, lw_b, lc);
                    g_disc(bx1 + d * 1.2f, by1, chunky ? 2.4f : 2.0f, lc);

                    /* 4. Smooth yellow torso + neck (chunkier belly on Dog 0, tucked athletic waist on Dog 1) */
                    g_mode(G_PAINT);
                    torso[0] = cx + nx_t * chest_ry;       torso[1] = cy + ny_t * chest_ry;
                    torso[2] = rx + nx_t * rump_ry;        torso[3] = ry + ny_t * rump_ry;
                    torso[4] = rx - nx_t * (rump_ry * (chunky ? 0.96f : 0.78f));
                    torso[5] = ry - ny_t * (rump_ry * (chunky ? 0.96f : 0.78f));
                    torso[6] = cx - nx_t * (chest_ry * (chunky ? 1.02f : 0.94f));
                    torso[7] = cy - ny_t * (chest_ry * (chunky ? 1.02f : 0.94f));
                    g_fill(torso, 4, coat);
                    g_ellipse(cx, cy, chest_rx, chest_ry, 0.0f, coat);
                    g_ellipse(rx, ry, rump_rx, rump_ry, 0.0f, coat);
                    if (chunky && !sitting && !rear) {
                        /* extra soft chubby tummy fullness on the all-yellow dog! */
                        g_ellipse(0.5f * (cx + rx), 0.5f * (cy + ry) + 3.2f, 9.5f, 7.2f, 0.0f, coat);
                    }
                    g_line(cx + d * 3.0f, cy - 3.2f, hx - d * 1.2f, hy + 3.2f, chunky ? 9.6f : 7.4f, coat);
                    g_mode(G_MAX);
                } else {
                    g_line(fx0, fy0, fmx, fmy, uw_f, lc);
                    g_line(fmx, fmy, fx1, fy1, lw_f, lc);
                    g_line(bx0, by0, bmx, bmy, uw_b, lc);
                    g_line(bmx, bmy, bx1, by1, lw_b, lc);
                    g_disc(fx1 + d * 1.3f, fy1, chunky ? 2.6f : 2.1f, lc);
                    g_disc(bx1 + d * 1.3f, by1, chunky ? 2.6f : 2.1f, lc);
                }
            }
        }

        /* 5. Head, tall upright Carolina-dog / mutt ears, black face mask on Dog 1, expressions & party hat */
        {
            int barking = (dog->bark_t > 0.0f || dog->state == D_HOWL);
            int happy = (dog->happy_t > 0.0f || bday_t > 0.0f || dog->state == D_CELEB || dog->state == D_ZOOM);
            int blink = (dog->blink_t < 0.12f);
            f32 tilt_e = flop * 0.45f; /* ears tilt back slightly when zooming/jumping, perk upright when alert */

            /* back upright triangular ear (behind top-front of head) */
            {
                f32 be[6] = {
                    hx + d * 0.4f, hy - head_r * 0.72f,
                    hx + d * 5.2f, hy - head_r * 0.58f,
                    hx + d * (3.2f - tilt_e * 0.5f), hy - head_r - (chunky ? 5.6f : 7.0f) + tilt_e * 0.4f
                };
                g_mode(G_PAINT);
                g_fill(be, 3, 0.0f);
                g_mode(G_MAX);
                g_fill(be, 3, chunky ? back_coat : 0.36f);
            }

            /* skull + tapered wedge snout */
            g_mode(G_PAINT);
            g_disc(hx, hy, head_r, coat);
            g_ellipse(snx, sny, chunky ? 5.6f : 5.8f, chunky ? 3.8f : 3.2f, 0.0f, coat);

            /* Dog 1 signature look: black fur near the face (dark muzzle, lips, and eye-mask shading!) */
            if (!chunky) {
                g_ellipse(snx + d * 0.8f, sny + 0.3f, 5.4f, 3.1f, 0.0f, 0.16f);
                g_ellipse(hx + d * 4.2f, hy + 0.5f, 4.2f, 3.4f, 0.0f, 0.24f);
                g_disc(hx + d * 2.8f, hy - 1.6f, 2.8f, 0.28f);
            }
            g_mode(G_MAX);

            /* front upright tall ear (iconic Carolina dog / yellow mutt silhouette!) */
            {
                f32 ex0 = hx - d * 5.0f, ey0 = hy - head_r * 0.48f;
                f32 ex1 = hx + d * 1.0f, ey1 = hy - head_r * 0.72f;
                f32 etx = hx - d * (3.2f + tilt_e * 0.7f);
                f32 ety = hy - head_r - (chunky ? 5.6f : 7.0f) + tilt_e * 0.5f;
                f32 fe[6] = { ex0, ey0, ex1, ey1, etx, ety };
                f32 ie[6] = {
                    lerpf(ex0, ex1, 0.25f), lerpf(ey0, ey1, 0.25f),
                    lerpf(ex0, ex1, 0.76f), lerpf(ey0, ey1, 0.76f),
                    lerpf(0.5f * (ex0 + ex1), etx, 0.70f), lerpf(0.5f * (ey0 + ey1), ety, 0.70f)
                };
                g_mode(G_PAINT);
                g_fill(fe, 3, chunky ? coat : 0.78f);
                g_fill(ie, 3, chunky ? 0.54f : 0.26f);
                g_mode(G_MAX);
                g_line(ex0, ey0, etx, ety, 1.3f, chunky ? coat : 0.34f);
                g_line(ex1, ey1, etx, ety, 1.2f, chunky ? coat : 0.34f);
            }

            /* open bark mouth or happy panting tongue */
            if (barking) {
                f32 jaw[6] = {
                    hx + d * 4.5f, hy + 2.8f,
                    snx + d * 3.5f, sny + 2.0f,
                    snx + d * 1.5f, sny + 6.4f
                };
                g_mode(G_PAINT);
                g_fill(jaw, 3, 0.05f);
                g_mode(G_MAX);
                g_line(hx + d * 4.5f, hy + 2.8f, snx + d * 1.5f, sny + 6.4f, 1.6f, chunky ? coat : 0.35f);
                if (dog->bark_t > 0.0f) {
                    f32 ba = sat(dog->bark_t * 3.0f);
                    f32 bx = nox + d * 5.0f, by2 = noy + 1.0f;
                    f32 a0 = d > 0.0f ? -0.14f : 0.36f;
                    f32 a1 = d > 0.0f ? 0.14f : 0.64f;
                    g_arc(bx, by2, 5.0f + (1.0f - ba) * 4.0f, a0, a1, 1.4f, ba);
                    g_arc(bx, by2, 9.5f + (1.0f - ba) * 6.0f, a0, a1, 1.2f, ba * 0.7f);
                }
            } else if ((happy || spd > 35.0f) && dog->toy_idx < 0 && dog->state != D_TUG) {
                f32 pant = absf(sin_turns(t * 4.0f + (f32)id * 0.3f)) * 1.5f;
                g_line(snx + d * 0.8f, sny + 2.5f, snx + d * 2.0f, sny + 5.7f + pant, 2.3f, 0.96f);
            }

            /* dark button nose + subtle shine */
            g_mode(G_PAINT);
            g_disc(nox, noy, 2.2f, 0.04f);
            g_mode(G_MAX);
            g_disc(nox - d * 0.5f, noy - 0.6f, 0.65f, 0.92f);

            /* expressive eye (crisp & readable on both all-yellow and black-masked faces!) */
            {
                f32 ex = hx + d * 3.0f, ey = hy - 1.5f - head_pitch * 6.0f;
                if (happy && !barking) {
                    f32 ec = chunky ? 0.05f : 0.92f; /* dark ^ on bright yellow face, bright ^ on dark masked face! */
                    g_mode(G_PAINT);
                    g_line(ex - 1.8f, ey + 0.6f, ex, ey - 1.2f, 1.4f, ec);
                    g_line(ex, ey - 1.2f, ex + 1.8f, ey + 0.6f, 1.4f, ec);
                    g_mode(G_MAX);
                } else if (blink) {
                    f32 ec = chunky ? 0.05f : 0.85f;
                    g_mode(G_PAINT);
                    g_line(ex - 1.8f, ey, ex + 1.8f, ey, 1.3f, ec);
                    g_mode(G_MAX);
                } else {
                    g_mode(G_PAINT);
                    g_disc(ex, ey, 1.8f, 0.04f);
                    g_mode(G_MAX);
                    g_disc(ex + d * 0.5f, ey - 0.6f, 0.72f, 1.0f);
                }
            }

            /* Cozy Santa Hat perched neatly between the upright ears! */
            if (bday_t > 0.0f) {
                f32 ha = sat(bday_t * 2.0f);
                f32 px = hx + d * 0.2f, py = hy - head_r + 0.8f;
                f32 tipx = px - d * 9.0f, tipy = py - 7.0f + sin_turns(t * 3.0f + (f32)id * 0.4f) * 1.2f;
                f32 hat1[6] = {
                    px - 5.2f, py + 0.5f,
                    px + 5.2f, py + 0.5f,
                    px - d * 2.5f, py - 10.5f
                };
                f32 hat2[6] = {
                    px - d * 4.5f, py - 5.5f,
                    px - d * 2.0f, py - 10.5f,
                    tipx, tipy
                };
                g_mode(G_PAINT);
                g_fill(hat1, 3, 0.0f);
                g_fill(hat2, 3, 0.0f);
                g_mode(G_MAX);
                g_fill(hat1, 3, 0.65f * ha);
                g_fill(hat2, 3, 0.65f * ha);
                /* fluffy bright Santa hat cuff & dangling pom-pom */
                g_line(px - 5.5f, py + 0.8f, px + 5.5f, py + 0.8f, 3.2f, 1.0f * ha);
                g_disc(tipx, tipy, 2.4f, 1.0f * ha);
            }
        }
    }
}

/* ---- cartoon wrestling tumble cloud ----------------------------------------------------- */
static APART void draw_tumble(f32 x, f32 y, f32 t, f32 a)
{
    int i;
    f32 spin = t * 2.4f;
    g_mode(G_PAINT);
    g_disc(x, y - 18.0f, 25.0f, 0.0f);
    g_mode(G_MAX);
    for (i = 0; i < 6; i++) {
        f32 an = spin + (f32)i / 6.0f;
        f32 px = x + cos_turns(an) * 14.5f, py = y - 18.0f + sin_turns(an) * 10.5f;
        g_disc(px, py, 9.2f + 2.5f * sin_turns(t * 5.0f + (f32)i), (0.65f + 0.3f * (f32)(i & 1)) * a);
    }
    for (i = 0; i < 3; i++) {
        f32 an = -spin * 1.3f + (f32)i * 0.333f;
        f32 c = cos_turns(an), s = sin_turns(an);
        f32 x0 = x + c * 18.0f, y0 = y - 18.0f + s * 13.0f;
        f32 x1 = x + c * 29.0f, y1 = y - 18.0f + s * 22.0f;
        g_line(x0, y0, x1, y1, 3.2f, 0.95f * a);
        g_disc(x1, y1, 2.8f, 1.0f * a);
    }
    draw_star(x - 25.0f, y - 36.0f, 5.0f, t * 1.5f, 0.95f * a);
    draw_star(x + 26.0f, y - 32.0f, 4.2f, -t * 1.7f, 0.9f * a);
}

/* ---- draw one of the 3 indoor toys (stuffed bear, sneaker, or floppy sock!) ------------- */
static APART void draw_one_toy(int idx, f32 t)
{
    const Toy *ty = &toys[idx];
    f32 x = ty->x, y = ty->y - ty->z, sq = 1.0f + 0.22f * ty->squeak;

    if (ty->holder < 0) {
        f32 sh = clampf(1.0f - ty->z * 0.01f, 0.25f, 1.0f);
        g_ellipse(ty->x, ty->y + 2.0f, 7.0f * sh, 2.0f * sh, 0.0f, 0.2f * sh);
    }
    if (ty->holder == 2) {
        /* tug-of-war stretched right between both dogs' mouths! */
        f32 x0 = dogs[0].x + dogs[0].dir * 27.0f, y0 = dogs[0].y - dogs[0].z - 25.0f;
        f32 x1 = dogs[1].x + dogs[1].dir * 27.0f, y1 = dogs[1].y - dogs[1].z - 25.0f;
        f32 mx = 0.5f * (x0 + x1), my = 0.5f * (y0 + y1) + 2.0f * sin_turns(t * 7.0f);
        if (idx == T_SOCK) {
            /* stretched sock in tug-of-war! */
            g_line(x0, y0, mx, my, 4.4f, 0.94f);
            g_line(mx, my, x1, y1, 4.4f, 0.94f);
            g_mode(G_PAINT);
            g_line(x0 + 4.0f, y0 - 2.0f, x0 + 4.0f, y0 + 2.0f, 1.4f, 0.15f);
            g_disc(x1 - 3.0f, y1, 2.0f, 0.5f);
            g_mode(G_MAX);
        } else if (idx == T_PLUSH) {
            /* plush bear stretched between both dogs! */
            g_line(x0, y0, mx, my, 3.0f, 0.9f);
            g_line(mx, my, x1, y1, 3.0f, 0.9f);
            draw_plush_bear(mx, my, 1.0f, 1.0f);
        } else {
            /* tug-of-war over the shoe's shoelace! */
            g_line(x0, y0, mx, my, 1.8f, 0.95f);
            g_line(mx, my, x1, y1, 1.8f, 0.95f);
            draw_shoe(mx, my, 1.0f, 1.0f);
        }
        return;
    }

    if (idx == T_PLUSH)
        draw_plush_bear(x, y, 1.0f * sq, 0.98f);
    else if (idx == T_SHOE)
        draw_shoe(x, y, 1.0f * sq, 0.96f);
    else
        draw_sock(x, y, 1.0f * sq, 0.96f);
}

/* ---- draw particles --------------------------------------------------------------------- */
static APART void draw_parts(f32 t)
{
    int i;
    for (i = 0; i < NPART; i++) {
        Part *p = &parts[i];
        f32 u, a;
        if (p->life <= 0.0f || p->age >= p->life) continue;
        u = p->age / p->life;
        a = 1.0f - u * u;
        switch (p->kind) {
        case P_DUST:
            g_disc(p->x, p->y, p->sz * (0.6f + 0.9f * u), a * 0.55f);
            break;
        case P_HEART:
            draw_heart(p->x + 3.0f * sin_turns(u * 1.4f + (f32)i * 0.2f), p->y, p->sz * (0.75f + 0.3f * ease_out(u * 2.0f)), a * 0.95f);
            break;
        case P_STAR:
            draw_star(p->x, p->y, p->sz * (1.0f - 0.3f * u), t * 1.8f + (f32)i * 0.2f, a);
            break;
        case P_CONFETTI: /* gentle falling snowflakes during Christmas mode */
            draw_star(p->x + 3.0f * sin_turns(u * 1.5f + (f32)i * 0.2f), p->y, p->sz * 0.85f, t * 0.4f + (f32)i * 0.2f, a * 0.9f);
            break;
        case P_Z:
            g_text(p->x + 3.5f * sin_turns(u * 1.1f), p->y, "Z", p->sz * (0.7f + 0.5f * u), 1.4f, a * 0.8f, 1);
            break;
        case P_NOTE:
            g_ellipse(p->x, p->y, 2.8f, 2.0f, 0.0f, a * 0.95f);
            g_line(p->x + 2.4f, p->y, p->x + 2.4f, p->y - 8.0f, 1.3f, a * 0.95f);
            g_line(p->x + 2.4f, p->y - 8.0f, p->x + 6.0f, p->y - 6.0f, 1.4f, a * 0.95f);
            break;
        case P_SQUEAK:
            g_ring(p->x, p->y, p->sz * (0.4f + 1.4f * u), 1.3f, a * 0.85f);
            break;
        case P_SPLASH:
            g_disc(p->x, p->y, p->sz * (1.0f - 0.5f * u), a * 0.8f);
            break;
        }
    }
}

/* ---- helper: release any toy held by dog i ---------------------------------------------- */
static APART void drop_dog_toy(int di)
{
    int ti = dogs[di].toy_idx;
    if (ti >= 0 && ti < NTOY) {
        if (toys[ti].holder == di || toys[ti].holder == 2)
            toys[ti].holder = -1;
        dogs[di].toy_idx = -1;
    }
}

/* ---- main frame update & draw ----------------------------------------------------------- */
static SMALL void cozy_draw(const Vis *vis)
{
    f32 dt = vis->dt, t = vis->t;
    f32 wow = vis->k[1], muffle = vis->k[2], sway = vis->k[3];
    f32 lev = sat(vis->level * 3.0f);
    int i, k, held = 0, hand_held = 0, algo = vis->algo;
    int xmas_ok = (algo == 0 || algo == 4);      /* Christmas Easter egg: WOOF and BOOF only! */
    int cat_mode = (algo == 7);                  /* MEOW: cats outside the windows, dogs freaking out! */

    if (vis->fresh)
        reset_scene(vis);

    spring(&sway_a, &sway_v, sway * 0.85f * sin_turns(t * (0.45f + 0.35f * sway)), 8.0f, dt);
    cur_c += (muffle - cur_c) * minf(1.0f, dt * 6.0f);
    excite = maxf(cat_mode ? 0.95f : 0.15f, excite - dt * 0.14f);
    fast_t = maxf(0.0f, fast_t - dt * 0.8f);
    bday_t = xmas_ok ? maxf(0.0f, bday_t - dt) : 0.0f;
    tumble_t = maxf(0.0f, tumble_t - dt);
    bowl_splash = maxf(0.0f, bowl_splash - dt);

    for (i = 0; i < NVOICE; i++)
        if (vis->v[i].on && vis->v[i].gate) {
            held++;
            if (!vis->v[i].seq)                  /* (the hidden things count a hand's keys: a loop playing back sets nothing off) */
                hand_held++;
        }

    if (held > 0 || lev > 0.04f || cat_mode) quiet_t = 0.0f;
    else quiet_t += dt;

    /* Merry Christmas Mode on 5+ keys held at once (WOOF & BOOF only!) */
    if (xmas_ok && hand_held >= 5 && bday_t <= 0.0f && EGGS_ON) {
        bday_t = 8.5f;
        spawn_burst(P_CONFETTI, 120.0f, 52.0f, 10, 75.0f, 2.2f, 3.5f, vis->rng);
        for (i = 0; i < 2; i++) {
            drop_dog_toy(i);
            dogs[i].state = D_CELEB; dogs[i].state_t = 6.0f; dogs[i].happy_t = 8.0f;
            dogs[i].vz = 140.0f + (f32)i * 25.0f;
        }
    }

    /* Duet Howl on holding 1 single note */
    if (hand_held == 1 && !cat_mode && bday_t <= 0.0f && tumble_t <= 0.0f && sq_t <= 0.0f && EGGS_ON) {
        hold1_t += dt;
        if (hold1_t > 2.6f) {
            for (i = 0; i < 2; i++) {
                drop_dog_toy(i);
                dogs[i].state = D_HOWL; dogs[i].state_t = 0.6f;
                dogs[i].tx = i == 0 ? 94.0f : 146.0f;
                dogs[i].ty = 190.0f;
                dogs[i].dir = i == 0 ? 1.0f : -1.0f;
            }
            if (fractf(t * 1.4f) < dt * 1.5f) {
                spawn_part(P_NOTE, dogs[0].x + 12.0f, dogs[0].y - 52.0f, 8.0f, -26.0f, 1.4f, 1.0f);
                spawn_part(P_NOTE, dogs[1].x - 12.0f, dogs[1].y - 52.0f, -8.0f, -26.0f, 1.4f, 1.0f);
            }
        }
    } else {
        hold1_t = 0.0f;
    }

    /* Hand note Easter egg detectors (Merry Christmas melodies on WOOF/BOOF + Window Squirrel + Treat Jar) */
    if (vis->hand != seen_hand) {
        int midi = ifloor(vis->hand_pitch + 0.5f);
        if (bday_n < 6) bday_hist[bday_n++] = midi;
        else {
            for (i = 0; i < 5; i++) bday_hist[i] = bday_hist[i + 1];
            bday_hist[5] = midi;
        }
        if (xmas_ok && EGGS_ON && bday_t <= 0.0f) {
            int xmas_hit = 0;
            /* "Jingle Bells" E-G-C-D-E (intervals 0, +3, -4, -2, 0) in any key! */
            if (bday_n >= 5) {
                int o = bday_n - 5, r = bday_hist[o];
                if (bday_hist[o + 1] == r + 3 && bday_hist[o + 2] == r - 4
                    && bday_hist[o + 3] == r - 2 && bday_hist[o + 4] == r)
                    xmas_hit = 1;
            }
            /* "We Wish You a Merry Christmas" C-F-F-G-F-E (0, +5, +5, +7, +5, +4) in any key! */
            if (bday_n == 6) {
                int r = bday_hist[0];
                if (bday_hist[1] == r + 5 && bday_hist[2] == r + 5 && bday_hist[3] == r + 7
                    && bday_hist[4] == r + 5 && bday_hist[5] == r + 4)
                    xmas_hit = 1;
            }
            if (xmas_hit) {
                bday_t = 9.0f;
                spawn_burst(P_CONFETTI, 120.0f, 48.0f, 12, 65.0f, 2.5f, 3.2f, vis->rng);
                for (i = 0; i < 2; i++) {
                    drop_dog_toy(i);
                    dogs[i].state = D_CELEB; dogs[i].state_t = 7.0f; dogs[i].happy_t = 8.5f;
                    dogs[i].vz = 155.0f;
                }
            }
        }
        if (midi > rise_last && midi - rise_last <= 4) {
            rise_n++;
            if (rise_n >= 5 && sq_t <= 0.0f && EGGS_ON) {
                sq_t = 4.2f;
                sq_dir = (rng_next(vis->rng) & 1u) ? 1.0f : -1.0f;
                sq_x = sq_dir > 0.0f ? 8.0f : 232.0f;
                rise_n = 0;
                for (i = 0; i < 2; i++) {
                    drop_dog_toy(i);
                    dogs[i].state = D_SQUIRREL; dogs[i].state_t = 4.4f; dogs[i].bark_t = 0.5f;
                }
            }
        } else {
            rise_n = 1;
        }
        rise_last = midi;
    }

    update_jar(vis);
    seen_hand = vis->hand;

    /* React to any new note */
    if (vis->notes != seen_notes) {
        f32 nx = 26.0f + sat((vis->last_pitch - 48.0f) * (1.0f / 36.0f)) * 188.0f;
        int near = absf(dogs[0].x - nx) < absf(dogs[1].x - nx) ? 0 : 1;
        int other = 1 - near;
        seen_notes = vis->notes;
        quiet_t = 0.0f;
        excite = minf(1.0f, excite + 0.22f);
        fast_t = minf(3.0f, fast_t + 0.38f);

        for (i = 0; i < 2; i++) {
            dogs[i].ear_v += 45.0f;
            if (dogs[i].state == D_NAP) {
                dogs[i].state = D_IDLE; dogs[i].nap_t = 0.0f;
                dogs[i].vz = 95.0f; dogs[i].happy_t = 1.5f;
            }
        }

        if (cat_mode) {
            /* MEOW note: both dogs totally lose it, leaping & barking up at the window cats! */
            for (i = 0; i < 2; i++) {
                dogs[i].bark_t = 0.42f;
                if (dogs[i].z < 4.0f) dogs[i].vz = 140.0f + (f32)i * 22.0f;
                spawn_part(P_STAR, dogs[i].x + dogs[i].dir * 12.0f, dogs[i].y - 46.0f, rng_s(vis->rng) * 20.0f, -24.0f, 0.45f, 4.2f);
            }
        } else if (fast_t > 2.3f && tumble_t <= 0.0f && bday_t <= 0.0f && EGGS_ON) {
            tumble_t = 1.85f;
            tumble_x = clampf(0.5f * (dogs[0].x + dogs[1].x), 55.0f, 185.0f);
            tumble_y = clampf(0.5f * (dogs[0].y + dogs[1].y), 170.0f, 204.0f);
            fast_t = 0.0f;
            drop_dog_toy(0); drop_dog_toy(1);
            spawn_burst(P_STAR, tumble_x, tumble_y - 18.0f, 5, 65.0f, 0.7f, 4.5f, vis->rng);
        } else if (sq_t <= 0.0f && bday_t <= 0.0f && tumble_t <= 0.0f) {
            /* pick whichever toy (plush, shoe, sock) is closest to note X */
            int best_t = 0;
            f32 best_d = 9999.0f;
            for (k = 0; k < NTOY; k++) {
                f32 dd = absf(toys[k].x - nx);
                if (dd < best_d) { best_d = dd; best_t = k; }
            }
            active_toy = best_t;

            if (algo == HA_WOOF || algo == HA_YIP || algo == HA_BOOF || algo == HA_WAVE) {
                /* WOOF / YIP / BOOF / WAVE: immediate expressive dog bark animation! */
                int who = vis->last_pitch < 58.0f ? 0 : (vis->last_pitch > 68.0f ? 1 : near);
                dogs[who].bark_t = (algo == HA_BOOF || vis->last_pitch < 56.0f) ? 0.42f : 0.30f;
                dogs[who].tilt_v += (algo == HA_BOOF || vis->last_pitch < 56.0f) ? 7.5f : 5.5f;
                dogs[who].ear_v += 55.0f;
                dogs[who].happy_t = maxf(dogs[who].happy_t, 0.9f);
                if ((algo == HA_YIP || algo == HA_WAVE || vis->last_pitch > 66.0f) && dogs[who].z < 4.0f)
                    dogs[who].vz = 125.0f + wow * 45.0f;
                if (algo == HA_WAVE || held >= 2) {
                    dogs[1 - who].bark_t = 0.36f;
                    dogs[1 - who].tilt_v += 6.0f;
                    dogs[1 - who].ear_v += 45.0f;
                }
            } else if (algo == HA_HOWL || algo == HA_MEOW) {
                /* HOWL / MEOW: tilt head up and sing notes! (Rainy window on MEOW fits sad cat!) */
                dogs[near].state = D_HOWL;
                dogs[near].state_t = 2.0f;
                spawn_part(P_NOTE, dogs[near].x + dogs[near].dir * 18.0f, dogs[near].y - 44.0f,
                           dogs[near].dir * 10.0f, -24.0f, 1.1f, 3.8f);
                if (held >= 2) {
                    dogs[other].state = D_HOWL;
                    dogs[other].state_t = 2.0f;
                }
            } else if (algo == HA_GROWL) {
                /* GROWL: playful tug-of-war / play-bow growl! */
                drop_dog_toy(0); drop_dog_toy(1);
                toys[active_toy].holder = 2;
                toys[active_toy].tug_x = clampf(nx, 76.0f, 164.0f);
                dogs[0].toy_idx = dogs[1].toy_idx = active_toy;
                dogs[0].state = dogs[1].state = D_TUG;
                dogs[0].state_t = dogs[1].state_t = 2.0f;
                dogs[0].happy_t = dogs[1].happy_t = 1.6f;
            } else if (algo == HA_SQUEAK) {
                /* SQUEAK: launch and squeak the indoor toys! */
                Toy *ty = &toys[active_toy];
                if (ty->holder >= 0 && ty->holder < 2) dogs[ty->holder].toy_idx = -1;
                ty->holder = -1;
                ty->vx = (nx - ty->x) * 1.5f + rng_s(vis->rng) * 30.0f;
                ty->vy = (180.0f - ty->y) * 0.8f;
                ty->vz = 135.0f + wow * 55.0f;
                ty->squeak = 1.0f;
                dogs[near].state = D_CHASE; dogs[near].state_t = 2.0f;
                if (dogs[near].z < 4.0f) dogs[near].vz = 110.0f + wow * 40.0f;
                spawn_part(P_SQUEAK, ty->x, ty->y - ty->z, 0.0f, -10.0f, 0.45f, 6.5f);
            } else if (vis->last_pitch < 58.0f) {
                dogs[near].bark_t = 0.38f;
                dogs[near].tilt_v += 5.0f;
                if (absf(dogs[0].x - dogs[1].x) < 68.0f) {
                    dogs[0].state = dogs[1].state = D_WRESTLE;
                    dogs[0].state_t = dogs[1].state_t = 1.8f;
                    dogs[0].happy_t = dogs[1].happy_t = 1.5f;
                    dogs[near].vz = maxf(dogs[near].vz, 95.0f);
                    spawn_part(P_STAR, 0.5f * (dogs[0].x + dogs[1].x), 0.5f * (dogs[0].y + dogs[1].y) - 32.0f, 0.0f, -20.0f, 0.45f, 4.5f);
                } else {
                    dogs[near].state = D_PLAYBOW; dogs[near].state_t = 1.1f;
                    dogs[near].dir = dogs[other].x >= dogs[near].x ? 1.0f : -1.0f;
                    dogs[other].state = D_CHASE; dogs[other].state_t = 1.6f;
                }
            } else if (vis->last_pitch > 71.0f) {
                if (dogs[near].z < 4.0f) {
                    dogs[near].vz = 160.0f + wow * 45.0f;
                    dogs[near].happy_t = 1.4f;
                    spawn_part(P_DUST, dogs[near].x, dogs[near].y, -dogs[near].dir * 18.0f, -8.0f, 0.45f, 3.2f);
                }
                if (algo == 4) {
                    for (i = 0; i < NBUB; i++)
                        if (!bubs[i].on) {
                            bubs[i].on = 1; bubs[i].x = nx; bubs[i].y = 200.0f;
                            bubs[i].r = 5.0f + 4.5f * rng_f(vis->rng);
                            bubs[i].vy = 26.0f + 16.0f * rng_f(vis->rng);
                            bubs[i].ph = rng_f(vis->rng);
                            break;
                        }
                } else {
                    Toy *ty = &toys[active_toy];
                    if (ty->holder >= 0 && ty->holder < 2) dogs[ty->holder].toy_idx = -1;
                    ty->holder = -1;
                    ty->vx = (nx - ty->x) * 1.4f + rng_s(vis->rng) * 35.0f;
                    ty->vy = (180.0f - ty->y) * 0.8f;
                    ty->vz = 130.0f + wow * 55.0f;
                    ty->squeak = 1.0f;
                    spawn_part(P_SQUEAK, ty->x, ty->y - ty->z, 0.0f, -10.0f, 0.4f, 6.0f);
                }
            } else {
                if (held >= 3) {
                    for (i = 0; i < 2; i++) {
                        dogs[i].state = D_CELEB; dogs[i].state_t = 1.8f; dogs[i].happy_t = 2.0f;
                        if (dogs[i].z < 2.0f) dogs[i].vz = 125.0f + (f32)i * 15.0f;
                        spawn_part(P_HEART, dogs[i].x, dogs[i].y - 44.0f, rng_s(vis->rng) * 10.0f, -26.0f, 1.3f, 4.2f);
                    }
                } else if (held == 2) {
                    /* tug-of-war with whichever toy is active (plush, shoe, or sock!) */
                    drop_dog_toy(0); drop_dog_toy(1);
                    toys[active_toy].holder = 2;
                    toys[active_toy].tug_x = clampf(nx, 76.0f, 164.0f);
                    dogs[0].toy_idx = dogs[1].toy_idx = active_toy;
                    dogs[0].state = dogs[1].state = D_TUG;
                    dogs[0].state_t = dogs[1].state_t = 2.2f;
                    dogs[0].happy_t = dogs[1].happy_t = 2.0f;
                } else {
                    Toy *ty = &toys[active_toy];
                    if (ty->holder == 2) { drop_dog_toy(0); drop_dog_toy(1); }
                    else if (ty->holder >= 0) dogs[ty->holder].toy_idx = -1;
                    ty->holder = -1;
                    ty->vx = (nx - ty->x) * 1.9f;
                    ty->vy = ((166.0f + rng_f(vis->rng) * 38.0f) - ty->y) * 1.2f;
                    ty->vz = 90.0f + wow * 45.0f;
                    dogs[near].state = D_CHASE; dogs[near].state_t = 2.4f;
                    dogs[other].state = (rng_f(vis->rng) < 0.45f) ? D_CHASE : D_PLAYBOW;
                    dogs[other].state_t = 1.8f;
                }
            }
        }
    }

    /* Update Window Squirrel */
    if (sq_t > 0.0f) {
        sq_t -= dt;
        sq_x += sq_dir * 66.0f * dt;
        if (sq_x < -16.0f || sq_x > 256.0f) sq_t = 0.0f;
    }

    /* Update Indoor Soap Bubbles (VIBES) */
    if (algo == 4) {
        if (fractf(t * 0.7f) < dt * 0.75f) {
            for (i = 0; i < NBUB; i++)
                if (!bubs[i].on) {
                    bubs[i].on = 1; bubs[i].x = 40.0f + rng_f(vis->rng) * 160.0f;
                    bubs[i].y = 202.0f; bubs[i].r = 4.5f + 4.5f * rng_f(vis->rng);
                    bubs[i].vy = 20.0f + 16.0f * rng_f(vis->rng); bubs[i].ph = rng_f(vis->rng);
                    break;
                }
        }
        for (i = 0; i < NBUB; i++) {
            if (!bubs[i].on) continue;
            bubs[i].y -= bubs[i].vy * dt;
            bubs[i].x += (sin_turns(t * 0.6f + bubs[i].ph) * 16.0f + sway_a * 20.0f) * dt;
            if (bubs[i].y < 34.0f) bubs[i].on = 0;
            for (k = 0; k < 2; k++) {
                f32 nx = dogs[k].x + dogs[k].dir * 22.0f, ny = dogs[k].y - dogs[k].z - 34.0f;
                if (absf(nx - bubs[i].x) < bubs[i].r + 10.0f && absf(ny - bubs[i].y) < bubs[i].r + 10.0f) {
                    bubs[i].on = 0; dogs[k].happy_t = 1.2f;
                    spawn_burst(P_SQUEAK, bubs[i].x, bubs[i].y, 2, 16.0f, 0.35f, bubs[i].r, vis->rng);
                }
            }
        }
    }

    /* Update Spilled Biscuits */
    int any_treat = -1;
    for (i = 0; i < NTREAT; i++) {
        Treat *tr = &treats[i];
        if (!tr->active) continue;
        if (any_treat < 0) any_treat = i;
        if (tr->z > 0.0f || tr->vz > 0.0f) {
            tr->vz -= 360.0f * dt;
            tr->z += tr->vz * dt;
            tr->x += tr->vx * dt;
            tr->y += tr->vy * dt;
            if (tr->z <= 0.0f) {
                tr->z = 0.0f;
                tr->vz = absf(tr->vz) > 45.0f ? -tr->vz * 0.42f : 0.0f;
                tr->vx *= 0.55f; tr->vy *= 0.55f;
            }
            tr->x = clampf(tr->x, 22.0f, 218.0f);
            tr->y = clampf(tr->y, GROUND_MIN + 6.0f, GROUND_MAX - 6.0f);
        }
        for (k = 0; k < 2; k++) {
            if (absf(dogs[k].x - tr->x) < 20.0f && absf(dogs[k].y - tr->y) < 16.0f && tr->z < 16.0f) {
                tr->active = 0; dogs[k].happy_t = 1.6f;
                spawn_part(P_HEART, dogs[k].x, dogs[k].y - 42.0f, 0.0f, -24.0f, 1.0f, 3.6f);
                break;
            }
        }
    }

    /* Update All 3 Indoor Toys (Plush Bear, Sneaker, Sock) */
    for (k = 0; k < NTOY; k++) {
        Toy *ty = &toys[k];
        ty->squeak = maxf(0.0f, ty->squeak - dt * 3.5f);
        if (ty->holder == 2) {
            f32 tgt = ty->tug_x + sin_turns(t * 1.9f) * (12.0f + wow * 10.0f);
            spring(&ty->x, &ty->tug_v, tgt, 10.0f, dt);
            ty->y = 190.0f; ty->z = 27.0f;
            if (dogs[0].state != D_TUG && dogs[1].state != D_TUG) {
                ty->holder = -1;
                if (dogs[0].toy_idx == k) dogs[0].toy_idx = -1;
                if (dogs[1].toy_idx == k) dogs[1].toy_idx = -1;
                ty->vz = 95.0f; ty->vx = rng_s(vis->rng) * 70.0f;
            }
        } else if (ty->holder >= 0) {
            Dog *h = &dogs[ty->holder];
            ty->x = h->x + h->dir * 24.0f;
            ty->y = h->y;
            ty->z = h->z + 27.0f;
        } else {
            ty->vz -= 340.0f * dt;
            ty->x += ty->vx * dt;
            ty->y += ty->vy * dt;
            ty->z += ty->vz * dt;
            if (ty->z <= 0.0f) {
                ty->z = 0.0f;
                if (absf(ty->vz) > 35.0f) {
                    ty->vz = -ty->vz * (0.45f + 0.12f * wow);
                    ty->vx *= 0.78f; ty->vy *= 0.78f;
                } else {
                    ty->vz = 0.0f;
                    ty->vx *= maxf(0.0f, 1.0f - dt * 5.0f);
                    ty->vy *= maxf(0.0f, 1.0f - dt * 5.0f);
                }
            }
            if (ty->x < 18.0f) { ty->x = 18.0f; ty->vx = absf(ty->vx) * 0.7f; }
            if (ty->x > 222.0f) { ty->x = 222.0f; ty->vx = -absf(ty->vx) * 0.7f; }
            if (ty->y < GROUND_MIN + 2.0f) { ty->y = GROUND_MIN + 2.0f; ty->vy = absf(ty->vy) * 0.6f; }
            if (ty->y > GROUND_MAX - 8.0f) { ty->y = GROUND_MAX - 8.0f; ty->vy = -absf(ty->vy) * 0.6f; }
        }
    }

    /* Confetti shower during Birthday Party Mode */
    if (bday_t > 0.0f && fractf(t * 4.5f) < dt * 4.6f) {
        spawn_part(P_CONFETTI, 20.0f + rng_f(vis->rng) * 200.0f, 26.0f,
                   rng_s(vis->rng) * 24.0f + sway_a * 20.0f, 34.0f + rng_f(vis->rng) * 28.0f, 2.2f, 3.2f);
    }

    /* Update Both Dogs AI & Physics */
    for (i = 0; i < 2; i++) {
        Dog *d = &dogs[i], *o = &dogs[1 - i];
        f32 max_spd = 82.0f + excite * 44.0f + wow * 20.0f;
        f32 prev_vz = d->vz;

        d->bark_t = maxf(0.0f, d->bark_t - dt);
        d->happy_t = maxf(0.0f, d->happy_t - dt);
        d->state_t -= dt;
        d->blink_t -= dt;
        if (d->blink_t <= 0.0f) d->blink_t = 2.4f + rng_f(vis->rng) * 3.5f;

        if (quiet_t > (6.5f - muffle * 2.5f) && bday_t <= 0.0f && sq_t <= 0.0f && any_treat < 0 && d->state != D_NAP) {
            drop_dog_toy(i);
            d->state = D_NAP;
            d->circle_t = 1.0f + (f32)i * 0.35f;
            d->nap_t = 0.0f;
        }

        if (d->state_t <= 0.0f && d->state != D_NAP && d->state != D_HOWL) {
            f32 r = rng_f(vis->rng);
            if (any_treat >= 0) {
                d->state = D_CHASE; d->state_t = 2.0f;
            } else if (r < 0.32f) {
                /* spontaneously pick one of the 3 toys (plush, shoe, or sock!) to chase */
                active_toy = (int)(rng_next(vis->rng) % NTOY);
                d->state = D_CHASE; d->state_t = 2.4f + rng_f(vis->rng) * 1.4f;
            } else if (r < 0.54f) {
                d->state = D_WRESTLE; d->state_t = 2.2f + rng_f(vis->rng) * 1.2f;
                o->state = D_WRESTLE; o->state_t = d->state_t;
            } else if (r < 0.70f) {
                d->state = D_PLAYBOW; d->state_t = 1.3f;
                d->dir = o->x >= d->x ? 1.0f : -1.0f;
            } else if (r < 0.85f) {
                d->state = D_ZOOM; d->state_t = 2.2f;
                d->tx = d->x > 120.0f ? 32.0f : 208.0f;
                d->ty = 164.0f + rng_f(vis->rng) * 42.0f;
                d->happy_t = 2.0f;
            } else {
                d->state = D_IDLE; d->state_t = 1.4f + rng_f(vis->rng) * 1.2f;
                d->tx = 36.0f + rng_f(vis->rng) * 168.0f;
                d->ty = 162.0f + rng_f(vis->rng) * 44.0f;
            }
        }

        /* MEOW (algo 7): cats outside the windows -> both dogs freak out, sprint under windows, leap & bark! */
        if (cat_mode) {
            f32 win_x = (i == 0)
                ? (sin_turns(t * 0.34f) >= 0.0f ? 46.0f : 186.0f)
                : (sin_turns(t * 0.41f + 0.35f) >= 0.0f ? 192.0f : 56.0f);
            f32 dx, dy;
            drop_dog_toy(i);
            d->state = D_SQUIRREL; /* looks up at the window! */
            d->state_t = 0.5f;
            if (lev > 0.08f) win_x = vis->last_pitch < 64.0f ? (42.0f + (f32)i * 22.0f) : (176.0f + (f32)i * 22.0f);
            dx = win_x - d->x;
            dy = (GROUND_MIN + (f32)i * 5.0f) - d->y;
            d->vx += (clampf(dx * 5.5f, -165.0f, 165.0f) - d->vx) * minf(1.0f, dt * 9.0f);
            d->vy += (clampf(dy * 4.0f, -95.0f, 95.0f) - d->vy) * minf(1.0f, dt * 7.0f);
            if (absf(dx) > 4.0f) d->dir = dx > 0.0f ? 1.0f : -1.0f;
            if (d->z <= 0.0f && absf(dx) < 38.0f && rng_f(vis->rng) < dt * (3.2f + lev * 4.0f)) {
                d->vz = 130.0f + 35.0f * rng_f(vis->rng);
                d->bark_t = 0.38f;
                spawn_part(P_STAR, d->x + d->dir * 14.0f, d->y - 44.0f, rng_s(vis->rng) * 18.0f, -22.0f, 0.45f, 4.0f);
                spawn_part(P_DUST, d->x, d->y, -d->dir * 20.0f, -6.0f, 0.38f, 3.0f);
            }
            if (d->bark_t <= 0.0f && rng_f(vis->rng) < dt * 2.2f)
                d->bark_t = 0.30f;
        } else if (tumble_t > 0.0f) {
            d->x = tumble_x + (i == 0 ? -10.0f : 10.0f);
            d->y = tumble_y;
            d->vx = d->vy = d->z = d->vz = 0.0f;
            if (tumble_t < 0.08f) {
                d->vx = (i == 0 ? -95.0f : 95.0f);
                d->vz = 115.0f;
                d->dir = i == 0 ? -1.0f : 1.0f;
                d->happy_t = 2.2f;
                d->state = D_IDLE; d->state_t = 1.2f;
            }
        } else if (d->state == D_NAP) {
            f32 rx = i == 0 ? 38.0f : 72.0f, ry = i == 0 ? 198.0f : 206.0f;
            f32 dx = rx - d->x, dy = ry - d->y, dist = sqrtfx(dx * dx + dy * dy);
            if (dist > 6.0f) {
                d->vx = dx / dist * 48.0f; d->vy = dy / dist * 48.0f;
                d->dir = dx >= 0.0f ? 1.0f : -1.0f;
            } else if (d->circle_t > 0.0f) {
                d->circle_t -= dt;
                d->dir = sin_turns(d->circle_t * 1.8f) >= 0.0f ? 1.0f : -1.0f;
                d->vx = d->dir * 18.0f; d->vy = 0.0f;
            } else {
                d->vx = d->vy = 0.0f;
                d->dir = i == 0 ? 1.0f : -1.0f;
                d->nap_t += dt;
                if (fractf(t * 0.55f + (f32)i * 0.5f) < dt * 0.6f)
                    spawn_part(P_Z, d->x + d->dir * 10.0f, d->y - 18.0f, 5.0f, -15.0f, 1.8f, 8.0f);
            }
        } else if (d->state == D_SQUIRREL) {
            f32 dx = clampf(sq_x + (i == 0 ? -16.0f : 16.0f), 26.0f, 214.0f) - d->x;
            f32 dy = (GROUND_MIN + 2.0f) - d->y;
            d->vx += (clampf(dx * 4.5f, -145.0f, 145.0f) - d->vx) * minf(1.0f, dt * 8.0f);
            d->vy += (clampf(dy * 3.5f, -80.0f, 80.0f) - d->vy) * minf(1.0f, dt * 6.0f);
            if (absf(dx) > 4.0f) d->dir = dx > 0.0f ? 1.0f : -1.0f;
            if (d->z <= 0.0f && absf(dx) < 32.0f && rng_f(vis->rng) < dt * 3.0f) {
                d->vz = 125.0f; d->bark_t = 0.35f;
            }
        } else if (d->state == D_CELEB) {
            f32 gx = i == 0 ? 60.0f : 180.0f, gy = 192.0f;
            d->vx += (clampf((gx - d->x) * 3.0f, -85.0f, 85.0f) - d->vx) * minf(1.0f, dt * 6.0f);
            d->vy += (clampf((gy - d->y) * 3.0f, -60.0f, 60.0f) - d->vy) * minf(1.0f, dt * 6.0f);
            d->dir = i == 0 ? 1.0f : -1.0f;
            if (d->z <= 0.0f && fractf(t * 2.2f + (f32)i * 0.25f) < dt * 2.5f) {
                d->vz = 120.0f + wow * 30.0f;
                if (bday_t > 0.0f)
                    spawn_part(P_HEART, d->x, d->y - 48.0f, rng_s(vis->rng) * 12.0f, -24.0f, 1.2f, 3.8f);
            }
        } else if (d->state == D_TUG) {
            int ti = d->toy_idx >= 0 ? d->toy_idx : active_toy;
            f32 gx = toys[ti].x + (i == 0 ? -40.0f : 40.0f), gy = toys[ti].y;
            d->vx += ((gx - d->x) * 7.0f - d->vx) * minf(1.0f, dt * 10.0f);
            d->vy += ((gy - d->y) * 5.0f - d->vy) * minf(1.0f, dt * 8.0f);
            d->dir = i == 0 ? 1.0f : -1.0f;
            if (fractf(t * 3.2f + (f32)i * 0.5f) < dt * 3.4f)
                spawn_part(P_DUST, d->x - d->dir * 12.0f, d->y, -d->dir * 18.0f, -6.0f, 0.4f, 2.8f);
        } else if (d->state == D_WRESTLE) {
            f32 mid = clampf(0.5f * (d->x + o->x), 58.0f, 182.0f);
            f32 want_x = mid + (i == 0 ? -24.0f : 24.0f) + sin_turns(t * 2.4f + (f32)i * 0.5f) * 9.0f;
            f32 want_y = 188.0f + (f32)i * 3.0f;
            d->vx += (clampf((want_x - d->x) * 5.0f, -110.0f, 110.0f) - d->vx) * minf(1.0f, dt * 8.0f);
            d->vy += (clampf((want_y - d->y) * 4.0f, -70.0f, 70.0f) - d->vy) * minf(1.0f, dt * 6.0f);
            d->dir = o->x >= d->x ? 1.0f : -1.0f;
            if (d->z <= 0.0f && absf(d->x - o->x) < 48.0f && rng_f(vis->rng) < dt * 2.0f) {
                d->vz = 100.0f + wow * 35.0f;
                if (rng_f(vis->rng) < 0.5f) d->bark_t = 0.25f;
                spawn_part(P_STAR, mid, d->y - 34.0f, rng_s(vis->rng) * 20.0f, -24.0f, 0.45f, 3.8f);
            }
        } else if (d->state == D_PLAYBOW) {
            d->vx *= maxf(0.0f, 1.0f - dt * 8.0f);
            d->vy *= maxf(0.0f, 1.0f - dt * 8.0f);
            d->dir = o->x >= d->x ? 1.0f : -1.0f;
        } else if (d->state == D_HOWL) {
            f32 dx = d->tx - d->x, dy = d->ty - d->y;
            d->vx += (clampf(dx * 3.5f, -60.0f, 60.0f) - d->vx) * minf(1.0f, dt * 6.0f);
            d->vy += (clampf(dy * 3.5f, -50.0f, 50.0f) - d->vy) * minf(1.0f, dt * 6.0f);
        } else if (d->state == D_ZOOM) {
            f32 dx = d->tx - d->x, dy = d->ty - d->y;
            if (absf(dx) < 18.0f) {
                d->tx = d->x > 120.0f ? 28.0f : 212.0f;
                d->ty = 162.0f + rng_f(vis->rng) * 44.0f;
                if (d->z <= 0.0f) d->vz = 100.0f;
            }
            d->vx += (clampf(dx * 4.0f, -152.0f, 152.0f) - d->vx) * minf(1.0f, dt * 7.0f);
            d->vy += (clampf(dy * 2.5f, -60.0f, 60.0f) - d->vy) * minf(1.0f, dt * 5.0f);
            if (absf(d->vx) > 8.0f) d->dir = d->vx > 0.0f ? 1.0f : -1.0f;
            if (d->z <= 0.0f && fractf(t * 7.0f + (f32)i * 0.5f) < dt * 7.2f)
                spawn_part(P_DUST, d->x - d->dir * 14.0f, d->y, -d->dir * 22.0f, -10.0f, 0.45f, 3.2f);
        } else if (d->state == D_CHASE) {
            Toy *ty = &toys[active_toy];
            f32 gx = ty->x, gy = ty->y;
            if (any_treat >= 0) {
                int best = any_treat;
                f32 bd = 9999.0f;
                for (k = 0; k < NTREAT; k++)
                    if (treats[k].active) {
                        f32 dd = absf(treats[k].x - d->x) + absf(treats[k].y - d->y);
                        if (dd < bd) { bd = dd; best = k; }
                    }
                gx = treats[best].x; gy = treats[best].y;
            } else if (d->toy_idx >= 0) {
                Toy *my = &toys[d->toy_idx];
                gx = o->x > 120.0f ? 42.0f : 198.0f;
                gy = 184.0f;
                if (rng_f(vis->rng) < dt * 0.45f) {
                    my->holder = -1; d->toy_idx = -1;
                    my->vx = (o->x - d->x) * 0.9f; my->vz = 120.0f; my->squeak = 1.0f;
                    spawn_part(P_SQUEAK, my->x, my->y - my->z, 0.0f, -12.0f, 0.4f, 5.5f);
                }
            } else if (algo == 4) {
                for (k = 0; k < NBUB; k++)
                    if (bubs[k].on) { gx = bubs[k].x; gy = clampf(bubs[k].y + 38.0f, GROUND_MIN, GROUND_MAX); break; }
            }
            {
                f32 dx = gx - d->x, dy = gy - d->y, dist = sqrtfx(dx * dx + dy * dy);
                if (dist > 6.0f) {
                    d->vx += (clampf(dx / dist * max_spd, -max_spd, max_spd) - d->vx) * minf(1.0f, dt * 7.0f);
                    d->vy += (clampf(dy / dist * max_spd * 0.7f, -max_spd * 0.7f, max_spd * 0.7f) - d->vy) * minf(1.0f, dt * 7.0f);
                    d->dir = dx >= 0.0f ? 1.0f : -1.0f;
                }
                if (dist < 30.0f && d->z <= 0.0f && (ty->z > 20.0f || algo == 4))
                    d->vz = 140.0f + wow * 30.0f;
                if (any_treat < 0 && d->toy_idx < 0 && ty->holder < 0 && dist < 20.0f && absf(d->z + 22.0f - ty->z) < 26.0f) {
                    ty->holder = i; d->toy_idx = active_toy;
                    d->happy_t = 1.5f; ty->squeak = 1.0f;
                    spawn_part(P_SQUEAK, ty->x, ty->y - ty->z, 0.0f, -10.0f, 0.35f, 5.5f);
                }
                if (any_treat < 0 && ty->holder == 1 - i && dist < 38.0f) {
                    ty->holder = 2; d->toy_idx = o->toy_idx = active_toy;
                    d->state = o->state = D_TUG; d->state_t = o->state_t = 2.4f;
                    ty->tug_x = clampf(0.5f * (d->x + o->x), 74.0f, 166.0f);
                }
            }
        } else {
            f32 dx = d->tx - d->x, dy = d->ty - d->y, dist = sqrtfx(dx * dx + dy * dy);
            if (dist > 8.0f) {
                d->vx += (dx / dist * 44.0f - d->vx) * minf(1.0f, dt * 5.0f);
                d->vy += (dy / dist * 34.0f - d->vy) * minf(1.0f, dt * 5.0f);
                d->dir = dx >= 0.0f ? 1.0f : -1.0f;
            } else {
                d->vx *= maxf(0.0f, 1.0f - dt * 6.0f);
                d->vy *= maxf(0.0f, 1.0f - dt * 6.0f);
            }
        }

        d->x = clampf(d->x + d->vx * dt, 24.0f, 216.0f);
        d->y = clampf(d->y + d->vy * dt, GROUND_MIN, GROUND_MAX);
        if (d->z > 0.0f || d->vz > 0.0f) {
            d->vz -= 430.0f * dt;
            d->z += d->vz * dt;
            if (d->z <= 0.0f) {
                d->z = 0.0f;
                if (prev_vz < -80.0f) {
                    d->ear_v += 32.0f;
                    spawn_part(P_DUST, d->x, d->y, rng_s(vis->rng) * 16.0f, -6.0f, 0.35f, 2.8f);
                }
                d->vz = 0.0f;
            }
        }

        if (d->x > 190.0f && d->y > 206.0f && sqrtfx(d->vx * d->vx + d->vy * d->vy) > 30.0f && bowl_splash <= 0.0f) {
            bowl_splash = 0.5f;
            spawn_burst(P_SPLASH, 206.0f, 211.0f, 4, 34.0f, 0.45f, 1.8f, vis->rng);
        }

        {
            f32 spd = sqrtfx(d->vx * d->vx + d->vy * d->vy);
            f32 wag_r = (d->state == D_NAP && d->circle_t <= 0.0f) ? 0.3f
                      : (1.6f + 3.2f * excite + (d->happy_t > 0.0f || bday_t > 0.0f ? 2.4f : 0.0f) + lev * 2.0f);
            f32 ear_tgt = clampf(-d->vz * 0.03f + (d->bark_t > 0.0f ? 2.5f : 0.0f) + spd * 0.015f, -2.5f, 5.5f);
            f32 tilt_tgt = d->z > 2.0f ? clampf(d->vz * 0.0022f, -0.35f, 0.35f) : 0.0f;
            d->run_ph = fractf(d->run_ph + dt * (0.55f + spd * 0.025f));
            d->wag_ph = fractf(d->wag_ph + dt * wag_r);
            spring_z(&d->ear_flop, &d->ear_v, ear_tgt, 18.0f + wow * 6.0f, 0.42f, dt);
            spring(&d->tilt, &d->tilt_v, tilt_tgt, 14.0f, dt);
        }
    }

    /* Update Particles */
    for (i = 0; i < NPART; i++) {
        Part *p = &parts[i];
        if (p->life <= 0.0f || p->age >= p->life) continue;
        p->age += dt; p->x += p->vx * dt; p->y += p->vy * dt;
        if (p->kind == P_SPLASH) p->vy += 140.0f * dt;
        if (p->kind == P_CONFETTI) p->vx += sway_a * 12.0f * dt;
    }

    /* ---- Draw Scene (back to front) ----------------------------------------------------- */
    draw_backdrop(vis, sway_a);
    draw_jar(vis);

    /* spilled round dog biscuits */
    for (i = 0; i < NTREAT; i++)
        if (treats[i].active) {
            f32 bx = treats[i].x, by = treats[i].y - treats[i].z;
            g_disc(bx, by, 2.7f, 0.95f);
            g_mode(G_PAINT);
            g_disc(bx - 0.6f, by - 0.6f, 0.7f, 0.35f);
            g_mode(G_MAX);
        }

    /* indoor soap bubbles (VIBES) */
    if (algo == 4) {
        for (i = 0; i < NBUB; i++)
            if (bubs[i].on) {
                g_ring(bubs[i].x, bubs[i].y, bubs[i].r, 1.2f, 0.85f);
                g_disc(bubs[i].x - bubs[i].r * 0.35f, bubs[i].y - bubs[i].r * 0.35f, 1.2f, 0.95f);
            }
    }

    /* decorated Christmas tree & MERRY CHRISTMAS! banner */
    if (bday_t > 0.0f) {
        f32 ca = sat(bday_t * 2.0f);
        draw_xmas_tree(120.0f, 188.0f, ca, t);
        if (bday_t > 2.0f) {
            f32 ta = sat((bday_t - 2.0f) * 1.5f) * sat((9.0f - bday_t) * 2.5f);
            g_mode(G_PAINT);
            g_text(120.0f, 64.0f, "MERRY CHRISTMAS!", 11.2f, 5.5f, 0.0f, 1);
            g_mode(G_MAX);
            g_text(120.0f, 64.0f, "MERRY CHRISTMAS!", 11.2f, 1.7f, ta, 1);
        }
    }

    /* free toys on the floor behind dogs */
    for (k = 0; k < NTOY; k++)
        if (toys[k].holder < 0 && toys[k].y < minf(dogs[0].y, dogs[1].y))
            draw_one_toy(k, t);

    if (tumble_t > 0.0f) {
        for (k = 0; k < NTOY; k++)
            if (toys[k].holder < 0 && toys[k].y >= minf(dogs[0].y, dogs[1].y))
                draw_one_toy(k, t);
        draw_tumble(tumble_x, tumble_y, t, sat(tumble_t * 3.0f));
    } else {
        int first = dogs[0].y <= dogs[1].y ? 0 : 1;
        int second = 1 - first;
        draw_dog(&dogs[first], first, vis);
        for (k = 0; k < NTOY; k++)
            if (toys[k].holder == 2 || (toys[k].holder < 0 && toys[k].y >= dogs[first].y && toys[k].y < dogs[second].y))
                draw_one_toy(k, t);
        draw_dog(&dogs[second], second, vis);
        for (k = 0; k < NTOY; k++)
            if ((toys[k].holder >= 0 && toys[k].holder < 2) || (toys[k].holder < 0 && toys[k].y >= dogs[second].y))
                draw_one_toy(k, t);
    }

    draw_parts(t);
}

const InstDef inst_cozy = {
    "HERMOSA",
    {255, 206, 118},
    {"BITE", "ZOOM", "COZY", "WAG"},
    {"WOOF", "GROWL", "HOWL", "YIP", "BOOF", "SQUEAK", "WAVE", "MEOW"},
    {{38, 35, 22, 30}, 0, {0, 60, 100, 55}, {0, 55, 0, 0}, {0, 4, 14, 46}, {0, 3, 1, 60}, {0, 0, 0}},
    0.3f,
    cozy_block, cozy_note, cozy_render, cozy_post, cozy_draw,
};

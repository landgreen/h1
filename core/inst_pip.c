/* h1 - PIPPA: clean basic acoustic piano paired with Pippa, a goofy, bouncy small black Labradoodle.
 * Every algorithm plays the same warm, clean piano sound while switching the illuminated key guide
 * across 10 major and minor keys (5 Major + 5 Minor, lighting every in-key button on the FM-1).
 *
 *   K1 TONE    mellow felt upright to bright concert grand   her singing mouth & curl fluff
 *   K2 WARMTH  unison string shimmer & woody body            her curly body & ears sway gently
 *   K3 DECAY   short damped felt to long ringing sustain     how long her notes ring
 *   K4 HAMMER  soft velvet touch to crisp felt strike        how high she hops on each note
 */
#include "internal.h"
#include "dsp.h"

/* ---- 10 musical keys (5 Major + 5 Minor, including F# MAJ & F# MIN) --------------------- */
/* Roots (0=C..11=B) matching inst_pip.algo[0..9]; indices 5..9 are Natural Minor (0x5AD) */
static const uint8_t PIP_ROOT[NALGO_MAX] = {0, 2, 5, 6, 7, 0, 2, 4, 6, 9};

SMALL uint32_t pip_key_leds(int base)
{
    int a = st.ip[st.inst].algo, k, root;
    uint32_t mask, m = 0;
    if (a < 0 || a >= NALGO_MAX)
        a = 0;
    root = PIP_ROOT[a];
    mask = a >= 5 ? 0x5ADu : 0xAB5u;
    for (k = 0; k < H1_NKEYS; k++) {
        int pc = ((base + k - root) % 12 + 12) % 12;
        if (mask & (1u << pc))
            m |= 1u << k;
    }
    return m;
}

/* ---- sound: clean, basic acoustic piano (identical across all 10 key modes) ------------- */
static struct {
    f32 tone, warmth, decay, hammer, h_dec;
} P;

static SMALL void pip_block(const Blk *b)
{
    P.tone = b->k[0];
    P.warmth = b->k[1];
    P.decay = b->k[2];
    P.hammer = b->k[3];
    P.h_dec = 1.0f - onepole_k(0.0045f + 0.003f * (1.0f - P.hammer), b->sr);
}

static SMALL void pip_note(Voice *v, const Blk *b)
{
    (void)b;
    if (!v->u[0])
        v->u[0] = 0x51A00001u + v->idx * 104729u;
    if (v->env < 0.001f) {
        v->s[0] = v->s[1] = 0.0f;                /* SVF tone filter state */
        v->s[8] = 0.0f;                          /* hammer noise low-pass */
        v->ph[0] = 0.0f;
        v->ph[1] = 0.11f * v->r1;                /* slight phase offset for second unison string */
        v->ph[2] = 0.0f;
        v->ph[3] = 0.0f;
        v->ph[4] = 0.0f;
    }
    v->s[4] = 1.0f;                              /* natural string amplitude decay */
    v->s[5] = 1.0f;                              /* fast overtone/brightness decay */
    v->s[6] = 1.0f;                              /* short felt hammer transient */
    v->s[7] = 0.0f;                              /* smooth anti-click attack ramp */
}

static void pip_render(Voice *v, const Blk *b, f32 *out, int n)
{
    f32 pitch = v->pitch + b->bend;
    f32 f = mtof(pitch), dt, dt1, dt2, dt3, dth;
    f32 reg, tau_amp, tau_br, k_amp, k_br, amp0, amp1, br0, br1, damp, dbr;
    f32 fm_idx, u_mix, g2, g3, hi_taper, h_amt, h_dec, h_env, att, hlp;
    f32 ph0 = v->ph[0], ph1 = v->ph[1], ph2 = v->ph[2], ph3 = v->ph[3], ph4 = v->ph[4];
    f32 flp_s[2];
    Svf flp;
    uint32_t rng = v->u[0];
    int i;

    if (f > 0.42f * b->sr) f = 0.42f * b->sr;
    dt = f * b->isr;

    /* Subtle dual-string unison detuning & gentle piano string inharmonicity */
    {
        f32 det = (0.00035f + 0.0020f * P.warmth * P.warmth) * (1.0f + 0.3f * (v->r2 - 0.5f));
        dt1 = dt * (1.0f + det);
        dt2 = dt * 2.0004f;
        dt3 = dt * 3.0018f;
        g2 = dt2 < 0.42f ? sat((0.44f - dt2) * 16.0f) : 0.0f;
        g3 = dt3 < 0.42f ? sat((0.44f - dt3) * 16.0f) : 0.0f;
        dth = clampf(f * 2.4f, 220.0f, 1700.0f) * b->isr;
    }

    /* Natural pitch-tracked acoustic decay: bass rings longer, treble decays faster */
    reg = clampf((pitch - 60.0f) * (1.0f / 24.0f), -1.5f, 1.5f);
    tau_amp = 0.72f * exp2fx(P.decay * 3.4f - reg * 0.65f);
    tau_br = (0.13f + 0.34f * P.tone) * exp2fx(-reg * 0.55f);
    k_amp = 1.0f - onepole_k(tau_amp, b->sr / (f32)CTRL);
    k_br = 1.0f - onepole_k(tau_br, b->sr / (f32)CTRL);

    amp0 = v->s[4];
    amp1 = amp0 * k_amp;
    br0 = v->s[5];
    br1 = br0 * k_br;
    damp = (amp1 - amp0) / (f32)n;
    dbr = (br1 - br0) / (f32)n;

    hi_taper = sat((92.0f - pitch) * (1.0f / 40.0f));
    fm_idx = (0.12f + 0.38f * P.tone) * VEL_FM(v) * (0.35f + 0.65f * hi_taper);
    u_mix = 0.22f + 0.68f * P.warmth;
    h_amt = (0.04f + 0.24f * P.hammer) * VEL_FM(v);
    h_dec = P.h_dec;
    h_env = v->s[6];
    att = v->s[7];
    hlp = v->s[8];

    /* Clean Butterworth 2-pole low-pass tracking key pitch, TONE knob, and attack brightness */
    {
        f32 fc = f * (1.9f + 7.2f * P.tone * P.tone + 4.8f * br0 * (0.35f + 0.65f * P.tone));
        fc = clampf(fc, 240.0f, 11500.0f);
        svf_set(&flp, fc, 0.707f, b->isr);
    }
    flp_s[0] = v->s[0];
    flp_s[1] = v->s[1];

    {
        f32 amp = amp0, br = br0;
        f32 body_w = 0.24f + 0.16f * P.warmth;
        f32 harm3_w = 0.09f + 0.12f * P.tone;
        f32 br_floor = 0.10f + 0.14f * P.tone;
        for (i = 0; i < n; i++) {
            f32 s2 = g2 > 0.0f ? tsin(ph2) : 0.0f;
            f32 s3 = g3 > 0.0f ? tsin(ph3) : 0.0f;
            f32 br_e = br_floor + (1.0f - br_floor) * br;
            f32 mod = br_e * fm_idx * (0.68f * s2 + 0.32f * s3);
            f32 sa = tsin(ph0 + mod * 0.15f);
            f32 sb = tsin(ph1 + mod * 0.11f);
            f32 sig = (1.0f - u_mix) * sa + u_mix * (0.54f * sa + 0.46f * sb);
            f32 lp, bp;

            sig += body_w * (0.35f + 0.65f * br_e) * s2 * g2;
            sig += harm3_w * br_e * s3 * g3;

            if (h_env > 0.001f) {
                f32 hn = noise_s(&rng);
                hlp += (hn - hlp) * 0.20f;
                sig += h_env * h_amt * (0.62f * tsin(ph4) + 0.38f * hlp);
                h_env *= h_dec;
            }

            SVF_TICK(flp, flp_s, sig, lp, bp);
            (void)bp;

            att += (1.0f - att) * 0.045f;
            out[i] = lp * amp * att * 0.88f;

            amp += damp;
            br += dbr;
            ph0 += dt;  if (ph0 >= 1.0f) ph0 -= 1.0f;
            ph1 += dt1; if (ph1 >= 1.0f) ph1 -= 1.0f;
            ph2 += dt2; if (ph2 >= 1.0f) ph2 -= 1.0f;
            ph3 += dt3; if (ph3 >= 1.0f) ph3 -= 1.0f;
            ph4 += dth; if (ph4 >= 1.0f) ph4 -= 1.0f;
        }
    }

    v->ph[0] = ph0;
    v->ph[1] = ph1;
    v->ph[2] = ph2;
    v->ph[3] = ph3;
    v->ph[4] = ph4;
    v->s[0] = flp_s[0];
    v->s[1] = flp_s[1];
    v->s[4] = amp1;
    v->s[5] = br1;
    v->s[6] = h_env;
    v->s[7] = att;
    v->s[8] = hlp;
    v->u[0] = rng;
}

/* ---- picture: PIPPA — big goofy black Labradoodle on an inverted white chiptune screen -- */
#define NFX 14
enum { FX_HEART, FX_NOTE, FX_STAR, FX_Z };

static struct { f32 x, y, vx, vy, age, life; uint8_t kind; } fx[NFX];
static f32 hop, hopv, str, strv, mouth_o, blink, look_x, look_v, wob_ph;
static f32 ear_b, ear_v, px, px_v, idle_t, spin_t, shake_t, happy_t, blep_t;
static f32 tilt, tilt_tgt, wave_t, bow_t, sniff_t, last_p, tap_t;
static f32 treat_x, treat_y, treat_vx, treat_vy;
static int treat_on, last_algo, wave_side;
static uint32_t seen;
static int dance;
/* (hidden) a run of eight rising notes: 1UP super-jump + CUE_PIP! */
static f32 run_p, run_t, up_t;
static int run_n;
static uint32_t run_seen;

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

/* Curly black Labradoodle fur puff-ring: crisp white curly stroke around jet-black coat! */
static APART void draw_fluff(f32 cx, f32 cy, f32 rx, f32 ry, int n, f32 pr)
{
    int i;
    for (i = 0; i < n; i++) {
        f32 an = (f32)i / (f32)n;
        g_disc(cx + cos_turns(an) * rx, cy + sin_turns(an) * ry, pr, 1.0f);
    }
    for (i = 0; i < n; i++) {
        f32 an = (f32)i / (f32)n;
        g_disc(cx + cos_turns(an) * (rx * 0.94f), cy + sin_turns(an) * (ry * 0.94f), maxf(1.2f, pr - 1.9f), 0.0f);
    }
    g_ellipse(cx, cy, maxf(1.0f, rx * 0.98f), maxf(1.0f, ry * 0.98f), 0.0f, 0.0f);
}

static APART void draw_heart(f32 x, f32 y, f32 s, f32 ink)
{
    f32 tri[6] = { x - s, y - s * 0.05f, x + s, y - s * 0.05f, x, y + s * 1.15f };
    g_disc(x - s * 0.48f, y - s * 0.25f, s * 0.56f, ink);
    g_disc(x + s * 0.48f, y - s * 0.25f, s * 0.56f, ink);
    g_fill(tri, 3, ink);
}

static APART void draw_hat(int algo, f32 hx, f32 hy, f32 sx, f32 sy, f32 t, f32 lookr, f32 tl)
{
    int i;
    f32 htx = hx + tl * 6.0f;
    f32 ty = hy - 39.0f * sy;
    switch (algo) {
    default:
    case 0: { /* PULSE: cute hair bow on top of her curly black head (white stroke + black bow) */
        f32 lo[6] = { htx, ty, htx - 18.0f * sx, ty - 9.0f, htx - 16.5f * sx, ty + 9.0f };
        f32 ro[6] = { htx, ty, htx + 18.0f * sx, ty - 9.0f, htx + 16.5f * sx, ty + 9.0f };
        f32 l[6] = { htx, ty, htx - 15.0f * sx, ty - 6.8f, htx - 13.8f * sx, ty + 6.8f };
        f32 r[6] = { htx, ty, htx + 15.0f * sx, ty - 6.8f, htx + 13.8f * sx, ty + 6.8f };
        g_fill(lo, 3, 1.0f); g_fill(ro, 3, 1.0f);
        g_fill(l, 3, 0.0f); g_fill(r, 3, 0.0f);
        g_disc(htx, ty, 5.2f, 1.0f);
        g_disc(htx, ty, 3.2f, 0.0f);
        break;
    }
    case 1: { /* STAIRS: tiny royal crown in black with white trim */
        g_line(htx - 17.5f, ty + 2.0f, htx + 17.5f, ty + 2.0f, 5.8f, 1.0f);
        g_line(htx - 17.5f, ty + 2.0f, htx + 17.5f, ty + 2.0f, 3.0f, 0.0f);
        g_line(htx - 17.5f, ty + 2.0f, htx - 19.0f, ty - 14.0f, 2.8f, 0.0f);
        g_line(htx - 19.0f, ty - 14.0f, htx - 8.0f, ty - 5.0f, 2.6f, 0.0f);
        g_line(htx - 8.0f, ty - 5.0f, htx, ty - 18.0f, 2.6f, 0.0f);
        g_line(htx, ty - 18.0f, htx + 8.0f, ty - 5.0f, 2.6f, 0.0f);
        g_line(htx + 8.0f, ty - 5.0f, htx + 19.0f, ty - 14.0f, 2.6f, 0.0f);
        g_line(htx + 19.0f, ty - 14.0f, htx + 17.5f, ty + 2.0f, 2.8f, 0.0f);
        break;
    }
    case 2: { /* PWM: goofy spinning propeller beanie */
        f32 pw = 18.0f * sin_turns(t * 4.0f);
        g_arc(htx, ty + 6.0f, 18.0f, 0.52f, 0.98f, 6.0f, 1.0f);
        g_arc(htx, ty + 6.0f, 18.0f, 0.52f, 0.98f, 3.0f, 0.0f);
        g_line(htx, ty - 12.0f, htx, ty - 20.0f, 2.8f, 0.0f);
        g_line(htx - pw, ty - 20.0f, htx + pw, ty - 20.0f, 3.4f, 0.0f);
        break;
    }
    case 3: /* TRIAD: orbiting chiptune stars */
        for (i = 0; i < 3; i++) {
            f32 an = t * 0.9f + (f32)i * 0.333f;
            f32 sx2 = htx + cos_turns(an) * 42.0f, sy2 = ty - 7.0f + sin_turns(an) * 7.0f;
            g_line(sx2 - 5.5f, sy2, sx2 + 5.5f, sy2, 2.0f, 0.0f);
            g_line(sx2, sy2 - 5.5f, sx2, sy2 + 5.5f, 2.0f, 0.0f);
        }
        break;
    case 4: /* LEAP: bouncy bunny ears headband */
        for (i = -1; i <= 1; i += 2) {
            f32 ex = htx + (f32)i * 13.5f;
            g_ellipse(ex + (f32)i * 3.0f, ty - 14.0f, 5.8f, 15.5f, 2.5f, 0.0f);
        }
        break;
    case 5: { /* WAVE: cool retro sunglasses over her eyes (crisp white frames on black face!) */
        f32 gx = hx + lookr * 6.5f, gy = hy - 8.0f * sy;
        f32 dy = tl * 3.5f;
        g_rect(gx - 26.0f, gy - 7.0f - dy, 21.0f, 13.5f, 1.0f);
        g_rect(gx + 5.0f, gy - 7.0f + dy, 21.0f, 13.5f, 1.0f);
        g_rect(gx - 23.5f, gy - 4.5f - dy, 16.0f, 8.5f, 0.0f);
        g_rect(gx + 7.5f, gy - 4.5f + dy, 16.0f, 8.5f, 0.0f);
        g_line(gx - 27.0f, gy - 6.0f - dy, gx + 27.0f, gy - 6.0f + dy, 2.8f, 1.0f);
        g_line(gx - 20.0f, gy - 2.5f - dy, gx - 14.5f, gy + 2.5f - dy, 2.0f, 1.0f);
        g_line(gx + 11.5f, gy - 2.5f + dy, gx + 17.0f, gy + 2.5f + dy, 2.0f, 1.0f);
        break;
    }
    case 6: /* NOISE: extra goofy static-poof black curls! */
        for (i = 0; i < 6; i++) {
            f32 an = 0.55f + (f32)i * 0.08f + 0.03f * sin_turns(t * 7.0f + (f32)i);
            g_disc(htx + cos_turns(an) * 44.0f, hy + sin_turns(an) * 41.0f, 5.5f, 0.0f);
        }
        break;
    case 7: /* DUO: cozy DJ headphones over her fluffy ears! */
        g_arc(hx, hy - 3.0f, 43.0f, 0.52f, 0.98f, 6.4f, 1.0f);
        g_arc(hx, hy - 3.0f, 43.0f, 0.52f, 0.98f, 3.6f, 0.0f);
        g_ellipse(hx - 43.0f, hy + 6.0f, 8.2f, 15.0f, 0.0f, 1.0f);
        g_ellipse(hx + 43.0f, hy + 6.0f, 8.2f, 15.0f, 0.0f, 1.0f);
        g_ellipse(hx - 43.0f, hy + 6.0f, 6.0f, 12.5f, 0.0f, 0.0f);
        g_ellipse(hx + 43.0f, hy + 6.0f, 6.0f, 12.5f, 0.0f, 0.0f);
        break;
    }
}

static APART void one_up(const Vis *vis)
{
    int i;
    if (vis->hand != run_seen) {
        run_seen = vis->hand;
        if (run_t > 3.0f)
            run_n = 0;
        if (run_n >= 0)
            run_n = vis->hand_pitch > run_p && run_t < 0.5f ? run_n + 1 : 1;
        run_p = vis->hand_pitch;
        run_t = 0.0f;
        if (run_n == 8 && EGGS_ON) {
            run_n = -1;
            up_t = 1.0f;
            hopv = -520.0f;
            happy_t = 2.6f;
            eng_cue(CUE_PIP);
            for (i = 0; i < 6; i++)
                spawn_fx((i & 1) ? FX_HEART : FX_STAR, 120.0f + px + 40.0f * rng_s(vis->rng), 100.0f,
                         96.0f * rng_s(vis->rng), -(70.0f + 90.0f * rng_f(vis->rng)), 1.3f);
        }
    }
    run_t += vis->dt;
    if (up_t > 0.0f) {
        f32 u = 1.0f - up_t;
        up_t -= vis->dt * 0.45f;
        g_text(196.0f, 52.0f - 28.0f * ease_out(u), "1UP!", 15.0f, 2.4f, 1.0f - sat(up_t * 4.0f), 1);
    }
}

static SMALL void pip_draw(const Vis *vis)
{
    f32 dt = vis->dt, t = vis->t, lvl = 0.0f, wob = vis->k[1] * 0.45f, ham = vis->k[3];
    f32 cx, by, hx, hy, sx, sy, sway, flip_s, zoom, bow_a, look_tgt;
    int i, held = 0, blinking, sleeping, happy, hat = vis->algo & 7;

    if (vis->fresh) {
        hop = hopv = str = strv = mouth_o = up_t = 0.0f;
        ear_b = ear_v = px = px_v = idle_t = spin_t = shake_t = happy_t = blep_t = 0.0f;
        tilt = tilt_tgt = bow_t = sniff_t = last_p = 0.0f;
        tap_t = 9.0f;
        wave_t = 1.4f; /* friendly paw wave hello on entry! */
        wave_side = 1;
        last_algo = vis->algo;
        treat_on = 0;
        run_n = 0; run_seen = vis->hand; seen = vis->notes;
        for (i = 0; i < NFX; i++) fx[i].life = 0.0f;
    }
    for (i = 0; i < NVOICE; i++)
        if (vis->v[i].on) {
            if (vis->v[i].env > lvl) lvl = vis->v[i].env;
            if (vis->v[i].gate) held++;
        }

    /* switching keys -> curious puppy head-tilt + happy ear perk! */
    if (vis->algo != last_algo) {
        last_algo = vis->algo;
        tilt_tgt = tilt_tgt >= 0.0f ? -1.0f : 1.0f;
        ear_v += 46.0f;
        happy_t = maxf(happy_t, 0.9f);
    }

    if (held > 0 || lvl > 0.03f) {
        idle_t = 0.0f;
        sniff_t = 0.0f;
    } else {
        idle_t += dt;
    }
    tap_t += dt;

    /* 3+ note chord -> goofy Labradoodle zoomie spin! */
    if (held >= 3 && spin_t <= 0.0f && EGGS_ON) {
        spin_t = 1.4f;
        happy_t = 2.0f;
        spawn_fx(FX_HEART, 120.0f + px, 42.0f, rng_s(vis->rng) * 18.0f, -32.0f, 1.3f);
    }

    /* a new note: Pippa hops, tippy-tap dances, waves, tilts, and emits happy notes */
    if (vis->notes != seen) {
        f32 kick = 130.0f + ham * 140.0f;
        seen = vis->notes;
        hopv = -kick;
        strv += 2.2f;
        ear_v += 60.0f;
        dance ^= 1;
        happy_t = maxf(happy_t, 0.7f);
        blep_t = 0.0f;
        sniff_t = 0.0f;
        /* quick double-tap of the same note -> enthusiastic paw wave hello! */
        if (absf(vis->last_pitch - last_p) < 0.5f && tap_t < 0.36f && wave_t <= 0.0f && EGGS_ON) {
            wave_t = 1.15f;
            wave_side = dance ? 1 : -1;
            tilt_tgt = (f32)wave_side * 0.85f;
            spawn_fx(FX_HEART, 120.0f + px + (f32)wave_side * 38.0f, 76.0f, (f32)wave_side * 12.0f, -32.0f, 1.1f);
        } else if ((vis->notes & 3u) == 2) {
            /* playful head-tilt alternating with phrases */
            tilt_tgt = (vis->last_pitch > 64.0f ? 0.8f : -0.8f) * (dance ? 1.0f : -0.4f);
        } else {
            tilt_tgt *= 0.35f;
        }
        last_p = vis->last_pitch;
        tap_t = 0.0f;
        /* playful musical note or heart floating up when she sings */
        spawn_fx((vis->notes & 3u) == 0 ? FX_HEART : FX_NOTE,
                 120.0f + px + (dance ? 44.0f : -44.0f), 78.0f + hop,
                 (dance ? 22.0f : -22.0f), -42.0f - 20.0f * rng_f(vis->rng), 1.05f);
        /* low bass note -> goofy full-body fluff-shake sneeze with popping stars! */
        if (vis->last_pitch < 56.0f && EGGS_ON) {
            shake_t = 0.7f;
            spawn_fx(FX_STAR, 120.0f + px - 46.0f, 96.0f, -34.0f, -18.0f, 0.65f);
            spawn_fx(FX_STAR, 120.0f + px + 46.0f, 96.0f, 34.0f, -18.0f, 0.65f);
        }
        /* high note -> toss a floating treat for Pippa to track with her eyes and leap-catch! */
        if (vis->last_pitch > 74.0f && !treat_on && EGGS_ON) {
            treat_on = 1;
            treat_x = vis->last_pitch > 82.0f ? 216.0f : 24.0f;
            treat_y = 54.0f;
            treat_vx = (120.0f + px - treat_x) * 1.15f;
            treat_vy = -115.0f;
        }
    }

    /* autonomous idle life: curious screen-sniff lean-in, big pre-nap stretch play-bow, and blep! */
    if (idle_t > 2.8f && idle_t < 4.5f && sniff_t <= 0.0f && wave_t <= 0.0f) {
        sniff_t = 1.65f;
        tilt_tgt = rng_s(vis->rng) > 0.0f ? 0.9f : -0.9f;
    }
    if (idle_t > 5.4f && idle_t < 6.4f && bow_t <= 0.0f)
        bow_t = 0.95f; /* big cozy stretch right before curling up to nap! */

    /* update flying treat & Pippa catching it! */
    if (treat_on) {
        treat_vy += 320.0f * dt;
        treat_x += treat_vx * dt;
        treat_y += treat_vy * dt;
        if (absf(treat_x - (120.0f + px)) < 38.0f && absf(treat_y - (88.0f + hop)) < 40.0f) {
            treat_on = 0;
            happy_t = 1.8f;
            hopv = minf(hopv, -220.0f);
            spawn_fx(FX_HEART, treat_x, treat_y - 12.0f, 0.0f, -34.0f, 1.2f);
            spawn_fx(FX_STAR, treat_x - 14.0f, treat_y, -26.0f, -26.0f, 0.7f);
            spawn_fx(FX_STAR, treat_x + 14.0f, treat_y, 26.0f, -26.0f, 0.7f);
        } else if (treat_y > 210.0f) {
            treat_on = 0;
        }
    }

    spin_t = maxf(0.0f, spin_t - dt);
    shake_t = maxf(0.0f, shake_t - dt);
    happy_t = maxf(0.0f, happy_t - dt);
    wave_t = maxf(0.0f, wave_t - dt);
    bow_t = maxf(0.0f, bow_t - dt);
    sniff_t = maxf(0.0f, sniff_t - dt);
    if (idle_t > 1.8f && idle_t < 6.0f && sniff_t <= 0.0f) blep_t = sat((idle_t - 1.8f) * 1.5f);
    else blep_t = maxf(0.0f, blep_t - dt * 4.0f);

    spring_z(&hop, &hopv, 0.0f, 15.0f, 0.44f, dt);
    hop = clampf(hop, -30.0f, 18.0f);
    spring_z(&str, &strv, 0.0f, 20.0f, 0.38f, dt);
    spring_z(&ear_b, &ear_v, clampf(hop * 0.18f, -10.0f, 14.0f), 18.0f, 0.40f, dt);
    mouth_o += (lvl - mouth_o) * minf(1.0f, dt * 26.0f);
    look_tgt = treat_on ? clampf((treat_x - (120.0f + px)) * 0.025f, -1.0f, 1.0f)
                        : (vis->last_pitch > 67.0f ? 1.0f : (vis->last_pitch < 57.0f ? -1.0f : 0.0f));
    spring(&look_x, &look_v, look_tgt, 12.0f, dt);
    spring(&px, &px_v, look_x * 30.0f, 5.5f, dt);
    tilt += ((idle_t > 6.5f ? 0.0f : tilt_tgt) - tilt) * minf(1.0f, dt * 7.0f);

    wob_ph = fractf(wob_ph + dt * (0.9f + wob * 1.4f));

    blink -= dt;
    if (blink < -0.12f) blink = 1.8f + 2.8f * rng_f(vis->rng);
    sleeping = (idle_t > 6.5f);
    blinking = (blink < 0.0f && mouth_o < 0.2f);
    happy = (happy_t > 0.0f || spin_t > 0.0f || up_t > 0.0f || wave_t > 0.0f);

    if (sleeping && fractf(t * 0.55f) < dt * 0.6f)
        spawn_fx(FX_Z, 154.0f + px, 102.0f, 8.0f, -18.0f, 1.8f);

    /* Fill screen crisp white (matching ui_frame's name fade-in smoothly via fast 32-bit word fill) */
    {
        f32 bg_a = vis->enter < 0.55f ? 0.3f : 0.3f + 0.7f * smooth01((vis->enter - 0.55f) / 0.4f);
        uint32_t bg = (uint32_t)(bg_a * 255.0f + 0.5f) * 0x01010101u;
        for (i = 0; i < FB_W * FB_H / 4; i++)
            g_fb_w[i] = bg;
    }
    g_mode(G_PAINT);

    /* compute Pippa's bigger (1/3 larger!) bouncy position, stretch, play-bow & sniff lean-in */
    bow_a = sat(bow_t * 2.5f) * (bow_t < 0.3f ? bow_t / 0.3f : 1.0f);
    zoom = 1.0f + 0.11f * sin_turns(sat(sniff_t / 1.65f) * 0.5f);
    sway = wob * 10.0f * sin_turns(wob_ph) + (shake_t > 0.0f ? 9.0f * sin_turns(t * 12.0f) * sat(shake_t * 3.0f) : 0.0f);
    flip_s = spin_t > 0.0f ? cos_turns(spin_t * 2.2f) : 1.0f;
    sy = (1.0f + str * 0.22f - bow_a * 0.12f) * zoom;
    sx = (1.0f - str * 0.14f + bow_a * 0.12f) * (0.35f + 0.65f * absf(flip_s)) * zoom;
    cx = 120.0f + px + sway;
    by = 138.0f + hop + (sleeping ? 36.0f : (bow_a * 14.0f)) + 2.4f * sin_turns(t * (sleeping ? 0.45f : 0.75f));
    hx = cx + look_x * 5.5f * sx + tilt * 5.0f + (blep_t > 0.1f ? 4.5f * blep_t : 0.0f);
    hy = by - (sleeping ? 16.0f : (56.0f * sy - bow_a * 18.0f));

    /* soft light-gray ground shadow on the white backdrop */
    {
        f32 sh = clampf(1.0f + hop * 0.008f, 0.35f, 1.0f) * zoom;
        g_ellipse(cx, 205.0f, 54.0f * sh, 7.2f * sh, 0.0f, 1.0f - 0.18f * sh);
    }

    /* 1. Big curly black body + connected longer Labradoodle legs, tippy-taps & paw wave! (NO tail!) */
    {
        f32 bw = (sleeping ? 54.0f : 43.0f) * sx;
        f32 bh = (sleeping ? 28.0f : 34.0f) * sy;
        draw_fluff(cx, by, bw, bh, 12, 10.4f + vis->k[0] * 1.8f);
        if (!sleeping) {
            /* longer fluffy black legs & feet: tippy-taps when playing, splay on play-bow, wave hello! */
            f32 tap = held > 0 ? absf(sin_turns(t * 4.5f)) * 5.0f : 0.0f;
            f32 lift_l = (dance && lvl > 0.02f) ? 10.0f : (dance ? tap : 0.0f);
            f32 lift_r = (!dance && lvl > 0.02f) ? 10.0f : (!dance ? tap : 0.0f);
            for (i = -1; i <= 1; i += 2) {
                int waving = (wave_t > 0.0f && i == wave_side);
                f32 lx = cx + (f32)i * ((22.0f + bow_a * 11.0f) * sx);
                f32 ly = by + 60.0f - bow_a * 10.0f - (i < 0 ? lift_l : lift_r);
                f32 px2 = lx + (f32)i * (2.5f + bow_a * 5.0f) * sx;
                if (!waving) {
                    /* continuous jet-black fluffy doodle leg + longer paw with crisp white toe & ankle strokes */
                    g_line(lx, by + 20.0f, lx, ly, 12.2f, 0.0f);
                    g_disc(lx - 3.4f * sx, by + 39.0f, 4.8f, 0.0f);
                    g_disc(lx + 3.4f * sx, by + 44.0f, 4.8f, 0.0f);
                    g_ellipse(px2, ly + 2.5f, 10.0f * sx, 6.0f, 0.0f, 0.0f);
                    g_disc(px2 - 5.4f * sx, ly + 4.0f, 3.8f, 0.0f);
                    g_disc(px2, ly + 5.0f, 4.0f, 0.0f);
                    g_disc(px2 + 5.4f * sx, ly + 4.0f, 3.8f, 0.0f);
                    /* subtle white toe-separation ticks & ankle curl */
                    g_line(px2 - 2.6f * sx, ly + 3.0f, px2 - 2.6f * sx, ly + 7.4f, 1.5f, 1.0f);
                    g_line(px2 + 2.6f * sx, ly + 3.0f, px2 + 2.6f * sx, ly + 7.4f, 1.5f, 1.0f);
                    g_arc(lx, by + 32.0f, 6.8f * sx, 0.08f, 0.42f, 1.7f, 1.0f);
                }
            }
            /* subtle white curly fur-tuft strokes & collar tag on her black chest */
            g_disc(cx, by - 4.0f * sy, 4.6f, 1.0f);
            g_arc(cx - 13.0f * sx, by + 8.0f, 7.5f * sx, 0.08f, 0.42f, 1.8f, 1.0f);
            g_arc(cx + 13.0f * sx, by + 13.0f, 7.0f * sx, 0.08f, 0.42f, 1.8f, 1.0f);
            g_arc(cx - 1.5f * sx, by + 21.0f, 6.5f * sx, 0.08f, 0.42f, 1.8f, 1.0f);
        }
    }

    /* 2. Bigger fluffy curly black Labradoodle head, floppy tilting ears, long shaggy nose fur & expressive face! */
    {
        f32 hw = 39.0f * sx, hh = 34.0f * sy;
        f32 ef = ear_b + (shake_t > 0.0f ? 9.0f * sin_turns(t * 12.0f) : 0.0f);
        f32 mx = hx + look_x * 7.0f * sx, my = hy + 17.5f * sy;
        /* fluffy floppy curly poodle ears on left & right (tilt asymmetrically with curious head-tilt!) */
        for (i = -1; i <= 1; i += 2) {
            f32 ex = hx + (f32)i * (41.0f * sx + ef * 0.65f);
            f32 ey = hy + 10.0f - ef * 0.85f + (f32)i * tilt * 6.0f + (sleeping ? 6.0f : 0.0f);
            draw_fluff(ex, ey, 12.5f * sx, 24.5f * sy, 8, 8.2f);
        }
        /* curly black head with crisp white separating stroke */
        draw_fluff(hx, hy, hw, hh, 12, 9.8f + vis->k[0] * 1.8f);

        /* longer shaggy Labradoodle fur around her nose (sweeping fluffy mustache cheeks + longer beard!) */
        {
            g_ellipse(mx, my + 1.2f * sy, 27.0f * sx, 13.8f * sy, 0.0f, 1.0f);
            g_disc(mx - 19.5f * sx, my + 6.0f * sy, 9.4f, 1.0f);
            g_disc(mx + 19.5f * sx, my + 6.0f * sy, 9.4f, 1.0f);
            g_disc(mx - 11.0f * sx, my + 13.0f * sy, 9.6f, 1.0f);
            g_disc(mx + 11.0f * sx, my + 13.0f * sy, 9.6f, 1.0f);
            g_disc(mx, my + 16.5f * sy, 10.2f, 1.0f);
            g_ellipse(mx, my + 1.2f * sy, 24.8f * sx, 11.8f * sy, 0.0f, 0.0f);
            g_disc(mx - 18.8f * sx, my + 6.0f * sy, 7.4f, 0.0f);
            g_disc(mx + 18.8f * sx, my + 6.0f * sy, 7.4f, 0.0f);
            g_disc(mx - 10.6f * sx, my + 12.5f * sy, 7.6f, 0.0f);
            g_disc(mx + 10.6f * sx, my + 12.5f * sy, 7.6f, 0.0f);
            g_disc(mx, my + 15.8f * sy, 8.2f, 0.0f);
            g_ellipse(mx, my + 6.0f * sy, 20.5f * sx, 12.5f * sy, 0.0f, 0.0f);
            /* wispy white mustache fur strokes radiating gently from her nose */
            g_line(mx - 11.5f * sx, my - 2.5f * sy, mx - 21.5f * sx, my + 2.0f * sy, 1.5f, 1.0f);
            g_line(mx + 11.5f * sx, my - 2.5f * sy, mx + 21.5f * sx, my + 2.0f * sy, 1.5f, 1.0f);
        }

        /* eyes (bright white puppy eyes, ^ ^ happy, > < shake-sneeze, - - sleeping/blinking!) */
        {
            f32 ex_off = 15.5f * sx, lx = look_x * 5.8f * sx;
            for (i = -1; i <= 1; i += 2) {
                f32 ex = hx + (f32)i * ex_off + lx;
                f32 ey = hy - 8.0f * sy + (f32)i * tilt * 3.8f;
                if (sleeping || blinking) {
                    g_line(ex - 6.5f, ey, ex + 6.5f, ey, 2.6f, 1.0f);
                } else if (shake_t > 0.12f && hat != 5) {
                    /* squeezed-shut > < eyes during goofy fluff-shake sneeze! */
                    f32 d = (f32)i * 5.0f;
                    g_line(ex + d, ey - 4.5f, ex - d, ey, 2.6f, 1.0f);
                    g_line(ex - d, ey, ex + d, ey + 4.5f, 2.6f, 1.0f);
                } else if (happy && hat != 5) {
                    g_line(ex - 6.5f, ey + 2.6f, ex, ey - 4.8f, 3.0f, 1.0f);
                    g_line(ex, ey - 4.8f, ex + 6.5f, ey + 2.6f, 3.0f, 1.0f);
                } else {
                    g_disc(ex, ey, 7.0f, 1.0f);
                    g_disc(ex + look_x * 2.0f, ey + 0.8f, 3.9f, 0.0f);
                    g_disc(ex - 2.0f, ey - 2.1f, 1.9f, 1.0f);
                }
            }
        }

        /* shiny black button nose with crisp white outline, highlight & cute sniff twitch! */
        {
            f32 sn = sniff_t > 0.0f ? 2.5f * sin_turns(t * 7.5f) : 0.0f;
            f32 nx = hx + look_x * 7.5f * sx, ny = hy + 10.5f * sy + sn;
            g_ellipse(nx, ny, 7.6f, 6.0f, 0.0f, 1.0f);
            g_ellipse(nx, ny + 0.4f, 5.6f, 4.3f, 0.0f, 0.0f);
            g_disc(nx - 2.0f, ny - 1.3f, 1.7f, 1.0f);
            /* little sniff arcs beside nose when leaning in to sniff the screen! */
            if (sniff_t > 0.1f && !sleeping) {
                f32 sa = 0.35f + 0.35f * absf(sin_turns(t * 7.5f));
                g_line(nx - 14.0f, ny - 1.0f, nx - 19.0f, ny - 4.0f, 1.4f, sa);
                g_line(nx + 14.0f, ny - 1.0f, nx + 19.0f, ny - 4.0f, 1.4f, sa);
            }

            /* singing mouth (widens with SHAPE + opens with note level!) or goofy blep/panting tongue! */
            if (mouth_o > 0.22f && !sleeping) {
                f32 mw = (8.0f + vis->k[0] * 9.0f) * sx, mh = (5.4f + mouth_o * 8.2f) * sy;
                g_ellipse(nx, ny + 11.0f, mw, mh, 0.0f, 0.0f);
                g_ellipse(nx, ny + 11.0f, mw, mh, 2.2f, 1.0f);
                g_ellipse(nx, ny + 11.0f + mh * 0.42f, mw * 0.48f, mh * 0.44f, 0.0f, 1.0f);
            } else if (!sleeping) {
                /* sweet puppy smile :3 */
                g_arc(nx - 5.2f, ny + 8.0f, 5.2f, 0.05f, 0.45f, 2.0f, 1.0f);
                g_arc(nx + 5.2f, ny + 8.0f, 5.2f, 0.05f, 0.45f, 2.0f, 1.0f);
                if (blep_t > 0.05f || happy || bow_a > 0.1f) {
                    f32 bl = (happy || bow_a > 0.1f) ? 7.0f + absf(sin_turns(t * 4.5f)) * 3.0f : 6.5f * blep_t;
                    g_line(nx, ny + 11.0f, nx, ny + 11.0f + bl, 6.2f, 1.0f);
                }
            }
        }

        /* 8 goofy hats/accessories (cycled across the 10 keys!) + raised waving paw in foreground! */
        if (!sleeping) {
            draw_hat(hat, hx, hy, sx, sy, t, look_x, tilt);
            if (wave_t > 0.0f) {
                f32 s = (f32)wave_side, wv = sin_turns(t * 5.5f);
                f32 sx0 = cx + s * 32.0f * sx, sy0 = by + 2.0f;
                f32 wx = cx + s * (58.0f * sx) + wv * 8.0f;
                f32 wy = by - 22.0f * sy - absf(wv) * 5.0f;
                g_line(sx0, sy0, wx, wy, 15.5f, 1.0f);
                g_ellipse(wx, wy - 2.0f, 11.2f * sx, 8.6f, 0.0f, 1.0f);
                g_line(sx0, sy0, wx, wy, 11.5f, 0.0f);
                g_ellipse(wx, wy - 2.0f, 9.2f * sx, 6.8f, 0.0f, 0.0f);
                g_line(wx - 2.8f, wy - 6.8f, wx - 2.8f, wy - 1.5f, 1.5f, 1.0f);
                g_line(wx + 2.8f, wy - 6.8f, wx + 2.8f, wy - 1.5f, 1.5f, 1.0f);
                g_arc(wx + s * 11.0f, wy - 6.0f, 8.5f, s > 0.0f ? 0.78f : 0.28f, s > 0.0f ? 0.98f : 0.48f, 1.8f, 0.35f);
            }
        }
    }

    /* flying treat to catch! (black on white) */
    if (treat_on) {
        g_disc(treat_x, treat_y, 5.0f, 0.0f);
        g_ring(treat_x, treat_y, 7.8f, 1.4f, 0.45f);
    }

    /* active musical key badge in top-left corner (clear of HUD and Pippa's head) */
    if (vis->enter > 1.05f) {
        int ka = vis->algo >= 0 && vis->algo < NALGO_MAX ? vis->algo : 0;
        g_text(10.0f, 34.0f, inst_pip.algo[ka], 12.0f, 1.9f, 0.18f, 0);
    }

    one_up(vis);

    /* happy floating particles (black hearts, musical notes, sparkles, Zzz fading into white — ZERO sweat!) */
    for (i = 0; i < NFX; i++) {
        f32 u, ink;
        if (fx[i].life <= 0.0f || fx[i].age >= fx[i].life) continue;
        fx[i].age += dt;
        fx[i].x += fx[i].vx * dt;
        fx[i].y += fx[i].vy * dt;
        u = fx[i].age / fx[i].life;
        ink = u * u;
        if (fx[i].kind == FX_HEART)
            draw_heart(fx[i].x + 3.0f * sin_turns(u * 1.4f), fx[i].y, 5.2f, ink);
        else if (fx[i].kind == FX_NOTE) {
            g_ellipse(fx[i].x, fx[i].y, 3.6f, 2.4f, 0.0f, ink);
            g_line(fx[i].x + 3.0f, fx[i].y, fx[i].x + 3.0f, fx[i].y - 10.0f, 1.8f, ink);
            g_line(fx[i].x + 3.0f, fx[i].y - 10.0f, fx[i].x + 7.5f, fx[i].y - 7.8f, 1.8f, ink);
        } else if (fx[i].kind == FX_Z) {
            g_text(fx[i].x + 3.0f * sin_turns(u), fx[i].y, "Z", 9.0f + 3.5f * u, 1.8f, minf(1.0f, ink + 0.12f), 1);
        } else {
            f32 r = 5.0f * (1.0f - 0.3f * u);
            g_line(fx[i].x - r, fx[i].y, fx[i].x + r, fx[i].y, 1.8f, ink);
            g_line(fx[i].x, fx[i].y - r, fx[i].x, fx[i].y + r, 1.8f, ink);
        }
    }

    /* clean smooth piano waveform along the bottom (crisp black on white) */
    {
        f32 px0 = 0.0f, py0 = 224.0f, gain = 52.0f;
        f32 ink = vis->level > 0.004f ? 0.0f : 0.62f;
        int start = 0, span = 300, nstep = 48;
        for (i = 1; i < 160; i++) {
            f32 a = vis->scope[(vis->scope_pos + i - 1) & (SCOPE_N - 1)], c = vis->scope[(vis->scope_pos + i) & (SCOPE_N - 1)];
            if (a < 0.0f && c >= 0.0f) { start = i; break; }
        }
        for (i = 0; i <= nstep; i++) {
            int idx = (vis->scope_pos + start + i * span / nstep) & (SCOPE_N - 1);
            f32 xx = (f32)i * (240.0f / (f32)nstep);
            f32 yy = 224.0f - clampf(vis->scope[idx] * gain, -12.0f, 12.0f);
            if (i > 0)
                g_line(px0, py0, xx, yy, 2.0f, ink);
            px0 = xx; py0 = yy;
        }
    }
}

const InstDef inst_pip = {
    "PIPPA",
    {255, 255, 255},
    {"TONE", "WARMTH", "DECAY", "HAMMER"},
    {"C MAJ", "D MAJ", "F MAJ", "F# MAJ", "G MAJ", "C MIN", "D MIN", "E MIN", "F# MIN", "A MIN"},
    {{52, 38, 58, 35}, 0, {0, 62, 82, 42}, {0, 55, 0, 0}, {0, 4, 24, 52}, {0, 3, 1, 60}, {0, 0, 0}},
    0.34f,
    pip_block, pip_note, pip_render, 0, pip_draw,
};

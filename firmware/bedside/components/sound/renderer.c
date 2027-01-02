#include "sound.h"
#include <math.h>
#include <string.h>

// Ported from LowdriftDSP (Filters, NoiseSource, Voice, VoiceModel and
// NoiseRenderer .swift), same names and same order of operations. The sample
// loop is single precision only; the slower maths runs once per 64 samples.

typedef struct {
    float airHighpassHz, lowpassHz, lowpassQ, lowpassSpread, whooshHz, whooshQ, whooshBoost, presenceHz, presenceQ,
        presenceBoost, presenceOpen, rumbleHz, rumbleLevelDb, humHz, humHarmonicsDb[8], humPeakTNR, humNoiseRatio,
        humNoiseQ, humNoiseDb, bladeHz, bladeDepth, turbulence, drift, depthLowpassOctaves, depthWhooshOctaves,
        depthHighpassOctaves, depthRumbleDb, depthPresenceDb, airflowLowpassOctaves, airflowWhooshDb,
        airflowWidthOctaves, airflowPresenceDb, airflowRumbleDb, levelTrimDb;
} character_t;
static const character_t k_characters[SOUND_COUNT] = {
#include "characters.inc"
};
const sound_controls_t k_sound_defaults[SOUND_COUNT] = {
#include "controls.inc"
};

#define FS ((float)SOUND_RATE)
#define RUMBLE_K 1.4142136f
#define INLINE static inline __attribute__((always_inline))

static float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static float warped(float hz) { return tanf(3.1415925f * clampf(hz, 5, FS * 0.45f) / FS); }
static float smoothstep(float x) { float t = clampf(x, 0, 1); return t * t * (3 - 2 * t); }
static float db_gain(float db) { return powf(10, db / 20); }

// ---- Noise -----------------------------------------------------------------
typedef struct { uint32_t s0, s1, s2, s3; } noise_t;
static uint64_t split_mix(uint64_t *x)
{
    uint64_t z = *x += 0x9E3779B97F4A7C15u;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9u;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBu;
    return z ^ (z >> 31);
}
static void noise_init(noise_t *n, uint64_t seed)
{
    uint64_t a = split_mix(&seed), b = split_mix(&seed);
    *n = (noise_t){(uint32_t)a, (uint32_t)(a >> 32), (uint32_t)b, (uint32_t)(b >> 32)};
    if (!(n->s0 | n->s1 | n->s2 | n->s3)) n->s0 = 0x9E3779B9;
}
INLINE float noise_next(noise_t *n)
{
    uint32_t r = n->s0 + n->s3, t = n->s1 << 9;
    n->s2 ^= n->s0; n->s3 ^= n->s1; n->s1 ^= n->s2; n->s0 ^= n->s3;
    n->s2 ^= t;
    n->s3 = n->s3 << 11 | n->s3 >> 21;
    return (float)((int32_t)r >> 8) * (1.0f / 8388608.0f);
}

// ---- Filters ---------------------------------------------------------------
typedef struct { float ic1, ic2, a1, a2, a3, k; } svf_t;
static void svf_set(svf_t *f, float g, float q)
{
    f->k = 1 / clampf(q, 0.2f, 20);
    f->a1 = 1 / (1 + g * (g + f->k));
    f->a2 = g * f->a1;
    f->a3 = g * f->a2;
}
static void svf_reset(svf_t *f) { f->ic1 = f->ic2 = 0; }
INLINE float svf_tick(svf_t *f, float x, float *band)
{
    float v3 = x - f->ic2;
    float v1 = f->a1 * f->ic1 + f->a2 * v3;
    float v2 = f->ic2 + f->a2 * f->ic1 + f->a3 * v3;
    f->ic1 = 2 * v1 - f->ic1;
    f->ic2 = 2 * v2 - f->ic2;
    *band = v1;
    return v2;
}
INLINE float svf_low(svf_t *f, float x) { float b; return svf_tick(f, x, &b); }
INLINE float svf_high(svf_t *f, float x) { float b, l = svf_tick(f, x, &b); return x - f->k * b - l; }
INLINE float svf_band(svf_t *f, float x) { float b; svf_tick(f, x, &b); return f->k * b; }

static const float k_pink_hz[5] = {25, 100, 400, 1600, 6400};
typedef struct { float gain[5], state[5]; } pink_t;
INLINE float pink_next(pink_t *p, float y)
{
    for (int i = 0; i < 5; i++) {
        float v = (y - p->state[i]) * p->gain[i], low = v + p->state[i];
        p->state[i] = low + v;
        y = 0.5f * (y + low);
    }
    return y;
}

typedef struct { float c, s, rc, rs; } osc_t;
static void osc_set(osc_t *o, float hz)
{
    float w = 2 * 3.1415925f * clampf(hz, 0, FS * 0.45f) / FS;
    o->rc = cosf(w);
    o->rs = sinf(w);
    float m = 1.5f - 0.5f * (o->c * o->c + o->s * o->s);
    o->c *= m;
    o->s *= m;
}
INLINE void osc_next(osc_t *o)
{
    float c = o->c * o->rc - o->s * o->rs, s = o->s * o->rc + o->c * o->rs;
    o->c = c;
    o->s = s;
}

typedef struct { double y1, y2, c, norm; } drift_t;
static void drift_init(drift_t *d, double hz)
{
    double c = exp(-2 * M_PI * hz / (SOUND_RATE / SOUND_BLOCK));
    double gain = (1 - c) * (1 + c * c) / pow(1 + c, 3);
    *d = (drift_t){0, 0, c, 1 / sqrt(gain * (double)(1.0f / 3.0f))};
}
static float drift_raw(drift_t *d, float white)
{
    d->y1 = d->c * d->y1 + (1 - d->c) * (double)white;
    d->y2 = d->c * d->y2 + (1 - d->c) * d->y1;
    return (float)(d->y2 * d->norm);
}
static float drift_next(drift_t *d, float white) { return tanhf(0.55f * drift_raw(d, white)); }

typedef struct { float v, step; } ramp_t;
static void ramp_to(ramp_t *r, float target) { r->step = (target - r->v) / SOUND_BLOCK; }
static void ramp_snap(ramp_t *r, float v) { r->v = v; r->step = 0; }

// ---- What a sound and its five controls mean in numbers --------------------
typedef struct { // all floats, so a glide can treat it as an array
    float airHighpass, lowpass1, lowpass2, lowpassQ, whoosh, whooshQ, whooshGain, presence, presenceQ, presenceGain,
        presenceOpen, airLevel, rumble, rumbleLevel, humFundamental, hum[8], humNoise, humNoiseQ, humNoiseLevel, blade,
        bladeDepth, turbulence, drift;
} targets_t;
#define TARGETS (sizeof(targets_t) / sizeof(float))

#define GRID 160
static struct { float t[GRID], width[GRID], weight[GRID], out[GRID]; bool ready; } s_grid;

// 1.25 x A-weighting minus 0.25 x C-weighting, as power
static float loudness_weight(float hz)
{
    double f2 = (double)hz * (double)hz;
    double p1 = 20.598997 * 20.598997, p2 = 107.65265 * 107.65265, p3 = 737.86223 * 737.86223, p4 = 12194.217 * 12194.217;
    double ra = p4 * f2 * f2 / ((f2 + p1) * sqrt((f2 + p2) * (f2 + p3)) * (f2 + p4));
    double rc = p4 * f2 / ((f2 + p1) * (f2 + p4));
    return (float)(pow(ra * 1.2589254, 2.5) / sqrt(rc * 1.0071632));
}
#define OUT_HIGHPASS_Q 0.6f
#define AIR_HIGHPASS_Q 0.6f
static float high2(float o, float k) { float o2 = o * o, re = 1 - o2; return o2 * o2 / (re * re + k * k * o2); }
static float low2(float o, float k) { float o2 = o * o, re = 1 - o2; return 1 / (re * re + k * k * o2); }
static float out_power(float t)
{
    float g = warped(22), o2 = (t / g) * (t / g), re = 1 - o2, k = 1 / OUT_HIGHPASS_Q;
    return o2 * o2 / (re * re + k * k * o2);
}
static void grid_init(void)
{
    static float f[GRID];
    float high = fminf(16000, FS * 0.47f), ratio = logf(high / 12) / (GRID - 1);
    for (int i = 0; i < GRID; i++) {
        f[i] = 12 * expf(ratio * (float)i);
        s_grid.t[i] = tanf(3.1415925f * f[i] / FS);
        s_grid.out[i] = out_power(s_grid.t[i]);
        s_grid.weight[i] = loudness_weight(f[i]) * s_grid.out[i];
    }
    for (int i = 0; i < GRID; i++)
        s_grid.width[i] = 0.5f * (f[i < GRID - 1 ? i + 1 : i] - f[i > 0 ? i - 1 : i]);
    s_grid.ready = true;
}
static float critical_bandwidth(float hz) { float k = hz / 1000; return 25 + 75 * powf(1 + 1.4f * k * k, 0.69f); }

typedef struct {
    float pink[5], hpG, hpK, whG, whK, whGain, prG, prK, prGain, prOpen, l1G, l2G, lK, ruG, ruhG;
} spec_t;
static void low_complex(float o, float k, float *re, float *im)
{
    float o2 = o * o, r = 1 - o2, d = r * r + k * k * o2;
    *re = r / d;
    *im = -k * o / d;
}
static void band_complex(float o, float k, float *re, float *im)
{
    float o2 = o * o, r = 1 - o2, d = r * r + k * k * o2;
    *re = k * k * o2 / d;
    *im = k * o * r / d;
}
static float air_power(const spec_t *s, float t, float *bands)
{
    float pink = 1;
    for (int i = 0; i < 5; i++) { float o = t / s->pink[i], o2 = o * o; pink *= (1 + 0.25f * o2) / (1 + o2); }
    float hp = high2(t / s->hpG, s->hpK), wr, wi, pr, pi;
    band_complex(t / s->whG, s->whK, &wr, &wi);
    band_complex(t / s->prG, s->prK, &pr, &pi);
    float closed = s->prGain * (1 - s->prOpen);
    float br = s->whGain * wr + closed * pr, bi = s->whGain * wi + closed * pi, sr = 1 + br;
    if (s->prOpen <= 0) {
        float common = pink * hp * (low2(t / s->l1G, s->lK) * low2(t / s->l2G, s->lK));
        *bands = common * (br * br + bi * bi);
        return common * (sr * sr + bi * bi);
    }
    float r1, i1, r2, i2;
    low_complex(t / s->l1G, s->lK, &r1, &i1);
    low_complex(t / s->l2G, s->lK, &r2, &i2);
    float lr = r1 * r2 - i1 * i2, li = r1 * i2 + i1 * r2, open = s->prGain * s->prOpen;
    float ppr = (pr * pr - pi * pi) * open, ppi = 2 * pr * pi * open;
    float tr = lr * sr - li * bi + ppr, ti = lr * bi + li * sr + ppi;
    float xr = lr * br - li * bi + ppr, xi = lr * bi + li * br + ppi;
    *bands = pink * hp * (xr * xr + xi * xi);
    return pink * hp * (tr * tr + ti * ti);
}
static float rumble_power(const spec_t *s, float t)
{
    float lp = low2(t / s->ruG, RUMBLE_K);
    return lp * lp * high2(t / s->ruhG, RUMBLE_K);
}

static targets_t derive(const character_t *c, const float ctl[5])
{
    float d = ctl[0] - 0.5f, a = ctl[1] - 0.5f, hum = ctl[2], f = ctl[3] - 0.5f;
    float top = log2f(FS * 0.45f);
    targets_t t = {0};
    t.airHighpass = log2f(c->airHighpassHz) - c->depthHighpassOctaves * d;
    t.lowpass1 = clampf(log2f(c->lowpassHz) - c->depthLowpassOctaves * d + c->airflowLowpassOctaves * a, log2f(200),
                        fminf(log2f(6800), top));
    t.lowpass2 = fminf(t.lowpass1 + log2f(fmaxf(c->lowpassSpread, 1)), top);
    t.lowpassQ = c->lowpassQ;
    t.whoosh = fminf(log2f(c->whooshHz) - c->depthWhooshOctaves * d + 0.2f * a, top);
    t.whooshQ = clampf(c->whooshQ * exp2f(-c->airflowWidthOctaves * a), 0.35f, 2.5f);
    t.whooshGain = fmaxf(c->whooshBoost * db_gain(c->airflowWhooshDb * a), 0);
    t.presence = fminf(log2f(c->presenceHz) + 0.25f * a, top);
    t.presenceQ = c->presenceQ;
    t.presenceOpen = clampf(c->presenceOpen, 0, 1);
    t.presenceGain = fminf(c->presenceBoost * db_gain(c->airflowPresenceDb * a - c->depthPresenceDb * d), 0.6f + 2.4f * t.presenceOpen);
    t.rumble = log2f(c->rumbleHz) - 0.35f * d;
    bool blade = c->bladeHz > 0;
    t.blade = log2f(blade ? c->bladeHz : 26);
    float own = blade ? c->bladeDepth * exp2f(3 * f) : 0;
    t.bladeDepth = clampf((own + 0.11f * fmaxf(f, 0)) * (1 + 1.2f * a) * fminf(2 * f + 1, 1), 0, 0.09f);
    t.turbulence = clampf(c->turbulence * (1 + 1.6f * a) * exp2f(2 * f), 0, 0.35f);
    t.drift = clampf(c->drift, 0, 1) * 2 * ctl[4];
    t.humFundamental = log2f(c->humHz);
    t.humNoise = log2f(c->humHz * c->humNoiseRatio);
    t.humNoiseQ = c->humNoiseQ;
    float rumbleDb = fminf(c->rumbleLevelDb + c->depthRumbleDb * d + c->airflowRumbleDb * a, 3);

    spec_t s = {.hpG = warped(exp2f(t.airHighpass)), .hpK = 1 / AIR_HIGHPASS_Q, .whG = warped(exp2f(t.whoosh)), .whK = 1 / t.whooshQ,
                .whGain = t.whooshGain, .prG = warped(exp2f(t.presence)), .prK = 1 / t.presenceQ, .prGain = t.presenceGain,
                .prOpen = t.presenceOpen, .l1G = warped(exp2f(t.lowpass1)), .l2G = warped(exp2f(t.lowpass2)), .lK = 1 / t.lowpassQ,
                .ruG = warped(exp2f(t.rumble)), .ruhG = warped(24)};
    for (int i = 0; i < 5; i++) s.pink[i] = warped(k_pink_hz[i]);

    float air = 0, airOut = 0, airW = 0, bandsW = 0, ru = 0, ruOut = 0, ruW = 0;
    for (int i = 0; i < GRID; i++) {
        float df = s_grid.width[i], w = s_grid.weight[i] * df, o = s_grid.out[i] * df, b;
        float p = air_power(&s, s_grid.t[i], &b), r = rumble_power(&s, s_grid.t[i]);
        air += p * df; airOut += p * o; airW += p * w; bandsW += b * w;
        ru += r * df; ruOut += r * o; ruW += r * w;
    }
    const float density = 2 * (1.0f / 3.0f) / FS;
    air *= density; airOut *= density; airW *= density; bandsW *= density;
    ru *= density; ruOut *= density; ruW *= density;

    float rg = ru > 0 ? sqrtf(air * powf(10, rumbleDb / 10) / ru) : 0;
    float bp = 1 + 0.5f * t.bladeDepth * t.bladeDepth, noise = air * bp + rg * rg * ru;
    float weighted = airW * bp + t.turbulence * t.turbulence * bandsW + rg * rg * ruW, plain = airOut * bp + rg * rg * ruOut;
    float whirr = 0;
    if (hum > 0.001f) {
        float amount = 20 * log10f(powf(hum, 0.9f));
        for (int k = 0; k < 9; k++) { // eight partials, then the whirr
            float fk = k < 8 ? c->humHz * (float)(k + 1) : c->humHz * c->humNoiseRatio;
            float tnr = c->humPeakTNR + (k < 8 ? c->humHarmonicsDb[k] : c->humNoiseDb) + amount, b;
            if (fk >= FS * 0.45f || tnr <= (k < 8 ? -60 : -40)) continue;
            float tk = tanf(3.1415925f * fk / FS);
            float floor_ = density * (air_power(&s, tk, &b) * bp + rg * rg * rumble_power(&s, tk));
            float tone = fminf(powf(10, tnr / 10) * floor_ * critical_bandwidth(fk), (k < 8 ? 0.25f : 0.05f) * noise);
            if (k < 8) t.hum[k] = sqrtf(2 * tone);
            else whirr = sqrtf(tone / (density * (3.1415925f / 4) * fk / fmaxf(c->humNoiseQ, 0.5f)));
            float passed = out_power(tk);
            weighted += tone * passed * loudness_weight(fk);
            plain += tone * passed;
        }
    }
    float level = 0.03f * db_gain(c->levelTrimDb + 1.5f * a), gain = weighted > 0 ? level / sqrtf(weighted) : 0;
    if (plain > 0 && gain * sqrtf(plain) > 0.168f) gain = 0.168f / sqrtf(plain);
    t.airLevel = gain;
    t.rumbleLevel = gain * rg;
    for (int k = 0; k < 8; k++) t.hum[k] *= gain;
    t.humNoiseLevel = whirr * gain;
    return t;
}

// ---- One running sound -----------------------------------------------------
enum { AIR_HP, WHOOSH, PRESENCE, PRESENCE_OPEN, LOW1, LOW2, RUMBLE1, RUMBLE2, RUMBLE_HP, WHIRR1, WHIRR2, FILTERS };
enum { G_WHOOSH, G_PRESENCE, G_OPEN, G_AIR, G_RUMBLE, G_BLADE, G_WHIRR, RAMPS };
typedef struct {
    int sound;
    targets_t target, now;
    ramp_t level, g[RAMPS];
    noise_t noise, control;
    pink_t pink;
    svf_t f[FILTERS];
    osc_t hum, blade;
    drift_t a, b, c, flutter;
    float hum_amp[8], hum_step[8];
    bool hum_on;
} voice_t;

static void voice_init(voice_t *v, uint64_t seed)
{
    v->sound = -1;
    noise_init(&v->noise, seed);
    noise_init(&v->control, seed ^ 0xA5A55A5AC3C33C3Cu);
    for (int i = 0; i < 5; i++) { float g = warped(k_pink_hz[i]); v->pink.gain[i] = g / (1 + g); }
    drift_init(&v->a, 0.031);
    drift_init(&v->b, 0.053);
    drift_init(&v->c, 0.087);
    drift_init(&v->flutter, 7);
}
static void voice_snap(voice_t *v, int sound, const targets_t *t)
{
    v->sound = sound;
    v->target = v->now = *t;
    memset(v->pink.state, 0, sizeof v->pink.state);
    for (int i = 0; i < FILTERS; i++) svf_reset(&v->f[i]);
    v->hum.c = v->blade.c = 1;
    v->hum.s = v->blade.s = 0;
    ramp_snap(&v->g[G_WHOOSH], t->whooshGain);
    ramp_snap(&v->g[G_PRESENCE], t->presenceGain * (1 - t->presenceOpen));
    ramp_snap(&v->g[G_OPEN], t->presenceGain * t->presenceOpen);
    ramp_snap(&v->g[G_AIR], t->airLevel);
    ramp_snap(&v->g[G_RUMBLE], t->rumbleLevel);
    ramp_snap(&v->g[G_BLADE], t->bladeDepth);
    ramp_snap(&v->g[G_WHIRR], t->humNoiseLevel);
    memcpy(v->hum_amp, t->hum, sizeof v->hum_amp);
    memset(v->hum_step, 0, sizeof v->hum_step);
}
static void voice_block(voice_t *v, float glide)
{
    float *now = (float *)&v->now;
    const float *target = (const float *)&v->target;
    for (size_t i = 0; i < TARGETS; i++) now[i] += (target[i] - now[i]) * glide;
    const targets_t *n = &v->now;

    float a = drift_next(&v->a, noise_next(&v->control)) * n->drift;
    float b = drift_next(&v->b, noise_next(&v->control)) * n->drift;
    float c = drift_next(&v->c, noise_next(&v->control));
    float turbulence = clampf(drift_raw(&v->flutter, noise_next(&v->control)), -2.5f, 2.5f);

    svf_set(&v->f[AIR_HP], warped(exp2f(n->airHighpass)), AIR_HIGHPASS_Q);
    svf_set(&v->f[LOW1], warped(exp2f(n->lowpass1 + 0.07f * a)), n->lowpassQ);
    svf_set(&v->f[LOW2], warped(exp2f(n->lowpass2 + 0.07f * a)), n->lowpassQ);
    svf_set(&v->f[WHOOSH], warped(exp2f(n->whoosh + 0.05f * b)), n->whooshQ);
    float g = warped(exp2f(n->presence));
    svf_set(&v->f[PRESENCE], g, n->presenceQ);
    svf_set(&v->f[PRESENCE_OPEN], g, n->presenceQ);
    g = warped(exp2f(n->rumble));
    svf_set(&v->f[RUMBLE1], g, 1 / RUMBLE_K);
    svf_set(&v->f[RUMBLE2], g, 1 / RUMBLE_K);
    svf_set(&v->f[RUMBLE_HP], warped(24), 1 / RUMBLE_K);
    osc_set(&v->blade, exp2f(n->blade) * (1 + 0.01f * b));

    float flutter = 1 + n->turbulence * turbulence;
    ramp_to(&v->g[G_WHOOSH], n->whooshGain * flutter);
    ramp_to(&v->g[G_PRESENCE], n->presenceGain * (1 - n->presenceOpen) * flutter);
    ramp_to(&v->g[G_OPEN], n->presenceGain * n->presenceOpen * flutter);
    ramp_to(&v->g[G_AIR], n->airLevel * (1 + 0.035f * b));
    ramp_to(&v->g[G_RUMBLE], n->rumbleLevel * (1 + 0.08f * a));
    ramp_to(&v->g[G_BLADE], n->bladeDepth);
    ramp_to(&v->g[G_WHIRR], n->humNoiseLevel);

    v->hum_on = false;
    for (int k = 0; k < 8; k++) {
        float want = n->hum[k] * (1 + 0.06f * c);
        v->hum_step[k] = (want - v->hum_amp[k]) / SOUND_BLOCK;
        if (want + v->hum_amp[k] > 1e-7f) v->hum_on = true;
    }
    if (v->hum_on) {
        osc_set(&v->hum, exp2f(n->humFundamental) * (1 + 0.0015f * c));
        g = warped(exp2f(n->humNoise) * (1 + 0.0015f * c));
        svf_set(&v->f[WHIRR1], g, n->humNoiseQ);
        svf_set(&v->f[WHIRR2], g, n->humNoiseQ);
    }
}
INLINE float voice_sample(voice_t *v)
{
    svf_t *f = v->f;
    ramp_t *g = v->g;
    float shaped = svf_high(&f[AIR_HP], pink_next(&v->pink, noise_next(&v->noise)));
    float body = svf_band(&f[WHOOSH], shaped), presence = svf_band(&f[PRESENCE], shaped);
    float air = svf_low(&f[LOW2], svf_low(&f[LOW1], shaped + g[G_WHOOSH].v * body + g[G_PRESENCE].v * presence))
                + g[G_OPEN].v * svf_band(&f[PRESENCE_OPEN], presence);
    osc_next(&v->blade);
    air *= 1 + g[G_BLADE].v * v->blade.s;
    float rumble = svf_high(&f[RUMBLE_HP], svf_low(&f[RUMBLE2], svf_low(&f[RUMBLE1], noise_next(&v->noise))));
    float y = air * g[G_AIR].v + rumble * g[G_RUMBLE].v;
    if (v->hum_on) {
        osc_next(&v->hum);
        float s1 = v->hum.s, c1 = v->hum.c, sk = s1, ck = c1, p[8];
        p[0] = v->hum_amp[0] * s1;
        for (int k = 1; k < 8; k++) {
            float s = sk * c1 + ck * s1;
            ck = ck * c1 - sk * s1;
            sk = s;
            p[k] = v->hum_amp[k] * s;
        }
        y += ((p[0] + p[4]) + (p[2] + p[6])) + ((p[1] + p[5]) + (p[3] + p[7])); // the app's order of adding
        y += svf_band(&f[WHIRR2], svf_band(&f[WHIRR1], noise_next(&v->noise))) * g[G_WHIRR].v;
        for (int k = 0; k < 8; k++) v->hum_amp[k] += v->hum_step[k];
    }
    for (int i = 0; i < RAMPS; i++) g[i].v += g[i].step;
    return y;
}

// ---- Renderer: fades, and crossfades between two sounds --------------------
struct renderer {
    voice_t v[2];
    int active, want;
    float ctl[5];
    bool playing, crossfading;
    float cross, master;
    ramp_t gain;
    svf_t out;
};
size_t renderer_size(void) { return sizeof(renderer_t); }

void renderer_init(renderer_t *r, uint64_t seed)
{
    if (!s_grid.ready) grid_init();
    memset(r, 0, sizeof *r);
    voice_init(&r->v[0], seed);
    voice_init(&r->v[1], seed * 0x2545F4914F6CDD1Du + 1);
    r->want = SOUND_BASEMENT_AC;
    svf_set(&r->out, warped(exp2f(log2f(22))), OUT_HIGHPASS_Q);
}
static void apply(renderer_t *r)
{
    targets_t t = derive(&k_characters[r->want], r->ctl);
    if (r->master <= 0 && r->gain.v == 0) { // silent: at once
        r->crossfading = false;
        r->active = 0;
        voice_snap(&r->v[0], r->want, &t);
        ramp_snap(&r->v[0].level, 1);
        ramp_snap(&r->v[1].level, 0);
    } else if (r->crossfading || r->v[r->active].sound == r->want) {
        r->v[r->active].sound = r->want;
        r->v[r->active].target = t;
    } else {
        r->crossfading = true;
        r->cross = 0;
        r->active ^= 1;
        voice_snap(&r->v[r->active], r->want, &t);
        ramp_snap(&r->v[r->active].level, 0);
    }
}
void renderer_set(renderer_t *r, int sound, sound_controls_t c)
{
    const uint8_t v[5] = {c.depth, c.airflow, c.hum, c.flutter, c.drift};
    r->want = sound < 0 || sound >= SOUND_COUNT ? SOUND_BASEMENT_AC : sound;
    for (int i = 0; i < 5; i++) r->ctl[i] = (float)((v[i] > 100 ? 100 : v[i]) / 100.0);
    apply(r);
}
void renderer_restart(renderer_t *r)
{
    r->playing = true;
    r->master = 0;
    ramp_snap(&r->gain, 0);
    svf_reset(&r->out);
    apply(r);
}

static float soft_limit(float x)
{
    float m = fabsf(x);
    if (m <= 0.7f) return x;
    float over = (m - 0.7f) / (0.97f - 0.7f), y = 0.7f + (0.97f - 0.7f) * (over / (1 + over));
    return x < 0 ? -y : y;
}
void renderer_render(renderer_t *r, float *out, size_t frames)
{
    const float glide = fminf(SOUND_BLOCK / (0.28f * FS), 1);
    bool bad = false;
    if (!r->playing) { memset(out, 0, frames * sizeof *out); return; }
    for (; frames >= SOUND_BLOCK; frames -= SOUND_BLOCK, out += SOUND_BLOCK) {
        voice_t *in = &r->v[r->active], *old = &r->v[r->active ^ 1];
        r->master = fminf(r->master + SOUND_BLOCK / (1.1f * FS), 1);
        ramp_to(&r->gain, smoothstep(r->master));
        if (r->crossfading) {
            r->cross = fminf(r->cross + SOUND_BLOCK / (1.4f * FS), 1);
            float angle = smoothstep(r->cross) * (3.1415925f / 2);
            ramp_to(&in->level, sinf(angle));
            ramp_to(&old->level, r->cross >= 1 ? 0 : cosf(angle));
        }
        svf_set(&r->out, warped(exp2f(log2f(22))), OUT_HIGHPASS_Q);

        memset(out, 0, SOUND_BLOCK * sizeof *out);
        for (int n = 0; n < 2; n++) {
            voice_t *v = &r->v[n];
            if (v != in && !r->crossfading) continue;
            voice_block(v, glide);
            for (int i = 0; i < SOUND_BLOCK; i++) {
                out[i] += voice_sample(v) * v->level.v;
                v->level.v += v->level.step;
            }
        }
        for (int i = 0; i < SOUND_BLOCK; i++) {
            float y = soft_limit(svf_high(&r->out, out[i] * r->gain.v));
            r->gain.v += r->gain.step;
            if (!isfinite(y)) { y = 0; bad = true; }
            out[i] = y;
        }
        if (r->crossfading && r->cross >= 1 && old->level.v <= 1e-6f) {
            r->crossfading = false;
            ramp_snap(&in->level, 1);
            ramp_snap(&old->level, 0);
        }
    }
    if (bad) renderer_restart(r); // never seen; comes back softly rather than staying silent
}

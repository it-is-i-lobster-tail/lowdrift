#include "core.h"
#include <math.h>

// Full-power draw per channel for the 450 mm of strip in the lamp. Estimates:
// measure the real strip and correct them.
static const float k_watts[CH_COUNT] = {1.8f, 1.8f, 1.8f, 3.6f, 3.6f};

// The MOSFET gate needs about 25 ns before any light appears (simulated in
// hardware/bedside-main-board/simulation), which is 2 PWM counts at 19.5 kHz.
#define DUTY_DEAD (2 * 16)

static void planck_uv(float t, float *u, float *v) // CIE 1960, Krystek 1985
{
    *u = (0.860117757f + 1.54118254e-4f * t + 1.28641212e-7f * t * t) /
         (1 + 8.42420235e-4f * t + 7.08145163e-7f * t * t);
    *v = (0.317398726f + 4.22806245e-5f * t + 4.20481691e-8f * t * t) /
         (1 - 2.89741816e-5f * t + 1.61456053e-7f * t * t);
}

// Share of cool white that gives this colour temperature when both whites are
// equally bright. The mix is a straight line between them in colour space; pick
// the point on it closest to the wanted white.
static float cool_share(float kelvin)
{
    float uw, vw, uc, vc, u, v;
    planck_uv(KELVIN_MIN, &uw, &vw);
    planck_uv(KELVIN_MAX, &uc, &vc);
    planck_uv(kelvin, &u, &v);
    float du = uc - uw, dv = vc - vw;
    float t = ((u - uw) * du + (v - vw) * dv) / (du * du + dv * dv);
    if (t <= 0) return 0;
    if (t >= 1) return 1;
    // Position along the line back to a share of light: weights are Y / v.
    return t * vc / (t * vc + (1 - t) * vw);
}

static float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }

static float eye_to_linear(float l) // CIE lightness
{
    l = clamp01(l) * 100;
    return l <= 8 ? l / 903.3f : powf((l + 16) / 116, 3);
}

void light_mix(const light_t *light, float out[CH_COUNT])
{
    float y = eye_to_linear(light->level);
    for (int i = 0; i < CH_COUNT; i++) out[i] = 0;
    if (light->kelvin > 0) {
        float k = light->kelvin < KELVIN_MIN ? KELVIN_MIN : light->kelvin > KELVIN_MAX ? KELVIN_MAX : light->kelvin;
        float c = cool_share(k);
        out[CH_COOL] = y * c;
        out[CH_WARM] = y * (1 - c);
    } else {
        out[CH_RED] = y * clamp01(light->r);
        out[CH_GREEN] = y * clamp01(light->g);
        out[CH_BLUE] = y * clamp01(light->b);
    }
}

uint32_t light_duty(float linear)
{
    if (!(linear > 0)) return 0; // also catches NaN
    if (linear >= 1) return DUTY_FULL;
    return DUTY_DEAD + (uint32_t)(linear * (DUTY_FULL - DUTY_DEAD) + 0.5f);
}

float light_watts(const float ch[CH_COUNT])
{
    float w = 0;
    for (int i = 0; i < CH_COUNT; i++) w += k_watts[i] * ch[i];
    return w;
}

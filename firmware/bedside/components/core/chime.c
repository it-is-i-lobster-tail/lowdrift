#include "core.h"
#include <math.h>

// Built-in alarm tone: two soft bell notes a second and a half apart, then a
// pause. Made from arithmetic, so it needs no memory card.
void chime_render(chime_t *c, int16_t *out, size_t count, float volume)
{
    const float rate = 48000, tau = 6.2831853f;
    for (size_t i = 0; i < count; i++) {
        c->gain += (volume - c->gain) * 0.0005f; // no step when the volume changes
        uint32_t n = c->n++ % 192000;            // 4 s pattern
        float y = 0;
        for (int k = 0; k < 2; k++) {
            float t = ((float)n - k * 72000.0f) / rate;
            if (t < 0) t += 4; // the tail of the last round
            float f = k ? 523.25f : 659.25f;
            float env = (t < 0.01f ? t / 0.01f : 1) * expf(-2.2f * t);
            float p1 = fmodf(f * t, 1), p2 = fmodf(2 * f * t, 1);
            y += env * (sinf(tau * p1) + 0.3f * expf(-3 * t) * sinf(tau * p2));
        }
        y *= 0.45f * c->gain;
        out[i] = (int16_t)(32767 * (y > 1 ? 1 : y < -1 ? -1 : y));
    }
}

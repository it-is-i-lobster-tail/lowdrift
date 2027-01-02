#include "sound.h"
#include <math.h>
#include <string.h>

#define TAU 6.2831853f

// 60 gives about 60 dBA at 1 m and 100 about 66 by calculation (amplifier full
// scale 11.7 V, speaker 84 dB at 2.83 V, engine level 0.03). Measure on unit 1.
float mixer_gain(float v) { return v <= 0 ? 0 : v * sqrtf(v); }

// Built-in alarm tone: two soft bell notes a second and a half apart, then a
// pause. Made from arithmetic, so it needs no memory card.
// note: cosine and sine of the phase, their step, loudness, loudness of the octave
static float chime_next(mixer_t *m)
{
    uint32_t n = m->n++ % (4 * SOUND_RATE);
    float y = 0;
    for (int k = 0; k < 2; k++) {
        float *o = m->note[k];
        uint32_t since = (n + 4 * SOUND_RATE - (uint32_t)k * 3 * SOUND_RATE / 2) % (4 * SOUND_RATE);
        if (!since) { // struck again: the old tail is 77 dB down by now
            float w = TAU * (k ? 523.25f : 659.25f) / SOUND_RATE;
            o[0] = 1; o[1] = 0; o[2] = cosf(w); o[3] = sinf(w); o[4] = o[5] = 1;
        }
        float attack = since < SOUND_RATE / 100 ? (float)since / (SOUND_RATE / 100) : 1;
        y += attack * o[4] * (o[1] + 0.3f * o[5] * 2 * o[0] * o[1]);
        float c = o[0] * o[2] - o[1] * o[3];
        o[1] = o[1] * o[2] + o[0] * o[3];
        o[0] = c;
        o[4] *= 1 - 2.2f / SOUND_RATE;
        o[5] *= 1 - 3.0f / SOUND_RATE;
    }
    return 0.45f * y;
}

bool mixer_quiet(const mixer_t *m, play_t what) { return m->share[what] <= 0 || m->volume < 1e-5f; }

void mixer_render(mixer_t *m, renderer_t *r, int16_t *out, const int16_t *file, size_t frames, float volume, play_t what,
                  int sound, sound_controls_t controls)
{
    static float engine[512];
    if (volume <= 0 && m->volume < 1e-5f) { // silent, with nothing left to fade
        memset(out, 0, frames * sizeof *out);
        memset(m->share, 0, sizeof m->share);
        m->volume = 0;
        return;
    }
    if (m->volume <= 0) m->share[what] = 1; // from silence the volume does the fading
    bool start = what == PLAY_ENGINE && m->share[PLAY_ENGINE] <= 0;
    if (start || (m->volume <= 0 && what == PLAY_ENGINE)) {
        renderer_set(r, sound, controls);
        renderer_restart(r);
    } else if (what == PLAY_ENGINE && (sound != m->sound || memcmp(&controls, &m->controls, sizeof controls)))
        renderer_set(r, sound, controls);
    m->sound = sound;
    m->controls = controls;
    if (what == PLAY_CHIME && m->share[PLAY_CHIME] <= 0) m->n = 0;

    bool engine_on = m->share[PLAY_ENGINE] > 0 || what == PLAY_ENGINE;
    if (engine_on) renderer_render(r, engine, frames);
    for (size_t i = 0; i < frames; i++) {
        m->volume += (volume - m->volume) * 0.0005f; // no step when the volume changes
        float y = 0, level = mixer_gain(m->volume);
        for (int k = 0; k < 3; k++) {
            float s = m->share[k] + (k == (int)what ? 1 : -1) * (1.0f / SOUND_RATE); // one second from source to source
            m->share[k] = s < 0 ? 0 : s > 1 ? 1 : s;
        }
        if (engine_on) y += engine[i] * level * m->share[PLAY_ENGINE];
        if (m->share[PLAY_FILE] > 0 && file) y += (float)file[i] * (1.0f / 32768) * level * m->share[PLAY_FILE];
        if (m->share[PLAY_CHIME] > 0) y += chime_next(m) * m->volume * m->share[PLAY_CHIME];
        y = y > 1 ? 1 : y < -1 ? -1 : y;
        out[i] = (int16_t)lrintf(y * 32767);
    }
}

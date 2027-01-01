// Writes the same test renders as main.swift, made by the firmware's engine.
#include "sound.h"
#include <stdio.h>
#include <stdlib.h>
static FILE *out;
static renderer_t *r;
static void render(float seconds)
{
    static float b[1024];
    for (int n = (int)(seconds * SOUND_RATE / 1024); n > 0; n--) {
        renderer_render(r, b, 1024);
        if (out) fwrite(b, 4, 1024, out);
    }
}
int main(int argc, char **argv)
{
    char name[300];
    r = malloc(renderer_size());
    for (int s = 0; s < SOUND_COUNT && argc > 1; s++)
        for (int k = 0; k < 4; k++) { // app defaults, then three settings far apart
            static const sound_controls_t x[3] = {{0, 100, 100, 100, 100}, {100, 0, 50, 0, 0}, {20, 80, 0, 75, 60}};
            renderer_init(r, 0x10D21F7);
            renderer_set(r, s, k ? x[k - 1] : k_sound_defaults[s]);
            renderer_restart(r);
            snprintf(name, sizeof name, "%s/s%d_%d.f32", argv[1], s, k);
            out = fopen(name, "wb");
            render(12);
            fclose(out);
        }
    renderer_init(r, 0x10D21F7); // changes while it plays: glide, crossfade, and a change of mind half way
    renderer_set(r, SOUND_BASEMENT_AC, k_sound_defaults[SOUND_BASEMENT_AC]);
    renderer_restart(r);
    snprintf(name, sizeof name, "%s/changes.f32", argv[1]);
    out = fopen(name, "wb");
    render(3);
    renderer_set(r, SOUND_BASEMENT_AC, (sound_controls_t){20, 70, 100, 50, 50}); render(2);
    renderer_set(r, SOUND_TOWER_FAN, k_sound_defaults[SOUND_TOWER_FAN]); render(0.5f);
    renderer_set(r, SOUND_DESK_FAN, k_sound_defaults[SOUND_DESK_FAN]); render(3);
    renderer_set(r, SOUND_BEDROOM_FAN, k_sound_defaults[SOUND_BEDROOM_FAN]); render(3);
    fclose(out);
}

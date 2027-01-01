// Everything that makes sound, between the control loop and the amplifier.
#pragma once
#include "core.h"
#define AUDIO_BLOCK 512 // 10.7 ms
typedef struct { const char *source; float level_db; int gaps, loops, worst_us; } audio_status_t;
void audio_init(void);
void audio_set(float volume, int sound, bool alarm, sound_controls_t c); // any task
void audio_render(int16_t out[AUDIO_BLOCK]);                            // the sound task only
audio_status_t audio_status(void);
bool audio_uses(int recording);
void audio_arrived(int recording); // try it again if it was missing

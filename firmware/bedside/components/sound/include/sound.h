// The ten LowDrift sounds, ported from LowdriftKit/Sources/LowdriftDSP.
// Same arithmetic in the same order: given the same seed it makes the same
// waveform as the app (test/compare_sounds.sh checks this).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { SOUND_SOFT_FAN, SOUND_BOX_FAN, SOUND_BASEMENT_AC, SOUND_TOWER_FAN, SOUND_DEEP_DRIFT, SOUND_CEILING_FAN,
       SOUND_WINDOW_AC, SOUND_CABIN_AIR, SOUND_DESK_FAN, SOUND_BEDROOM_FAN, SOUND_COUNT };
typedef struct { uint8_t depth, airflow, hum, flutter, drift; } sound_controls_t; // 0 to 100
extern const sound_controls_t k_sound_defaults[SOUND_COUNT];

#define SOUND_RATE 48000
#define SOUND_BLOCK 64

typedef struct renderer renderer_t;
size_t renderer_size(void);
void renderer_init(renderer_t *r, uint64_t seed);
// Glides if the sound is the same, crossfades if it is new, at once if silent.
void renderer_set(renderer_t *r, int sound, sound_controls_t c);
void renderer_restart(renderer_t *r);                           // fade in from silence
void renderer_render(renderer_t *r, float *out, size_t frames); // in multiples of SOUND_BLOCK

// ---- Recorded sounds -------------------------------------------------------
// Plays an .aac file from the card for ever. The end is blended into the start
// over two seconds (less for a short file), so the loop cannot be heard.
#include "aac.h"
#define PLAYER_BLEND 94 // frames, 2 s
typedef size_t (*sound_read_t)(void *file, uint32_t offset, void *to, size_t bytes);
typedef struct {
    sound_read_t read;
    void *file;
    uint32_t size, start, blend_at, resume; // byte offsets of frames
    int blend, step;                        // frames in a blend, and how far into it we are
    struct { aac_t aac; uint32_t at; } now, next;
    uint32_t loops, errors;
    int bad_run;
    aac_work_t work;
    uint8_t frame[AAC_MAX_BYTES];
    float mix[AAC_FRAME];
    uint32_t cache_at;
    size_t cache_n;
    uint8_t cache[1024];
} player_t;
// False if the file is not one we can play, or its end is missing.
bool player_open(player_t *p, sound_read_t read, void *file, uint32_t size);
// The next 1024 samples. False when the card or file has failed for good.
bool player_next(player_t *p, int16_t out[AAC_FRAME]);

// ---- Everything together ---------------------------------------------------
typedef enum { PLAY_ENGINE, PLAY_FILE, PLAY_CHIME } play_t;
typedef struct { float share[3], volume; uint32_t n; float note[2][6]; int sound; sound_controls_t controls; } mixer_t;
float mixer_gain(float volume); // of a sleep sound, for a volume of 0 to 1
// file holds the same number of samples and is only used for PLAY_FILE.
// frames is a multiple of SOUND_BLOCK, at most 512.
void mixer_render(mixer_t *m, renderer_t *r, int16_t *out, const int16_t *file, size_t frames, float volume, play_t what,
                  int sound, sound_controls_t controls);
bool mixer_quiet(const mixer_t *m, play_t what); // this source has faded out completely

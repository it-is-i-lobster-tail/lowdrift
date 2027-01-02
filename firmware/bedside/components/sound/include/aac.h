// AAC decoder for the files the app sends: AAC-LC, one channel, 48 kHz, in
// ADTS frames (a plain .aac file). Anything else is refused.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AAC_FRAME 1024   // samples
#define AAC_HEADER 7     // bytes that aac_frame_length needs
#define AAC_MAX_BYTES 1536 // twice what the standard allows one channel; some encoders go over

typedef struct {
    float overlap[AAC_FRAME];
    uint32_t noise;
    uint8_t shape; // window shape of the last frame
} aac_t;
typedef struct { // working memory, can be shared between decoders in one task
    int16_t q[AAC_FRAME];
    float coef[AAC_FRAME], z[AAC_FRAME], y[2 * AAC_FRAME];
} aac_work_t;

void aac_init(void); // builds the tables, once
void aac_reset(aac_t *a);
int aac_frame_length(const uint8_t *h); // whole frame in bytes, 0 if this is not a frame we can play
// One whole frame to samples of +-1. False if damaged: the samples then fade out.
bool aac_decode(aac_t *a, aac_work_t *w, const uint8_t *frame, size_t bytes, float out[AAC_FRAME]);

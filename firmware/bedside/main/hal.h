// Everything that touches hardware. hal_board.c is the real board, hal_sim.c
// answers from the serial console when the program runs in QEMU.
#pragma once
#include "core.h"

typedef struct { int cc1_mv, cc2_mv, rail_mv; } hal_volts_t;

void hal_init(void);
void hal_controls(controls_t *c); // detents since the last call
void hal_volts(hal_volts_t *v);
void hal_boost(bool on);
void hal_light(const uint32_t duty[CH_COUNT]);
void hal_amp(bool on);
void hal_volume(float volume, bool chime);
bool hal_clock_read(time_t *utc); // false if the clock chip lost its power
void hal_clock_set(time_t utc);
bool hal_console_word(const char *line); // extra commands of this build

// Between the radio (or the serial port in the simulator) and link.h.
#pragma once
#include "link.h"
#include <stdint.h>

void link_init(void);
// Called by the radio. phone is its connection number.
void link_message(int phone, const uint8_t *m, size_t n);
void link_block(int phone, const uint8_t *m, size_t n);
void link_gone(int phone);
// Called by the control loop, every tick. Never waits.
void link_tick(settings_t *s, const device_t *d, const outputs_t *o, time_t utc, link_effect_t *fx);
bool link_restart_due(void); // new firmware is in place

// The radio: ble.c on the board, hal_sim.c in the simulator
#define EVERY_PHONE (-1)
void radio_init(void);
bool radio_send(int phone, const uint8_t *m, size_t n);
void radio_pairing(bool open);

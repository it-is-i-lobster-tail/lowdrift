#pragma once
#include "core.h"
// Serial commands for bring-up and tests. Returns true if a line changed the
// settings or the clock.
typedef struct { bool changed, status; } console_t;
void console_init(void);
void console_poll(settings_t *s, console_t *c);

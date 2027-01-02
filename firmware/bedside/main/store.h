#pragma once
#include "core.h"
void store_init(void);
bool store_load(settings_t *s); // false: defaults were used
bool store_save(const settings_t *s);
void store_erase(void);

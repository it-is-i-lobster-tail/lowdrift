#include "hal.h"
#include "esp_timer.h"
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

// The clock chip keeps its time in memory that survives a restart of the chip
// but not of QEMU, so the test script sets it again after a "power cut".
static controls_t s_in;
static hal_volts_t s_v = {1700, 0, 4950};
static time_t s_base;
static int64_t s_base_us;
static int s_rate = 1;
static bool s_clock_ok;
static uint32_t s_duty[CH_COUNT];
static bool s_boost, s_amp;
static chime_t s_chime;

void hal_init(void) {}
void hal_controls(controls_t *c) { *c = s_in; s_in.detents = 0; }
void hal_volts(hal_volts_t *v) { *v = s_v; }

static void show(const char *what)
{
    printf("OUT %lld %s boost=%d amp=%d duty=%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 "\n",
           (long long)(esp_timer_get_time() / 1000), what, s_boost, s_amp, s_duty[0], s_duty[1], s_duty[2], s_duty[3], s_duty[4]);
}
void hal_boost(bool on) { if (on != s_boost) { s_boost = on; show("boost"); } }
void hal_amp(bool on) { if (on != s_amp) { s_amp = on; show("amp"); } }
void hal_light(const uint32_t d[CH_COUNT])
{
    bool was = false, is = false;
    for (int i = 0; i < CH_COUNT; i++) { was |= s_duty[i] > 0; is |= d[i] > 0; s_duty[i] = d[i]; }
    if (was != is) show("light");
}
void hal_volume(float v, bool chime)
{
    int16_t buf[480]; // one tick of real sound work, so its load is part of the timing
    if (v > 0 && chime) chime_render(&s_chime, buf, 480, v);
}
bool hal_clock_read(time_t *utc)
{
    if (!s_clock_ok) return false;
    *utc = s_base + (time_t)((esp_timer_get_time() - s_base_us) * s_rate / 1000000);
    return true;
}
void hal_clock_set(time_t utc) { s_base = utc; s_base_us = esp_timer_get_time(); s_clock_ok = true; }

bool hal_console_word(const char *l)
{
    int a, b;
    time_t t;
    if (sscanf(l, "power %d", &a) == 1) s_in.power_down = a;
    else if (sscanf(l, "action %d", &a) == 1) s_in.action_down = a;
    else if (sscanf(l, "reset %d", &a) == 1) s_in.reset_down = a;
    else if (sscanf(l, "knob %d", &a) == 1) s_in.detents += a;
    else if (sscanf(l, "cc %d %d", &a, &b) == 2) { s_v.cc1_mv = a; s_v.cc2_mv = b; }
    else if (sscanf(l, "rail %d", &a) == 1) s_v.rail_mv = a;
    else if (sscanf(l, "rate %d", &a) == 1) { if (hal_clock_read(&t)) hal_clock_set(t); s_rate = a; }
    else return false;
    return true;
}

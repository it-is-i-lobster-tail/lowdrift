#include "audio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal.h"
#include "esp_timer.h"
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

// The clock chip keeps its time in memory that survives a restart of the chip
// but not of QEMU, so the test script sets it again after a "power cut".
void bench(void);
static controls_t s_in;
static hal_volts_t s_v = {1700, 0, 4950};
static time_t s_base;
static int64_t s_base_us;
static int s_rate = 1;
static bool s_clock_ok;
static uint32_t s_duty[CH_COUNT];
static bool s_boost, s_amp;
static int s_card = 1; // 0 no card, 1 good, 2 stops answering
extern const uint8_t rain_start[] asm("_binary_rain_aac_start"), rain_end[] asm("_binary_rain_aac_end");

// Takes the place of the amplifier: asks for sound at the pace it would play.
static void sound_task(void *arg)
{
    static int16_t block[AUDIO_BLOCK];
    (void)arg;
    for (int64_t due = esp_timer_get_time();; due += AUDIO_BLOCK * 1000000LL / 48000) {
        audio_render(block);
        int64_t wait = due - esp_timer_get_time();
        if (wait < -500000) due -= wait; // the simulator itself fell behind
        vTaskDelay(wait > 1000 ? pdMS_TO_TICKS(wait / 1000) : 1);
    }
}
void hal_init(void)
{
    audio_init();
    xTaskCreatePinnedToCore(sound_task, "sound", 4096, NULL, 15, NULL, 1);
}
static int card_read(void *at, char *to, int n)
{
    long *pos = at, left = rain_end - rain_start - *pos;
    while (s_card == 2) vTaskDelay(10);
    if (n > left) n = (int)left;
    memcpy(to, rain_start + *pos, n);
    *pos += n;
    return n;
}
static fpos_t card_seek(void *at, fpos_t to, int from)
{
    return *(long *)at = to + (from == SEEK_CUR ? *(long *)at : from == SEEK_END ? rain_end - rain_start : 0);
}
FILE *hal_recording(int number) // 0 and 1 exist
{
    static long pos;
    pos = 0;
    return s_card && number < 2 ? funopen(&pos, card_read, NULL, card_seek, NULL) : NULL;
}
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
void hal_sound(float v, int sound, bool alarm, sound_controls_t c) { audio_set(v, sound, alarm, c); }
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
    else if (sscanf(l, "card %d", &a) == 1) s_card = a;
    else if (!strcmp(l, "bench")) bench();
    else if (sscanf(l, "rate %d", &a) == 1) { if (hal_clock_read(&t)) hal_clock_set(t); s_rate = a; }
    else return false;
    return true;
}

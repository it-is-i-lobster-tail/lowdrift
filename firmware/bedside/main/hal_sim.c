#include "audio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal.h"
#include "esp_timer.h"
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "app_link.h"
#include "card.h"
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "esp_vfs_fat.h"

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
    uart_driver_install(UART_NUM_0, 32768, 0, 0, NULL, 0); // room for file blocks between two turns of the loop
    uart_set_baudrate(UART_NUM_0, 4000000); // QEMU really waits for the bits
    uart_vfs_dev_use_driver(UART_NUM_0);
    card_ready(); // now: formatting this stand-in stops the whole program for a while
    audio_init();
    xTaskCreatePinnedToCore(sound_task, "sound", 4096, NULL, 15, NULL, 1);
}
// A real FAT file system, in a part of the flash that the board does not have
bool hal_card(bool on)
{
    static wl_handle_t wl;
    if (!on) { esp_vfs_fat_spiflash_unmount_rw_wl("/sd", wl); return false; }
    esp_vfs_fat_mount_config_t mc = {.max_files = 4, .format_if_mount_failed = true, .allocation_unit_size = 4096};
    if (!s_card || esp_vfs_fat_spiflash_mount_rw_wl("/sd", "card", &mc, &wl) != ESP_OK) return false;
    mkdir("/sd/SOUNDS", 0777);
    for (int i = 0; i < 2; i++) { // recordings 0 and 1 are there from the start
        char path[32];
        struct stat st;
        snprintf(path, sizeof path, "/sd/SOUNDS/%03d.AAC", i);
        if (!stat(path, &st)) continue;
        FILE *f = fopen(path, "wb");
        fwrite(rain_start, 1, (size_t)(rain_end - rain_start), f);
        fclose(f);
    }
    return true;
}
bool hal_card_there(void) { return s_card != 0; }
size_t hal_card_read(void *to, size_t n, FILE *f)
{
    while (s_card == 2) vTaskDelay(10);
    return s_card ? fread(to, 1, n, f) : 0;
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

// Bluetooth over the serial port: hexadecimal in, hexadecimal out
static void from_hex(const char *h, void (*to)(int, const uint8_t *, size_t))
{
    static uint8_t b[600];
    size_t n = 0;
    for (unsigned v; n < sizeof b && sscanf(h + 2 * n, "%2x", &v) == 1; n++) b[n] = (uint8_t)v;
    to(1, b, n);
}
bool radio_send(int phone, const uint8_t *m, size_t n)
{
    char line[2 * LINK_MESSAGE_MAX + 1]; // one printf, so lines from two tasks never mix
    (void)phone;
    for (size_t i = 0; i < n; i++) sprintf(line + 2 * i, "%02x", m[i]);
    printf("BLE %s\n", line);
    return true;
}
void radio_init(void) {}
void radio_pairing(bool open) { (void)open; }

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
    else if (!strncmp(l, "ble ", 4)) from_hex(l + 4, link_message);
    else if (!strncmp(l, "blk ", 4)) from_hex(l + 4, link_block);
    else if (!strcmp(l, "gone")) link_gone(1);
    else if (sscanf(l, "rate %d", &a) == 1) { if (hal_clock_read(&t)) hal_clock_set(t); s_rate = a; }
    else return false;
    return true;
}

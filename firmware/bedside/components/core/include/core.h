// LowDrift bedside device: all behaviour that does not touch hardware.
// Plain C, no ESP-IDF headers, so the same code runs in the host tests.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include "sound.h"

// ---- Light -----------------------------------------------------------------
enum { CH_RED, CH_GREEN, CH_BLUE, CH_COOL, CH_WARM, CH_COUNT };
#define KELVIN_MIN 1800.0f
#define KELVIN_MAX 6500.0f
#define DUTY_FULL (4096 * 16) // 12-bit PWM with 4 more bits from hardware dithering

typedef struct {
    float level;   // 0 to 1 as the eye sees it
    float kelvin;  // white temperature, or 0 to use r, g, b
    float r, g, b; // 0 to 1
} light_t;

void light_mix(const light_t *light, float out[CH_COUNT]); // linear 0 to 1 per channel
uint32_t light_duty(float linear);                          // 0 to DUTY_FULL
float light_watts(const float ch[CH_COUNT]);                // power taken from 12 V

// ---- Power -----------------------------------------------------------------
typedef enum { SUPPLY_NONE, SUPPLY_USB_DEFAULT, SUPPLY_1A5, SUPPLY_3A } supply_t;

typedef struct {
    supply_t supply, pending;
    uint32_t pending_since;
    float droop; // 1 = no cut, falls when the 5 V rail sags
} power_t;

void power_init(power_t *p);
supply_t power_classify(int cc1_mv, int cc2_mv);
void power_update(power_t *p, int cc1_mv, int cc2_mv, int rail_mv, uint32_t now_ms); // every 10 ms
float power_budget_watts(const power_t *p);
// Sound is served first so an alarm is never lost to the lights.
void power_share(const power_t *p, float light_w, float sound_w, float *light_scale, float *sound_scale);

// ---- Controls --------------------------------------------------------------
typedef enum { BTN_NONE, BTN_DOWN, BTN_SHORT, BTN_LONG, BTN_UP_AFTER_LONG } button_event_t;
typedef struct {
    bool raw, down, long_sent;
    uint32_t raw_since, down_since;
} button_t;
button_event_t button_update(button_t *b, bool pressed, uint32_t now_ms, uint32_t long_ms);

typedef struct { uint8_t state; bool ready; } knob_t;
int knob_update(knob_t *k, bool a, bool b); // -1, 0 or +1 detent

// ---- Time and alarms -------------------------------------------------------
#define ALARM_MAX 10
#define ALARM_GRACE_S 600      // still ring if the power came back this late
#define ALARM_RING_S (30 * 60)

typedef struct {
    uint8_t enabled;
    uint8_t days; // bit 0 Sunday to bit 6 Saturday; 0 = once
    uint8_t hour, minute;
    uint8_t sunrise_min; // 0 = none
    uint8_t volume;      // 0 to 100
    uint8_t sound;       // see Sounds
} alarm_t;

// RV-8803 registers 0x00 to 0x06, seconds to year, in UTC
void rtc_encode(time_t utc, uint8_t reg[7]);
bool rtc_decode(const uint8_t reg[7], time_t *utc);
time_t utc_from_civil(int year, int month, int day, int h, int m, int s);
time_t alarm_next(const alarm_t *a, time_t after); // local time zone from TZ; 0 = never

// ---- Sounds ----------------------------------------------------------------
// 0 to 9 are the LowDrift sounds, 16 to 215 recordings on the card, 255 the tone.
#define SOUND_FILE 16
#define SOUND_FILE_MAX 200
#define SOUND_TONE 255
bool sound_known(int sound);

// ---- Settings --------------------------------------------------------------
#define STEP_MAX 8
typedef struct {
    uint16_t seconds;
    uint8_t level, volume; // 0 to 100
    uint16_t kelvin;
    uint8_t sound;
} step_t;

#define SETTINGS_VERSION 2
typedef struct {
    uint32_t version;
    char tz[48]; // POSIX rule, so daylight saving needs no phone
    alarm_t alarms[ALARM_MAX];
    step_t winddown[STEP_MAX];
    uint8_t winddown_steps;
    uint8_t sound;                           // what "on" plays
    sound_controls_t controls[SOUND_COUNT]; // the user's own five settings of each sound
    uint8_t volume, volume_cap;
    uint8_t light_level;
    uint16_t light_kelvin;
    uint8_t snooze_min;
    uint8_t swap_action; // 1 = press snoozes, hold stops
    int64_t alarm_done;  // last alarm time that was dealt with
} settings_t;
void settings_defaults(settings_t *s);
bool settings_valid(const settings_t *s);

// ---- The device ------------------------------------------------------------
typedef enum { MODE_OFF, MODE_ON, MODE_WINDDOWN, MODE_SUNRISE, MODE_ALARM, MODE_SNOOZE } mode_t_;

typedef enum { ASK_NOTHING, ASK_ON, ASK_OFF, ASK_WINDDOWN, ASK_STOP, ASK_SNOOZE } ask_t; // from the app

typedef struct {
    bool power_down, action_down, reset_down;
    int detents;
    ask_t ask;
} controls_t;
#define PAIR_HOLD_MS 3000
#define PAIR_OPEN_MS 120000 // SEC-2

typedef struct {
    float ch[CH_COUNT]; // linear, after power sharing
    float volume;       // 0 to 1, after power sharing
    uint8_t sound;      // what to play
    bool alarm;         // it must be heard: fall back to the tone
    bool boost_on, amp_on;
    uint8_t reset_countdown; // seconds left, 0 = not held
    bool time_ok;
    bool pairing; // new phones are welcome
} outputs_t;

typedef struct {
    settings_t *set;
    mode_t_ mode, before_alarm;
    button_t power, action, reset;
    power_t supply;
    light_t light;    // what is showing now, faded
    float volume;     // what is playing now, faded
    uint8_t sound;    // stays while it fades out
    bool alarm;
    uint32_t last_ms, mode_since, boost_since, idle_since;
    bool boost;
    time_t next_at, ring_at, ring_started, snooze_until, skip_sunrise;
    int next_index;
    bool save, factory_reset, quick;
    bool pairing, pair_held;
    uint32_t pair_since;
} device_t;

void device_init(device_t *d, settings_t *s, time_t utc, uint32_t now_ms);
void device_reschedule(device_t *d, time_t utc);
// Call every 10 ms. rail and cc values are in millivolts at the USB side.
void device_tick(device_t *d, const controls_t *c, int cc1_mv, int cc2_mv, int rail_mv,
                 time_t utc, bool time_ok, uint32_t now_ms, outputs_t *out);

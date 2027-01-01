// Host tests for components/core. Run with: make -C test
#include "core.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails, checks;
#define CHECK(x) do { checks++; if (!(x)) { fails++; printf("FAIL %s:%d  %s\n", __func__, __LINE__, #x); } } while (0)

static void tz(const char *s) { setenv("TZ", s, 1); tzset(); }
#define NEW_YORK "EST5EDT,M3.2.0,M11.1.0"

// ---- a whole device with a USB supply attached -----------------------------
typedef struct {
    settings_t set; device_t dev; outputs_t out; controls_t in;
    time_t utc; uint32_t ms; int cc; float volts, ohms, rail; bool time_ok;
} rig_t;

static void rig(rig_t *r, time_t utc)
{
    memset(r, 0, sizeof *r);
    settings_defaults(&r->set);
    r->utc = utc; r->ms = 1000; r->cc = 1700; r->volts = 5.1f; r->ohms = 0.26f; r->rail = 5.0f; r->time_ok = true;
    device_init(&r->dev, &r->set, utc, r->ms);
}
static void tick(rig_t *r)
{
    r->ms += 10;
    if (r->ms % 1000 == 0) r->utc++;
    device_tick(&r->dev, &r->in, r->cc, 0, (int)(r->rail * 1000), r->utc, r->time_ok, r->ms, &r->out);
    r->in.detents = 0;
    float v2 = r->out.volume * r->out.volume;
    float w = 1.75f + light_watts(r->out.ch) + (r->out.amp_on ? 0.3f + 3.0f * v2 : 0); // logic plus loads
    float i = w / (r->rail > 2 ? r->rail : 2);
    r->rail += (r->volts - i * r->ohms - r->rail) * 0.5f;
}
static void run(rig_t *r, float seconds) { for (int i = 0; i < seconds * 100; i++) tick(r); }
static void press(rig_t *r, bool *b, float s) { *b = true; run(r, s); *b = false; run(r, 0.05f); }
static float total(rig_t *r) { float t = 0; for (int i = 0; i < CH_COUNT; i++) t += r->out.ch[i]; return t; }

// ---- tests -----------------------------------------------------------------
static void test_light(void)
{
    float ch[CH_COUNT], last = -1;
    for (int k = 1800; k <= 6500; k += 50) {
        light_mix(&(light_t){1, k, 0, 0, 0}, ch);
        CHECK(ch[CH_COOL] >= last);                               // no step backwards in the sweep
        CHECK(last < 0 || ch[CH_COOL] - last < 0.05f);             // and no jump
        CHECK(fabsf(ch[CH_COOL] + ch[CH_WARM] - 1) < 1e-4f);       // same brightness throughout
        last = ch[CH_COOL];
    }
    light_mix(&(light_t){1, 1800, 0, 0, 0}, ch); CHECK(ch[CH_COOL] < 0.001f);
    light_mix(&(light_t){1, 6500, 0, 0, 0}, ch); CHECK(ch[CH_COOL] > 0.999f);
    uint32_t prev = 0; float worst = 0;
    for (int i = 0; i <= 3000; i++) { // a 30 s fade at 100 steps a second
        light_mix(&(light_t){i / 3000.0f, 1800, 0, 0, 0}, ch);
        uint32_t d = light_duty(ch[CH_WARM]);
        CHECK(d >= prev);
        if (prev > 200) worst = fmaxf(worst, (float)(d - prev) / prev);
        prev = d;
    }
    CHECK(prev == DUTY_FULL && light_duty(0) == 0 && light_duty(NAN) == 0 && light_duty(5) == DUTY_FULL);
    CHECK(worst < 0.03f); // steps above the first few are under 3 percent
}

static void test_power(void)
{
    CHECK(power_classify(1700, 0) == SUPPLY_3A && power_classify(0, 1680) == SUPPLY_3A);
    CHECK(power_classify(920, 0) == SUPPLY_1A5 && power_classify(400, 0) == SUPPLY_USB_DEFAULT && power_classify(0, 0) == SUPPLY_NONE);
    static const struct { int cc; float volts, ohms; } s[] = {
        {1700, 5.1f, .16f}, {1700, 5.1f, .26f}, {1700, 4.75f, .31f}, {920, 5.0f, .31f}, {920, 4.75f, .4f}, {400, 4.75f, .4f}};
    for (size_t i = 0; i < sizeof s / sizeof *s; i++) {
        rig_t r; rig(&r, 1800000000);
        r.cc = s[i].cc; r.volts = s[i].volts; r.ohms = s[i].ohms;
        r.set.light_level = 100; r.set.light_kelvin = 4000; r.set.volume = 100; r.set.volume_cap = 100;
        run(&r, 1);
        press(&r, &r.in.power_down, 0.1f);
        float low = 9, peak = 0;
        for (int k = 0; k < 3000; k++) {
            tick(&r);
            low = fminf(low, r.rail); peak = fmaxf(peak, (r.volts - r.rail) / r.ohms);
        }
        CHECK(low > 3.7f); CHECK(peak < (s[i].cc > 1230 ? 2.8f : s[i].cc > 660 ? 1.6f : 0.6f));
        CHECK(r.out.volume > 0); // dims, does not reset, still plays
        printf("  supply %d mV, %.2f V, %.2f ohm: rail low %.2f V, peak %.2f A, light %.0f%%, sound %.0f%%\n",
               s[i].cc, s[i].volts, s[i].ohms, low, peak, 100 * total(&r), 100 * r.out.volume);
    }
}

static void test_supply_change(void)
{
    rig_t r; rig(&r, 1800000000);
    r.set.light_level = 100; run(&r, 1); press(&r, &r.in.power_down, 0.1f); run(&r, 3);
    float before = total(&r);
    r.cc = 400; tick(&r);
    CHECK(total(&r) < before * 0.3f); // a weaker supply is respected within one tick
    r.cc = 1700; run(&r, 0.1f); CHECK(total(&r) < before * 0.3f);
    run(&r, 1); CHECK(total(&r) > before * 0.9f);
}

static void test_buttons(void)
{
    button_t b = {0}; uint32_t t = 0; int down = 0, s = 0, l = 0, up = 0;
    #define FEED(p, ms) for (int i_ = 0; i_ < (ms); i_++) { switch (button_update(&b, (p), ++t, 700)) { \
        case BTN_DOWN: down++; break; case BTN_SHORT: s++; break; case BTN_LONG: l++; break; case BTN_UP_AFTER_LONG: up++; break; default: break; } }
    for (int i = 0; i < 5; i++) { FEED(1, 1); FEED(0, 1); } // contact bounce
    FEED(1, 100); for (int i = 0; i < 5; i++) { FEED(0, 2); FEED(1, 1); } FEED(0, 50);
    CHECK(down == 1 && s == 1 && l == 0);
    FEED(1, 900); FEED(0, 50); CHECK(down == 2 && s == 1 && l == 1 && up == 1);
    FEED(1, 5); FEED(0, 50); CHECK(down == 2); // a static spike is ignored
}

static void test_knob(void)
{
    static const int seq[4] = {0, 1, 3, 2};
    knob_t k = {0}; int pos = 0, n = 0;
    knob_update(&k, 0, 0);
    for (int i = 0; i < 200; i++) { pos = (pos + 1) & 3; n += knob_update(&k, seq[pos] >> 1, seq[pos] & 1); n += knob_update(&k, seq[pos] >> 1, seq[pos] & 1); }
    CHECK(n == 200);
    for (int i = 0; i < 150; i++) { pos = (pos + 3) & 3; n += knob_update(&k, seq[pos] >> 1, seq[pos] & 1); }
    CHECK(n == 50);
    for (int i = 0; i < 9; i++) { int p = i & 1 ? pos : (pos + 1) & 3; n += knob_update(&k, seq[p] >> 1, seq[p] & 1); } // sitting on an edge
    CHECK(n >= 50 && n <= 51);
}

static void test_rtc(void)
{
    uint8_t reg[7]; time_t t;
    unsigned seed = 7;
    for (int i = 0; i < 20000; i++) {
        time_t want = 1767225600 + (time_t)(rand_r(&seed) % 2000000000u);
        rtc_encode(want, reg);
        CHECK(rtc_decode(reg, &t) && t == want);
    }
    memset(reg, 0, 7); CHECK(!rtc_decode(reg, &t));      // a chip that lost its power
    memset(reg, 0xff, 7); CHECK(!rtc_decode(reg, &t));   // a bus that does not answer
}

static void test_alarm_dates(void)
{
    tz(NEW_YORK);
    alarm_t a = {.enabled = 1, .days = 0x3e, .hour = 7, .minute = 0, .volume = 50};
    // 2027: clocks go forward Sunday 14 March and back Sunday 7 November
    time_t fri = utc_from_civil(2027, 3, 12, 12, 0, 0);       // Friday 07:00 EST, exactly at the alarm
    CHECK(alarm_next(&a, fri) == utc_from_civil(2027, 3, 15, 11, 0, 0)); // Monday 07:00 EDT
    CHECK(alarm_next(&a, fri - 1) == fri);
    CHECK(alarm_next(&a, utc_from_civil(2027, 11, 5, 11, 0, 0)) == utc_from_civil(2027, 11, 8, 12, 0, 0));
    alarm_t gap = {.enabled = 1, .days = 0x7f, .hour = 2, .minute = 30};
    for (int which = 0; which < 2; which++) { // 02:30 does not exist one night and happens twice another
        time_t t = which ? utc_from_civil(2027, 11, 5, 0, 0, 0) : utc_from_civil(2027, 3, 12, 0, 0, 0);
        int n = 0; time_t end = t + 5 * 86400, last = 0;
        while ((t = alarm_next(&gap, t)) && t < end) { n++; CHECK(!last || (t - last >= 22 * 3600 && t - last <= 26 * 3600)); last = t; }
        CHECK(n == 5);
    }
    alarm_t once = {.enabled = 1, .hour = 6, .minute = 15};
    time_t now = utc_from_civil(2027, 1, 1, 12, 0, 0);
    CHECK(alarm_next(&once, now) == utc_from_civil(2027, 1, 2, 11, 15, 0));
    once.enabled = 0; CHECK(alarm_next(&once, now) == 0);
    tz("UTC0");
}

static void set_alarm(rig_t *r, int minutes_ahead, int sunrise, int days)
{
    struct tm t; time_t at = r->utc + minutes_ahead * 60; localtime_r(&at, &t);
    r->set.alarms[0] = (alarm_t){1, (uint8_t)days, (uint8_t)t.tm_hour, (uint8_t)t.tm_min, (uint8_t)sunrise, 50, SOUND_TONE};
    device_reschedule(&r->dev, r->utc);
}

static void test_alarm_cycle(void)
{
    rig_t r; rig(&r, 1800000000 - 1800000000 % 60);
    set_alarm(&r, 12, 10, 0x7f);
    run(&r, 60); CHECK(r.dev.mode == MODE_OFF && total(&r) == 0 && !r.out.boost_on);
    run(&r, 70); CHECK(r.dev.mode == MODE_SUNRISE && !r.out.amp_on);
    run(&r, 300); float half = r.dev.light.level; CHECK(half > 0.4f && half < 0.65f && r.out.volume == 0);
    run(&r, 720 - 430 - 2); CHECK(r.dev.mode == MODE_SUNRISE && r.dev.light.level > 0.95f);
    run(&r, 3); CHECK(r.dev.mode == MODE_ALARM && r.out.alarm && r.out.sound == SOUND_TONE && r.out.volume > 0 && r.out.volume < 0.2f);
    run(&r, 25); CHECK(r.out.volume > 0.45f);
    press(&r, &r.in.action_down, 0.8f); CHECK(r.dev.mode == MODE_SNOOZE);
    run(&r, 1); CHECK(r.out.volume == 0);
    run(&r, 9 * 60 - 5); CHECK(r.dev.mode == MODE_SNOOZE);
    run(&r, 6); CHECK(r.dev.mode == MODE_ALARM);
    press(&r, &r.in.action_down, 0.1f); CHECK(r.dev.mode == MODE_OFF);
    run(&r, 8); CHECK(total(&r) == 0 && !r.out.boost_on && !r.out.amp_on);
    CHECK(r.set.alarms[0].enabled && r.dev.next_at - r.dev.ring_at == 86400);
    run(&r, 700); CHECK(r.dev.mode == MODE_OFF); // it does not ring twice
}

static void test_alarm_edges(void)
{
    time_t t0 = 1800000000 - 1800000000 % 60;
    rig_t r; rig(&r, t0); set_alarm(&r, 1, 0, 0); // once, no sunrise
    press(&r, &r.in.power_down, 0.1f); CHECK(r.dev.mode == MODE_ON);
    press(&r, &r.in.power_down, 0.1f); CHECK(r.dev.mode == MODE_OFF); // off leaves it armed
    run(&r, 62); CHECK(r.dev.mode == MODE_ALARM);
    run(&r, 30 * 60); CHECK(r.dev.mode == MODE_OFF); // gives up after 30 minutes
    CHECK(!r.set.alarms[0].enabled);

    rig(&r, t0); set_alarm(&r, 1, 0, 0x7f); // the power is out across the alarm time
    device_init(&r.dev, &r.set, t0 + 300, r.ms); r.utc = t0 + 300; run(&r, 1); CHECK(r.dev.mode == MODE_ALARM);
    press(&r, &r.in.action_down, 0.1f); CHECK(r.dev.mode == MODE_OFF);
    device_init(&r.dev, &r.set, r.utc, r.ms); run(&r, 5); CHECK(r.dev.mode == MODE_OFF); // and again after it was stopped
    device_init(&r.dev, &r.set, t0 + 86400 + 7200, r.ms); r.utc = t0 + 86400 + 7200; run(&r, 5); CHECK(r.dev.mode == MODE_OFF); // two hours late: no

    rig(&r, t0); set_alarm(&r, 1, 0, 0x7f); r.time_ok = false; run(&r, 90); CHECK(r.dev.mode == MODE_OFF && !r.out.time_ok);
    rig(&r, t0); set_alarm(&r, 5, 4, 0x7f); run(&r, 90); CHECK(r.dev.mode == MODE_SUNRISE);
    press(&r, &r.in.power_down, 0.1f); run(&r, 60); CHECK(r.dev.mode == MODE_OFF); // sunrise refused
    run(&r, 160); CHECK(r.dev.mode == MODE_ALARM);                                 // alarm still comes
    rig(&r, t0); r.set.swap_action = 1; set_alarm(&r, 1, 0, 0x7f); run(&r, 65);
    press(&r, &r.in.action_down, 0.1f); CHECK(r.dev.mode == MODE_SNOOZE);
    press(&r, &r.in.power_down, 0.1f); CHECK(r.dev.mode == MODE_OFF);
}

static void test_controls(void)
{
    rig_t r; rig(&r, 1800000000);
    run(&r, 1); CHECK(!r.out.boost_on);
    r.in.power_down = true; int t = 0;
    while (total(&r) == 0 && t < 100) { tick(&r); t++; if (total(&r) > 0) CHECK(r.out.boost_on); }
    CHECK(t <= 10); // BTN-9: light within 100 ms, boost settling included
    r.in.power_down = false; run(&r, 2);
    r.in.detents = 5; tick(&r); CHECK(r.set.volume == 40 && r.dev.save);
    r.in.detents = 100; tick(&r); CHECK(r.set.volume == 60); // AUD-6 cap
    r.in.detents = -100; tick(&r); CHECK(r.set.volume == 0);
    press(&r, &r.in.action_down, 0.1f); CHECK(r.dev.mode == MODE_WINDDOWN);
    run(&r, 300); CHECK(r.dev.light.level > 0.49f); run(&r, 1300); CHECK(r.dev.light.kelvin < 1810);
    run(&r, 520); CHECK(r.dev.mode == MODE_OFF && total(&r) == 0);
    r.in.reset_down = true; run(&r, 3.5f); CHECK(r.out.reset_countdown == 7 && !r.dev.factory_reset);
    r.in.reset_down = false; run(&r, 1); CHECK(r.out.reset_countdown == 0 && !r.dev.factory_reset);
    r.in.reset_down = true; run(&r, 10.2f); CHECK(r.dev.factory_reset);
}

static void test_no_steps(void) // AUD-9 and LGT-3: whatever is pressed, light and sound only glide
{
    rig_t r; rig(&r, 1800000000 - 1800000000 % 60); set_alarm(&r, 20, 15, 0x7f);
    unsigned seed = 3; float light = 0, vol = 0, wl = 0, wv = 0;
    for (int i = 0; i < 400000; i++) {
        if (rand_r(&seed) % 300 == 0) r.in.power_down = !r.in.power_down;
        if (rand_r(&seed) % 200 == 0) r.in.action_down = !r.in.action_down;
        if (rand_r(&seed) % 100 == 0) r.in.detents = rand_r(&seed) % 7 - 3;
        tick(&r);
        wl = fmaxf(wl, fabsf(r.dev.light.level - light)); wv = fmaxf(wv, fabsf(r.out.volume - vol));
        light = r.dev.light.level; vol = r.out.volume;
        CHECK(!(total(&r) > 0 || r.out.amp_on) || r.out.boost_on);
        CHECK(r.rail > 3.9f);
    }
    CHECK(wl < 0.01f && wv < 0.04f);
}

static void test_sound_choice(void)
{
    rig_t r; rig(&r, 1800000000 - 1800000000 % 60);
    press(&r, &r.in.power_down, 0.1f); run(&r, 2); CHECK(r.out.sound == SOUND_BASEMENT_AC && !r.out.alarm);
    r.set.sound = SOUND_FILE + 3; tick(&r); CHECK(r.out.sound == SOUND_FILE + 3);
    r.set.winddown[1].sound = SOUND_DEEP_DRIFT; r.set.winddown[2].sound = SOUND_FILE;
    press(&r, &r.in.action_down, 0.1f); CHECK(r.dev.mode == MODE_WINDDOWN && r.out.sound == SOUND_BASEMENT_AC);
    run(&r, 620); CHECK(r.out.sound == SOUND_DEEP_DRIFT); run(&r, 600); CHECK(r.out.sound == SOUND_FILE);
    press(&r, &r.in.action_down, 0.1f); run(&r, 3);
    set_alarm(&r, 1, 0, 0x7f); r.set.alarms[0].sound = SOUND_FILE + 7; run(&r, 90);
    CHECK(r.dev.mode == MODE_ALARM && r.out.alarm && r.out.sound == SOUND_FILE + 7);
    press(&r, &r.in.action_down, 0.1f); CHECK(r.out.alarm && r.out.volume > 0 && r.out.sound == SOUND_FILE + 7); // fades out as itself
    press(&r, &r.in.power_down, 0.1f); CHECK(!r.out.alarm && r.out.sound == SOUND_FILE + 3);
}

static void test_pairing(void) // SEC-2
{
    rig_t r; rig(&r, 1800000000 - 1800000000 % 60); run(&r, 300); CHECK(!r.out.pairing);
    press(&r, &r.in.action_down, 2.9f); CHECK(!r.out.pairing);
    r.in.action_down = false; run(&r, 30); press(&r, &r.in.power_down, 0.1f); run(&r, 1); if (r.dev.mode != MODE_OFF) { press(&r, &r.in.power_down, 0.1f); run(&r, 1); } run(&r, 10); CHECK(r.dev.mode == MODE_OFF && total(&r) == 0);
    press(&r, &r.in.action_down, 3.1f); CHECK(r.out.pairing); float top = 0, blue = 0;
    for (int i = 0; i < 400; i++) { tick(&r); if (r.dev.mode == MODE_OFF) { float t = total(&r); if (t > top) { top = t; blue = r.out.ch[2] / t; } } }
    CHECK(r.dev.mode != MODE_OFF || (top > 0.02f && blue > 0.5f)); run(&r, 110); CHECK(r.out.pairing); run(&r, 7); CHECK(!r.out.pairing);
    r.in.action_down = true; run(&r, 300); CHECK(!r.out.pairing); r.in.action_down = false; run(&r, 1); CHECK(!r.out.pairing); // a stuck button does not keep it open
    rig_t a; rig(&a, 1800000000 - 1800000000 % 60); set_alarm(&a, 1, 0, 0x7f); run(&a, 62); CHECK(a.dev.mode == MODE_ALARM);
    a.in.action_down = true; run(&a, 20); CHECK(a.dev.mode == MODE_SNOOZE && !a.out.pairing); a.in.action_down = false; run(&a, 1); CHECK(!a.out.pairing); // nor does half asleep fumbling
    rig(&a, 1800000000 - 1800000000 % 60); a.set.swap_action = 1; set_alarm(&a, 1, 0, 0x7f); run(&a, 62); a.in.action_down = true; run(&a, 20); CHECK(a.dev.mode == MODE_OFF && !a.out.pairing);
}
static void say(rig_t *r, ask_t a) { r->in.ask = a; tick(r); r->in.ask = ASK_NOTHING; run(r, 0.5f); }
static void test_app_asks(void)
{
    rig_t r; rig(&r, 1800000000 - 1800000000 % 60); set_alarm(&r, 2, 0, 0x7f);
    say(&r, ASK_ON); CHECK(r.dev.mode == MODE_ON); say(&r, ASK_ON); CHECK(r.dev.mode == MODE_ON); say(&r, ASK_STOP); CHECK(r.dev.mode == MODE_ON); say(&r, ASK_SNOOZE); CHECK(r.dev.mode == MODE_ON);
    say(&r, ASK_WINDDOWN); CHECK(r.dev.mode == MODE_WINDDOWN); say(&r, ASK_OFF); CHECK(r.dev.mode == MODE_OFF); say(&r, ASK_OFF); CHECK(r.dev.mode == MODE_OFF);
    run(&r, 120); CHECK(r.dev.mode == MODE_ALARM); say(&r, ASK_SNOOZE); CHECK(r.dev.mode == MODE_SNOOZE); run(&r, 9 * 60 + 1); CHECK(r.dev.mode == MODE_ALARM); say(&r, ASK_STOP); CHECK(r.dev.mode == MODE_OFF); run(&r, 1200); CHECK(r.dev.mode == MODE_OFF);
    set_alarm(&r, 1, 0, 0x7f); run(&r, 61); CHECK(r.dev.mode == MODE_ALARM); say(&r, ASK_ON); CHECK(r.dev.mode == MODE_ON); run(&r, 1200); CHECK(r.dev.mode == MODE_ON); // stopped, and stays so
}
static void test_settings(void)
{
    settings_t s; settings_defaults(&s); CHECK(settings_valid(&s));
    s.alarms[3].hour = 24; CHECK(!settings_valid(&s));
    settings_defaults(&s); s.sound = 12; CHECK(!settings_valid(&s));
    settings_defaults(&s); s.winddown[0].sound = 250; CHECK(!settings_valid(&s));
    settings_defaults(&s); s.controls[4].hum = 101; CHECK(!settings_valid(&s));
    settings_defaults(&s); memset(s.tz, 'x', sizeof s.tz); CHECK(!settings_valid(&s));
}

int main(void)
{
    tz("UTC0");
    test_light(); test_power(); test_supply_change(); test_buttons(); test_knob(); test_rtc(); test_alarm_dates();
    test_alarm_cycle(); test_alarm_edges(); test_controls(); test_no_steps(); test_sound_choice(); test_pairing(); test_app_asks(); test_settings();
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}

#include "core.h"
#include <string.h>

#define HOLD_MS 700
#define RESET_HOLD_MS 10000
#define BOOST_SETTLE_MS 50
#define BOOST_IDLE_MS 3000
#define FADE_MS 1500.0f
#define SOUND_FULL_W 3.0f // amplifier draw at full volume, estimated
#define SOUND_IDLE_W 0.3f

static float toward(float x, float target, float step)
{
    return x < target ? (x + step > target ? target : x + step) : (x - step < target ? target : x - step);
}

static bool find_next(device_t *d, time_t after)
{
    d->next_at = 0;
    for (int i = 0; i < ALARM_MAX; i++) {
        time_t t = alarm_next(&d->set->alarms[i], after);
        if (t && (!d->next_at || t < d->next_at)) {
            d->next_at = t;
            d->next_index = i;
        }
    }
    return d->next_at != 0;
}

void device_reschedule(device_t *d, time_t utc)
{
    // Look back a little, so a power cut across the alarm time still rings,
    // but never repeat an alarm that was already dealt with.
    time_t after = utc - ALARM_GRACE_S;
    if (d->set->alarm_done > after && d->set->alarm_done <= utc) after = (time_t)d->set->alarm_done;
    find_next(d, after);
}

void device_init(device_t *d, settings_t *s, time_t utc, uint32_t now)
{
    memset(d, 0, sizeof *d);
    d->set = s;
    d->last_ms = d->idle_since = now;
    d->light.kelvin = s->light_kelvin;
    power_init(&d->supply);
    device_reschedule(d, utc);
}

static void enter(device_t *d, mode_t_ m, uint32_t now)
{
    d->mode = m;
    d->mode_since = now;
}

static void alarm_finish(device_t *d, time_t utc, uint32_t now)
{
    alarm_t *a = &d->set->alarms[d->next_index];
    if (!a->days) a->enabled = 0; // one-time alarm is used up
    d->set->alarm_done = d->ring_at;
    d->save = d->quick = true;
    find_next(d, d->ring_at > utc ? d->ring_at : utc);
    enter(d, d->before_alarm, now);
}

static void alarm_snooze(device_t *d, time_t utc, uint32_t now)
{
    d->quick = true;
    d->snooze_until = utc + d->set->snooze_min * 60;
    enter(d, MODE_SNOOZE, now);
}

void device_tick(device_t *d, const controls_t *c, int cc1, int cc2, int rail,
                 time_t utc, bool time_ok, uint32_t now, outputs_t *out)
{
    settings_t *s = d->set;
    float dt = (float)(now - d->last_ms);
    d->last_ms = now;
    bool alarm_live = d->mode == MODE_ALARM || d->mode == MODE_SNOOZE;
    if (d->volume <= 0) d->quick = false;

    // Controls
    button_event_t pe = button_update(&d->power, c->power_down, now, HOLD_MS);
    button_event_t ae = button_update(&d->action, c->action_down, now, HOLD_MS);
    button_event_t re = button_update(&d->reset, c->reset_down, now, RESET_HOLD_MS);
    if (re == BTN_LONG) d->factory_reset = true;

    if (pe == BTN_DOWN) {
        if (alarm_live) {
            d->before_alarm = MODE_OFF;
            alarm_finish(d, utc, now);
        } else if (d->mode == MODE_OFF) enter(d, MODE_ON, now);
        else {
            if (d->mode == MODE_SUNRISE) d->skip_sunrise = d->next_at; // the alarm itself stays set
            enter(d, MODE_OFF, now);
        }
    }
    if (ae == BTN_SHORT || ae == BTN_LONG) {
        bool stop = (ae == BTN_SHORT) != (s->swap_action != 0);
        if (d->mode == MODE_ALARM) {
            if (stop) alarm_finish(d, utc, now);
            else alarm_snooze(d, utc, now);
        } else if (d->mode == MODE_SNOOZE) {
            if (stop) alarm_finish(d, utc, now);
        } else if (ae == BTN_SHORT) enter(d, d->mode == MODE_WINDDOWN ? MODE_OFF : MODE_WINDDOWN, now);
    }
    // Holding the knob while no alarm is ringing lets a new phone pair (SEC-2)
    if (!d->action.down) d->pair_held = false;
    else if (!alarm_live && !d->pair_held && now - d->action.down_since >= PAIR_HOLD_MS) {
        d->pair_held = d->pairing = true;
        d->pair_since = now;
    }
    if (alarm_live) d->pair_held = true; // not with the press that dealt with an alarm
    if (d->pairing && now - d->pair_since >= PAIR_OPEN_MS) d->pairing = false;

    switch (c->ask) { // the app; the same rules as the buttons
    case ASK_ON:
    case ASK_WINDDOWN:
        if (alarm_live) alarm_finish(d, utc, now);
        enter(d, c->ask == ASK_ON ? MODE_ON : MODE_WINDDOWN, now);
        break;
    case ASK_OFF:
    case ASK_STOP:
        if (alarm_live) alarm_finish(d, utc, now);
        else if (c->ask == ASK_OFF) {
            if (d->mode == MODE_SUNRISE) d->skip_sunrise = d->next_at;
            enter(d, MODE_OFF, now);
        }
        break;
    case ASK_SNOOZE:
        if (d->mode == MODE_ALARM) alarm_snooze(d, utc, now);
        break;
    default: break;
    }
    if (c->detents) {
        int v = s->volume + 2 * c->detents;
        s->volume = (uint8_t)(v < 0 ? 0 : v > s->volume_cap ? s->volume_cap : v);
        d->save = true;
    }

    // Schedule
    alarm_t *next = &s->alarms[d->next_index];
    if (time_ok && d->next_at && d->mode != MODE_ALARM && d->mode != MODE_SNOOZE) {
        if (utc >= d->next_at) {
            if (utc - d->next_at <= ALARM_GRACE_S) {
                d->before_alarm = MODE_OFF;
                d->ring_at = d->next_at;
                d->ring_started = utc;
                enter(d, MODE_ALARM, now);
            } else find_next(d, utc); // the clock was moved forward past it
        } else if (next->sunrise_min && utc >= d->next_at - next->sunrise_min * 60 && d->mode == MODE_OFF &&
                   d->skip_sunrise != d->next_at)
            enter(d, MODE_SUNRISE, now);
    }
    if (d->mode == MODE_SNOOZE && utc >= d->snooze_until) enter(d, MODE_ALARM, now);
    if (d->mode == MODE_ALARM && utc - d->ring_started >= ALARM_RING_S) alarm_finish(d, utc, now);
    if (d->mode == MODE_SUNRISE && (!d->next_at || !next->sunrise_min || utc < d->next_at - next->sunrise_min * 60))
        enter(d, MODE_OFF, now);

    // What should be showing and playing
    light_t want = {0, d->light.kelvin, 0, 0, 0};
    d->alarm = d->alarm && d->mode != MODE_ON && d->mode != MODE_WINDDOWN;
    float volume = 0, light_ms = FADE_MS, sound_ms = FADE_MS;
    switch (d->mode) {
    case MODE_ON:
        want.level = s->light_level / 100.0f;
        want.kelvin = s->light_kelvin;
        volume = s->volume / 100.0f;
        d->sound = s->sound;
        break;
    case MODE_WINDDOWN: {
        uint32_t t = now - d->mode_since;
        int i = 0;
        while (i < s->winddown_steps && t >= s->winddown[i].seconds * 1000u) t -= s->winddown[i++].seconds * 1000u;
        if (i == s->winddown_steps) {
            enter(d, MODE_OFF, now);
            break;
        }
        want.level = s->winddown[i].level / 100.0f;
        want.kelvin = s->winddown[i].kelvin;
        volume = s->winddown[i].volume / 100.0f;
        d->sound = s->winddown[i].sound;
        light_ms = 10000;
        break;
    }
    case MODE_SUNRISE:
    case MODE_ALARM:
    case MODE_SNOOZE: {
        const alarm_t *a = &s->alarms[d->next_index];
        float x = 1;
        if (d->mode == MODE_SUNRISE) x = 1 - (float)(d->next_at - utc) / (a->sunrise_min * 60.0f);
        want.level = a->sunrise_min ? x : (d->mode == MODE_ALARM ? 0.3f : 0);
        want.kelvin = 1800 + 2200 * x;
        if (d->mode == MODE_ALARM) {
            volume = a->volume / 100.0f;
            d->sound = a->sound;
            d->alarm = true;
            if (volume < 0.1f) volume = 0.1f; // an alarm is never silent
            sound_ms = 20000;                 // rises gently
        }
        break;
    }
    default: break;
    }
    if (d->quick && volume < d->volume) sound_ms = 300; // a stopped alarm goes quiet fast

    // The boost converter comes up first, then loads; it goes off last.
    bool breathe = d->pairing && d->mode == MODE_OFF;
    bool need = breathe || want.level > 0 || volume > 0 || d->light.level > 0 || d->volume > 0;
    if (need) {
        if (!d->boost) {
            d->boost = true;
            d->boost_since = now;
        }
        d->idle_since = now;
    } else if (d->boost && now - d->idle_since >= BOOST_IDLE_MS) d->boost = false;
    bool ready = d->boost && now - d->boost_since >= BOOST_SETTLE_MS;

    if (ready) {
        if (d->light.level <= 0) d->light.kelvin = want.kelvin; // no colour sweep from dark
        d->light.level = toward(d->light.level, want.level, dt / light_ms);
        d->light.kelvin = toward(d->light.kelvin, want.kelvin, dt * 4700 / light_ms);
        d->volume = toward(d->volume, volume, dt / sound_ms);
    }

    // Fit what is wanted into what the supply can give
    power_update(&d->supply, cc1, cc2, rail, now);
    light_mix(&d->light, out->ch);
    if (breathe && d->light.level <= 0) { // ready to pair: slow blue breathing
        float x = (float)((now - d->pair_since) % 3000) / 1500;
        light_mix(&(light_t){0.35f * (x < 1 ? x : 2 - x), 0, 0, 0.2f, 1}, out->ch);
    }
    float vol = d->volume, ls, ss;
    float sound_w = vol > 0 ? SOUND_IDLE_W + SOUND_FULL_W * vol * vol : 0;
    power_share(&d->supply, light_watts(out->ch), sound_w, &ls, &ss);
    for (int i = 0; i < CH_COUNT; i++) out->ch[i] = ready ? out->ch[i] * ls : 0;
    out->volume = ready ? vol * ss : 0;
    out->boost_on = d->boost;
    out->amp_on = ready && (vol > 0 || volume > 0);
    out->sound = d->sound;
    out->alarm = d->alarm;
    out->time_ok = time_ok;
    out->pairing = d->pairing;
    out->reset_countdown = 0;
    if (d->reset.down && !d->reset.long_sent && now - d->reset.down_since < RESET_HOLD_MS)
        out->reset_countdown = (uint8_t)(10 - (now - d->reset.down_since) / 1000);
}

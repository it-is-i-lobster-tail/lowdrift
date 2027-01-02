#include "core.h"
#include <string.h>

static uint8_t bcd(int v) { return (uint8_t)(v / 10 << 4 | v % 10); }
static int unbcd(uint8_t v) { return (v >> 4) * 10 + (v & 15); }

time_t utc_from_civil(int y, int m, int d, int h, int mi, int s) // days algorithm: H. Hinnant
{
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153u * (unsigned)(m + (m > 2 ? -3 : 9)) + 2) / 5 + (unsigned)d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return ((time_t)era * 146097 + (time_t)doe - 719468) * 86400 + h * 3600 + mi * 60 + s;
}

void rtc_encode(time_t utc, uint8_t r[7])
{
    struct tm t;
    gmtime_r(&utc, &t);
    r[0] = bcd(t.tm_sec);
    r[1] = bcd(t.tm_min);
    r[2] = bcd(t.tm_hour);
    r[3] = (uint8_t)(1 << t.tm_wday); // the chip stores the weekday as one bit
    r[4] = bcd(t.tm_mday);
    r[5] = bcd(t.tm_mon + 1);
    r[6] = bcd(t.tm_year % 100);
}

bool rtc_decode(const uint8_t r[7], time_t *utc)
{
    int s = unbcd(r[0] & 0x7f), mi = unbcd(r[1] & 0x7f), h = unbcd(r[2] & 0x3f);
    int d = unbcd(r[4] & 0x3f), mo = unbcd(r[5] & 0x1f), y = 2000 + unbcd(r[6]);
    if (s > 59 || mi > 59 || h > 23 || d < 1 || d > 31 || mo < 1 || mo > 12 || y < 2026 || y > 2099) return false;
    *utc = utc_from_civil(y, mo, d, h, mi, s);
    return true;
}

time_t alarm_next(const alarm_t *a, time_t after)
{
    if (!a->enabled) return 0;
    struct tm base;
    localtime_r(&after, &base);
    for (int i = 0; i <= 8; i++) {
        struct tm t = base;
        t.tm_mday += i;
        t.tm_hour = a->hour;
        t.tm_min = a->minute;
        t.tm_sec = 0;
        t.tm_isdst = -1; // let the time zone rule decide
        time_t at = mktime(&t);
        // Weekday of the calendar day asked for, not of a time moved by a clock change.
        if (a->days && !(a->days >> ((base.tm_wday + i) % 7) & 1)) continue;
        if (at > after) return at;
    }
    return 0;
}

void settings_defaults(settings_t *s)
{
    memset(s, 0, sizeof *s);
    s->version = SETTINGS_VERSION;
    strcpy(s->tz, "UTC0");
    s->volume = 30;
    s->volume_cap = 60;
    s->light_level = 60;
    s->light_kelvin = 2700;
    s->snooze_min = 9;
    s->sound = SOUND_BASEMENT_AC; // the app's choice for a first start
    memcpy(s->controls, k_sound_defaults, sizeof s->controls);
    for (int i = 0; i < ALARM_MAX; i++) s->alarms[i].sound = SOUND_TONE;
    s->winddown_steps = 3;
    s->winddown[0] = (step_t){600, 50, 30, 2700, SOUND_BASEMENT_AC};
    s->winddown[1] = (step_t){600, 25, 30, 2000, SOUND_BASEMENT_AC};
    s->winddown[2] = (step_t){900, 5, 25, 1800, SOUND_BASEMENT_AC};
}

bool sound_known(int s)
{
    return (s >= 0 && s < SOUND_COUNT) || (s >= SOUND_FILE && s < SOUND_FILE + SOUND_FILE_MAX) || s == SOUND_TONE;
}

bool settings_valid(const settings_t *s)
{
    if (s->version != SETTINGS_VERSION || !memchr(s->tz, 0, sizeof s->tz)) return false;
    if (s->winddown_steps > STEP_MAX || s->volume > 100 || s->volume_cap > 100 || s->light_level > 100) return false;
    if (s->snooze_min < 1 || s->snooze_min > 60 || s->light_kelvin < 1800 || s->light_kelvin > 6500) return false;
    for (int i = 0; i < ALARM_MAX; i++) {
        const alarm_t *a = &s->alarms[i];
        if (a->hour > 23 || a->minute > 59 || a->days > 127 || a->sunrise_min > 60 || a->volume > 100 || !sound_known(a->sound)) return false;
    }
    for (int i = 0; i < s->winddown_steps; i++) {
        const step_t *w = &s->winddown[i];
        if (w->level > 100 || w->volume > 100 || w->kelvin < 1800 || w->kelvin > 6500 || !sound_known(w->sound)) return false;
    }
    for (int i = 0; i < SOUND_COUNT; i++) {
        const sound_controls_t *c = &s->controls[i];
        if (c->depth > 100 || c->airflow > 100 || c->hum > 100 || c->flutter > 100 || c->drift > 100) return false;
    }
    if (!sound_known(s->sound)) return false;
    return true;
}

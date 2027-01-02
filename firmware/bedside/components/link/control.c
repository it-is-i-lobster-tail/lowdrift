#include "link.h"
#include <string.h>

static uint8_t *u8(uint8_t *p, unsigned v) { *p = (uint8_t)v; return p + 1; }
static uint8_t *u16(uint8_t *p, unsigned v) { return u8(u8(p, v), v >> 8); }
static uint8_t *u32(uint8_t *p, uint32_t v) { return u16(u16(p, v & 0xffff), v >> 16); }
static unsigned r16(const uint8_t *p) { return p[0] | (unsigned)p[1] << 8; }

size_t link_state(const settings_t *s, const device_t *d, const outputs_t *o, time_t utc, uint8_t out[LINK_MESSAGE_MAX])
{
    uint8_t *p = u8(u8(out, EV_STATE), 0);
    p = u8(u8(p, d->mode), (o->time_ok ? 1 : 0) | (o->pairing ? 2 : 0));
    p = u8(u8(u8(p, s->volume), s->sound), s->light_level);
    p = u8(u16(p, s->light_kelvin), d->supply.supply);
    return (size_t)(u32(u32(p, (uint32_t)utc), (uint32_t)d->next_at) - out);
}

static bool set_field(settings_t *s, unsigned field, unsigned v)
{
    if (field != 4 && v > 255) return false;
    switch (field) {
    case 1: s->volume = (uint8_t)v; break;
    case 2: s->volume_cap = (uint8_t)v; break;
    case 3: s->light_level = (uint8_t)v; break;
    case 4: s->light_kelvin = (uint16_t)v; break;
    case 5: s->sound = (uint8_t)v; return v != SOUND_TONE;
    case 6: s->snooze_min = (uint8_t)v; break;
    case 7: s->swap_action = (uint8_t)v; return v <= 1;
    default: return false;
    }
    return true;
}

size_t link_control(settings_t *s, const device_t *d, const outputs_t *o, time_t utc, const link_info_t *info,
                    const uint8_t *msg, size_t n, uint8_t reply[LINK_MESSAGE_MAX], link_effect_t *fx)
{
    memset(fx, 0, sizeof *fx);
    if (n < 2 || n > LINK_MESSAGE_MAX) return 0;
    const uint8_t *a = msg + 2;
    uint8_t *p = reply + 3;
    settings_t next = *s; // only kept if all of it makes sense
    link_status_t st = LINK_OK;
    bool change = false;
    n -= 2;
    switch (msg[0]) {
    case OP_HELLO: {
        size_t len = strnlen(info->version, 40);
        p = u32(u8(u8(u8(u8(p, LINK_VERSION), SOUND_FILE_MAX), ALARM_MAX), STEP_MAX), info->free_mb);
        memcpy(p, info->version, len);
        p += len;
        break;
    }
    case OP_STATE: {
        uint8_t ev[LINK_MESSAGE_MAX];
        size_t len = link_state(s, d, o, utc, ev) - 2;
        memcpy(p, ev + 2, len);
        p += len;
        break;
    }
    case OP_TIME: {
        uint64_t t = 0;
        if (n < 9 || n - 8 >= sizeof next.tz || memchr(a + 8, 0, n - 8)) { st = LINK_BAD; break; }
        for (int i = 7; i >= 0; i--) t = t << 8 | a[i];
        if (t < 1767225600 || t > 4102444800u) { st = LINK_BAD; break; } // 2026 to 2099, what the clock chip holds
        memset(next.tz, 0, sizeof next.tz);
        memcpy(next.tz, a + 8, n - 8);
        fx->time_set = true;
        fx->utc = (time_t)t;
        change = true;
        break;
    }
    case OP_DO:
        if (n != 1 || a[0] < ASK_ON || a[0] > ASK_SNOOZE) st = LINK_BAD;
        else fx->ask = (ask_t)a[0];
        break;
    case OP_SET:
        if (!n || n % 3) st = LINK_BAD;
        for (size_t i = 0; i + 3 <= n; i += 3) if (!set_field(&next, a[i], r16(a + i + 1))) st = LINK_BAD;
        if (next.volume > next.volume_cap) { // lowering the cap takes the volume along; asking for more is an error
            if (next.volume != s->volume) st = LINK_BAD;
            next.volume = next.volume_cap;
        }
        change = true;
        break;
    case OP_GET:
        p = u16(u8(u8(u8(p, s->volume), s->volume_cap), s->light_level), s->light_kelvin);
        p = u8(u8(u8(p, s->sound), s->snooze_min), s->swap_action);
        break;
    case OP_SET_CONTROLS:
        if (n != 6 || a[0] >= SOUND_COUNT) { st = LINK_BAD; break; }
        next.controls[a[0]] = (sound_controls_t){a[1], a[2], a[3], a[4], a[5]};
        change = true;
        break;
    case OP_GET_CONTROLS: {
        if (n != 1 || a[0] >= SOUND_COUNT) { st = LINK_BAD; break; }
        const sound_controls_t *c = &s->controls[a[0]];
        p = u8(u8(u8(u8(u8(u8(p, a[0]), c->depth), c->airflow), c->hum), c->flutter), c->drift);
        break;
    }
    case OP_SET_ALARM:
        if (n != 8 || a[0] >= ALARM_MAX || a[1] > 1) { st = LINK_BAD; break; }
        next.alarms[a[0]] = (alarm_t){.enabled = a[1], .days = a[2], .hour = a[3], .minute = a[4], .sunrise_min = a[5], .volume = a[6], .sound = a[7]};
        change = true;
        break;
    case OP_GET_ALARM: {
        if (n != 1 || a[0] >= ALARM_MAX) { st = LINK_BAD; break; }
        const alarm_t *q = &s->alarms[a[0]];
        p = u8(u8(u8(u8(p, a[0]), q->enabled), q->days), q->hour);
        p = u8(u8(u8(u8(p, q->minute), q->sunrise_min), q->volume), q->sound);
        break;
    }
    case OP_SET_ROUTINE:
        if (!n || n % 7 || n / 7 > STEP_MAX) { st = LINK_BAD; break; }
        memset(next.winddown, 0, sizeof next.winddown);
        next.winddown_steps = (uint8_t)(n / 7);
        for (size_t i = 0; i < n / 7; i++, a += 7)
            next.winddown[i] = (step_t){.seconds = (uint16_t)r16(a), .level = a[2], .volume = a[3], .kelvin = (uint16_t)r16(a + 4), .sound = a[6]};
        change = true;
        break;
    case OP_GET_ROUTINE:
        for (int i = 0; i < s->winddown_steps; i++) {
            const step_t *q = &s->winddown[i];
            p = u8(u16(u8(u8(u16(p, q->seconds), q->level), q->volume), q->kelvin), q->sound);
        }
        break;
    default: st = LINK_UNKNOWN;
    }
    if (st == LINK_OK && change && !settings_valid(&next)) st = LINK_BAD;
    if (st != LINK_OK) {
        memset(fx, 0, sizeof *fx);
        p = reply + 3;
    } else if (change) {
        *s = next;
        fx->changed = true;
    }
    reply[0] = msg[0] | 0x80;
    reply[1] = msg[1];
    reply[2] = (uint8_t)st;
    return (size_t)(p - reply);
}

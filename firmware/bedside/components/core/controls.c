#include "core.h"
#define DEBOUNCE_MS 12 // the encoder's switch can bounce for 10 ms

button_event_t button_update(button_t *b, bool pressed, uint32_t now, uint32_t long_ms)
{
    if (pressed != b->raw) {
        b->raw = pressed;
        b->raw_since = now;
    }
    if (b->raw != b->down && now - b->raw_since >= DEBOUNCE_MS) {
        b->down = b->raw;
        if (b->down) {
            b->down_since = now;
            b->long_sent = false;
            return BTN_DOWN;
        }
        return b->long_sent ? BTN_UP_AFTER_LONG : BTN_SHORT;
    }
    if (b->down && !b->long_sent && now - b->down_since >= long_ms) {
        b->long_sent = true;
        return BTN_LONG;
    }
    return BTN_NONE;
}

// The Grayhill 62S moves one quadrature step per detent. A jump of two steps
// has no known direction, so it is dropped instead of guessed.
int knob_update(knob_t *k, bool a, bool b)
{
    static const int8_t step[16] = {0, 1, -1, 0, -1, 0, 0, 1, 1, 0, 0, -1, 0, -1, 1, 0};
    uint8_t now = (uint8_t)(a << 1 | b);
    int r = k->ready ? step[k->state << 2 | now] : 0;
    k->state = now;
    k->ready = true;
    return r;
}

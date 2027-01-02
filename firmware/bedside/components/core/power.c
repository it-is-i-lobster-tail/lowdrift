#include "core.h"

// From the board simulation: what the 12 V side can take with the fuse at its
// lowest limit and an ordinary cable, with the controller's own share removed.
static const float k_budget[] = {0.3f, 0.6f, 4.5f, 8.0f};
#define RAIL_LOW_MV 4100 // start cutting; the controller resets near 3400
#define RAIL_OK_MV 4250

void power_init(power_t *p)
{
    *p = (power_t){.supply = SUPPLY_USB_DEFAULT, .pending = SUPPLY_USB_DEFAULT, .droop = 1};
}

supply_t power_classify(int cc1_mv, int cc2_mv)
{
    int mv = cc1_mv > cc2_mv ? cc1_mv : cc2_mv; // only one line is wired in a cable
    if (mv > 1230) return SUPPLY_3A;            // thresholds from the USB-C standard
    if (mv > 660) return SUPPLY_1A5;
    if (mv > 200) return SUPPLY_USB_DEFAULT;
    return SUPPLY_NONE;
}

void power_update(power_t *p, int cc1_mv, int cc2_mv, int rail_mv, uint32_t now_ms)
{
    supply_t s = power_classify(cc1_mv, cc2_mv);
    if (s != p->pending) {
        p->pending = s;
        p->pending_since = now_ms;
    }
    if (s < p->supply) p->supply = s; // less power: believe it at once
    else if (s > p->supply && now_ms - p->pending_since >= 200) p->supply = s;

    if (rail_mv < RAIL_LOW_MV) p->droop *= 0.85f;
    else if (rail_mv > RAIL_OK_MV) p->droop += 0.002f; // back to full in about 5 s
    if (p->droop > 1) p->droop = 1;
    if (p->droop < 0.02f) p->droop = 0.02f;
}

float power_budget_watts(const power_t *p) { return k_budget[p->supply] * p->droop; }

void power_share(const power_t *p, float light_w, float sound_w, float *light_scale, float *sound_scale)
{
    float left = power_budget_watts(p);
    *sound_scale = sound_w > left ? left / sound_w : 1;
    left -= sound_w * *sound_scale;
    if (left < 0) left = 0;
    *light_scale = light_w > left ? left / light_w : 1;
}

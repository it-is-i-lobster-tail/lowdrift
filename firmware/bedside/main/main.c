#include "app_link.h"
#include "audio.h"
#include "card.h"
#include "console.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "hal.h"
#include "store.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

static const char *TAG = "lowdrift";
static settings_t s_set;
static device_t s_dev;

static QueueHandle_t s_saves;

// Flash is slow, so saving happens here and never holds up a button or a fade.
static void save_task(void *arg)
{
    static settings_t copy;
    (void)arg;
    for (;;)
        if (xQueueReceive(s_saves, &copy, portMAX_DELAY) && store_save(&copy)) puts("SAVED");
}

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static void print_status(time_t utc, bool time_ok, const outputs_t *o, uint32_t worst_us)
{
    static const char *const mode[] = {"off", "on", "winddown", "sunrise", "alarm", "snooze"};
    audio_status_t a = audio_status();
    printf("STATUS mode=%s utc=%lld time_ok=%d next=%lld light=%.3f kelvin=%.0f volume=%d playing=%.3f sound=%d source=%s level=%.1f gaps=%d loops=%d audio_us=%d boost=%d "
           "amp=%d supply=%d droop=%.2f countdown=%d worst_us=%" PRIu32 " heap=%" PRIu32 "\n",
           mode[s_dev.mode], (long long)utc, time_ok, (long long)s_dev.next_at, s_dev.light.level, s_dev.light.kelvin,
           s_set.volume, o->volume, o->sound, a.source, a.level_db, a.gaps, a.loops, a.worst_us, o->boost_on, o->amp_on, s_dev.supply.supply, s_dev.supply.droop,
           o->reset_countdown, worst_us, esp_get_free_heap_size());
}

void app_main(void)
{
    card_init();
    hal_init(); // first: puts the converter and amplifier in their safe off state
    store_init();
    bool loaded = store_load(&s_set);
    console_init();
    setenv("TZ", s_set.tz, 1);
    tzset();

    time_t utc = 0;
    bool time_ok = hal_clock_read(&utc);
    device_init(&s_dev, &s_set, utc, now_ms());
    printf("READY settings=%s time_ok=%d slot=%s\n", loaded ? "loaded" : "defaults", time_ok, esp_ota_get_running_partition()->label);
    s_saves = xQueueCreate(1, sizeof(settings_t));
    xTaskCreatePinnedToCore(save_task, "save", 4096, NULL, 1, NULL, 1);
    link_init();
    radio_init();
    vTaskPrioritySet(NULL, 10);
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));

    outputs_t out = {0};
    uint32_t clock_at = now_ms(), save_at = 0, start = now_ms(), worst = 0;
    bool confirmed = false;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        int64_t t0 = esp_timer_get_time();
        uint32_t now = now_ms();
        console_t con = {0};
        console_poll(&s_set, &con);
        link_effect_t fx;
        link_tick(&s_set, &s_dev, &out, utc, &fx);
        if (fx.time_set) hal_clock_set(fx.utc);
        con.changed |= fx.changed;
        if (now - clock_at >= 100 || con.changed) {
            clock_at = now;
            bool was = time_ok;
            time_ok = hal_clock_read(&utc);
            if (con.changed || (time_ok && !was)) {
                setenv("TZ", s_set.tz, 1);
                tzset();
                device_reschedule(&s_dev, utc);
                s_dev.save = true;
            }
        }
        controls_t c = {0};
        hal_volts_t v;
        hal_controls(&c);
        c.ask = fx.ask;
        hal_volts(&v);
        device_tick(&s_dev, &c, v.cc1_mv, v.cc2_mv, v.rail_mv, utc, time_ok, now, &out);

        // Converter first on and last off. The core holds loads at zero until it settles.
        uint32_t duty[CH_COUNT];
        for (int i = 0; i < CH_COUNT; i++) duty[i] = light_duty(out.ch[i]);
        if (out.boost_on) hal_boost(true);
        hal_light(duty);
        hal_amp(out.amp_on);
        hal_sound(out.volume, out.sound, out.alarm, s_set.controls[out.sound < SOUND_COUNT ? out.sound : 0]);
        if (!out.boost_on) hal_boost(false);

        if (s_dev.factory_reset) {
            ESP_LOGW(TAG, "factory reset");
            vTaskDelay(pdMS_TO_TICKS(200)); // let a save in progress finish
            store_erase(); // settings, and the phones that were paired
            esp_restart();
        }
        if (s_dev.save) { // wait for the knob to rest, to spare the flash
            s_dev.save = false;
            save_at = now + 1000;
            if (!save_at) save_at = 1;
        }
        if (save_at && (int32_t)(now - save_at) >= 0) {
            save_at = 0;
            xQueueOverwrite(s_saves, &s_set); // only the newest matters
        }
        if (link_restart_due()) {
            vTaskDelay(pdMS_TO_TICKS(200));
            store_save(&s_set);
            esp_restart();
        }
        if (!confirmed && now - start > 10000) { // this firmware works: stop the automatic fall-back
            confirmed = true;
            esp_ota_mark_app_valid_cancel_rollback();
        }
        if (con.status) print_status(utc, time_ok, &out, worst);
        esp_task_wdt_reset();
        uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
        if (us > worst && now - start > 1000) worst = us;
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(10));
    }
}

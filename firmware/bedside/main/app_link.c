#include "app_link.h"
#include "audio.h"
#include "card.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/message_buffer.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <string.h>

// Quick messages are answered by the control loop, which owns the settings.
// Card and firmware work can take seconds and has a task of its own.
static const char *TAG = "link";
typedef struct { int16_t phone; uint8_t n, m[LINK_MESSAGE_MAX]; } quick_t;
static QueueHandle_t s_quick;
#define BACKLOG (20 * 1024) // more than the 16 KB a phone may have under way
enum { JOB_MESSAGE, JOB_BLOCK, JOB_GONE };
#define BLOCK_MAX 514
typedef struct { uint8_t what, phone, m[BLOCK_MAX]; } job_t;
static MessageBufferHandle_t s_jobs;
static portMUX_TYPE s_pen = portMUX_INITIALIZER_UNLOCKED;
static atomic_bool s_restart;
static atomic_uint s_free_mb;

// ---- Firmware slot ---------------------------------------------------------
static esp_ota_handle_t s_ota;
static const esp_partition_t *s_slot;
static bool fw_begin(uint32_t size)
{
    (void)size; // erased as it goes, so the sound never waits long
    s_slot = esp_ota_get_next_update_partition(NULL);
    return s_slot && esp_ota_begin(s_slot, OTA_WITH_SEQUENTIAL_WRITES, &s_ota) == ESP_OK;
}
static bool fw_write(const void *p, size_t n) { return esp_ota_write(s_ota, p, n) == ESP_OK; }
static bool fw_end(void) // esp_ota_end checks the signature
{
    esp_err_t e = esp_ota_end(s_ota);
    if (e == ESP_OK) e = esp_ota_set_boot_partition(s_slot);
    if (e != ESP_OK) ESP_LOGE(TAG, "firmware refused: %s", esp_err_to_name(e));
    return e == ESP_OK;
}
static void fw_abort(void) { esp_ota_abort(s_ota); }

// ---- The card and firmware task --------------------------------------------
static int s_owner = -1; // phone with a transfer under way
static void send_owner(const uint8_t *m, size_t n) { radio_send(s_owner, m, n); }
static void job_task(void *arg)
{
    static const link_io_t io = {CARD_DIR, card_ready, card_free, audio_uses, send_owner, fw_begin, fw_write, fw_end, fw_abort};
    static link_transfer_t t;
    static job_t j;
    bool holding = false;
    (void)arg;
    link_transfer_init(&t, &io);
    for (;;) {
        atomic_store(&s_free_mb, (unsigned)(card_free() >> 20));
        size_t n = xMessageBufferReceive(s_jobs, &j, sizeof j, portMAX_DELAY);
        if (n < 2) continue;
        n -= 2;
        for (;;) { // run through what is waiting before looking at the card again
            bool file = t.kind == MOVE_FILE, card_error = false;
            if (j.what == JOB_GONE) {
                if (j.phone == s_owner) { link_lost(&t); s_owner = -1; }
            } else if (j.what == JOB_BLOCK) {
                if (j.phone == s_owner) link_data(&t, j.m, n);
                card_error = file && t.kind == MOVE_NONE;
            } else {
                uint8_t reply[LINK_MESSAGE_MAX];
                size_t k;
                bool moving = j.m[0] != OP_LIST && j.m[0] != OP_DELETE;
                if (moving && s_owner >= 0 && s_owner != j.phone) {
                    memcpy(reply, (uint8_t[]){j.m[0] | 0x80, j.m[1], LINK_BUSY}, k = 3);
                } else {
                    if (moving) s_owner = j.phone;
                    k = link_transfer(&t, j.m, n, reply);
                    card_error = k >= 3 && reply[2] == LINK_CARD_ERROR;
                }
                if (t.kind == MOVE_NONE && moving && s_owner == j.phone) s_owner = -1;
                if (k) radio_send(j.phone, reply, k);
                if (j.m[0] == OP_FINISH && k >= 3 && reply[2] == LINK_OK) audio_arrived(t.number);
                if (j.m[0] == OP_FIRMWARE_FINISH && k >= 3 && reply[2] == LINK_OK) {
                    vTaskDelay(pdMS_TO_TICKS(1000)); // let the answer get out
                    atomic_store(&s_restart, true);
                }
            }
            // The card must not be unmounted under an open file
            if (t.kind == MOVE_FILE && !holding) holding = card_hold();
            if (t.kind != MOVE_FILE && holding) { card_release(!card_error); holding = false; }
            n = xMessageBufferReceive(s_jobs, &j, sizeof j, 0);
            if (n < 2) break;
            n -= 2;
        }
    }
}

static bool put(uint8_t what, int phone, const uint8_t *m, size_t n, TickType_t wait)
{
    static job_t j; // the radio calls from one task only
    if (n > sizeof j.m) return false;
    j.what = what;
    j.phone = (uint8_t)phone;
    memcpy(j.m, m, n);
    return xMessageBufferSend(s_jobs, &j, n + 2, wait) != 0;
}
void link_message(int phone, const uint8_t *m, size_t n)
{
    if (n < 2 || n > LINK_MESSAGE_MAX) return;
    bool taken;
    if (m[0] >= OP_LIST) taken = put(JOB_MESSAGE, phone, m, n, pdMS_TO_TICKS(50));
    else {
        quick_t q = {.phone = (int16_t)phone, .n = (uint8_t)n};
        memcpy(q.m, m, n);
        taken = xQueueSend(s_quick, &q, pdMS_TO_TICKS(50));
    }
    if (!taken) radio_send(phone, (uint8_t[]){m[0] | 0x80, m[1], LINK_BUSY}, 3);
}
// If there is no room the block is lost, and the phone is asked for it again.
void link_block(int phone, const uint8_t *m, size_t n) { put(JOB_BLOCK, phone, m, n, 0); }
void link_gone(int phone) { put(JOB_GONE, phone, NULL, 0, portMAX_DELAY); }

void link_init(void)
{
    s_quick = xQueueCreate(6, sizeof(quick_t));
    s_jobs = xMessageBufferCreate(BACKLOG);
    configASSERT(s_quick && s_jobs);
    xTaskCreatePinnedToCore(job_task, "transfers", 8192, NULL, 4, NULL, 1);
}

void link_tick(settings_t *s, const device_t *d, const outputs_t *o, time_t utc, link_effect_t *fx)
{
    static uint8_t last[LINK_MESSAGE_MAX];
    static size_t last_n;
    static int64_t at;
    quick_t q;
    memset(fx, 0, sizeof *fx);
    if (xQueueReceive(s_quick, &q, 0)) {
        uint8_t reply[LINK_MESSAGE_MAX];
        link_info_t info = {esp_app_get_description()->version, atomic_load(&s_free_mb)};
        size_t n = link_control(s, d, o, utc, &info, q.m, q.n, reply, fx);
        if (n) radio_send(q.phone, reply, n);
    }
    radio_pairing(o->pairing);
    int64_t now = esp_timer_get_time();
    if (now - at < 200000) return;
    at = now;
    uint8_t ev[LINK_MESSAGE_MAX];
    size_t n = link_state(s, d, o, utc, ev);
    memset(ev + 10, 0, 4); // the clock ticking is not a change
    if (n != last_n || memcmp(ev, last, n)) {
        memcpy(last, ev, last_n = n);
        link_state(s, d, o, utc, ev);
        radio_send(EVERY_PHONE, ev, n);
    }
}
bool link_restart_due(void) { return atomic_load(&s_restart); }

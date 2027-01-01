#include "card.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "hal.h"
#include "link.h"

static SemaphoreHandle_t s_lock;
static bool s_mounted, s_bad;
static int s_holders;
static int64_t s_retry;

void card_init(void) { s_lock = xSemaphoreCreateMutex(); }

static bool ready(void)
{
    if (s_mounted && !s_bad && !hal_card_there()) s_bad = true; // pulled out
    if (s_mounted && s_bad) {
        if (s_holders) return false;
        hal_card(false);
        s_mounted = false;
    }
    if (s_mounted) return true;
    if (esp_timer_get_time() < s_retry) return false;
    s_mounted = hal_card(true);
    s_bad = false;
    if (s_mounted) link_recover(&(link_io_t){.dir = CARD_DIR});
    else s_retry = esp_timer_get_time() + 1000000; // do not keep everyone waiting for an empty slot
    return s_mounted;
}
bool card_ready(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = ready();
    xSemaphoreGive(s_lock);
    return ok;
}
bool card_hold(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = ready();
    s_holders += ok;
    xSemaphoreGive(s_lock);
    return ok;
}
void card_release(bool good)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_holders--;
    s_bad |= !good;
    xSemaphoreGive(s_lock);
}
FILE *card_open(int recording)
{
    char path[32];
    if (!card_hold()) return NULL;
    snprintf(path, sizeof path, CARD_DIR "/%03d.AAC", recording);
    FILE *f = fopen(path, "rb");
    if (!f) card_release(true);
    return f;
}
void card_close(FILE *f, bool good) { fclose(f); card_release(good); }
uint64_t card_free(void)
{
    uint64_t total = 0, left = 0;
    return card_ready() && esp_vfs_fat_info("/sd", &total, &left) == ESP_OK ? left : 0;
}

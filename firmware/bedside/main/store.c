#include "store.h"
#include "esp_log.h"
#include "nvs_flash.h"
// NVS writes the new value before it drops the old one, so a power cut leaves
// one or the other, never a mix.
static const char *TAG = "store";

void store_init(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        e = nvs_flash_init();
    }
    ESP_ERROR_CHECK(e);
}

bool store_load(settings_t *s)
{
    nvs_handle_t h;
    size_t n = sizeof *s;
    bool ok = false;
    if (nvs_open("lowdrift", NVS_READONLY, &h) == ESP_OK) {
        ok = nvs_get_blob(h, "settings", s, &n) == ESP_OK && n == sizeof *s && settings_valid(s);
        nvs_close(h);
    }
    if (!ok) settings_defaults(s);
    return ok;
}

bool store_save(const settings_t *s)
{
    nvs_handle_t h;
    esp_err_t e = nvs_open("lowdrift", NVS_READWRITE, &h);
    if (e == ESP_OK) {
        e = nvs_set_blob(h, "settings", s, sizeof *s);
        if (e == ESP_OK) e = nvs_commit(h);
        nvs_close(h);
    }
    if (e != ESP_OK) ESP_LOGE(TAG, "settings not saved: %s", esp_err_to_name(e));
    return e == ESP_OK;
}

void store_erase(void)
{
    static const char *const space[] = {"lowdrift", "nimble_bond"}; // ours, and the Bluetooth stack's
    for (int i = 0; i < 2; i++) {
        nvs_handle_t h;
        if (nvs_open(space[i], NVS_READWRITE, &h) != ESP_OK) continue;
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
}

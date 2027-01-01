#include "audio.h"
#include "board.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "driver/ledc.h"
#include "driver/sdmmc_host.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal.h"
#include "soc/ledc_struct.h"
#include <stdatomic.h>
#include <string.h>

// Compiled for the board but not yet run on one: the simulator has none of
// these peripherals.
static const char *TAG = "board";
#define RTC_ADDR 0x32
#define AMP_ADDR 0x2c

static const int k_led[CH_COUNT] = {PIN_LED_R, PIN_LED_G, PIN_LED_B, PIN_LED_C, PIN_LED_W};
static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_rtc, s_amp;
static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;
static i2s_chan_handle_t s_i2s;
static atomic_int s_detents;
static atomic_bool s_amp_want;

static void out_pin(int pin, int level)
{
    gpio_set_level(pin, level);
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
    gpio_set_level(pin, level);
}

static void knob_poll(void *arg) // every 0.5 ms; far faster than a hand
{
    static knob_t k;
    (void)arg;
    int d = knob_update(&k, gpio_get_level(PIN_ENC_A), gpio_get_level(PIN_ENC_B));
    if (d) atomic_fetch_add(&s_detents, d);
}

static esp_err_t amp_write(uint8_t reg, uint8_t val) { return i2c_master_transmit(s_amp, (uint8_t[]){reg, val}, 2, 20); }

// Order from the TAS5805M datasheet: supplies up, PDN high, 5 ms, stable
// clocks, high-impedance state, 5 ms, play. Back to high impedance to stop.
static bool amp_start(void)
{
    gpio_set_level(PIN_AMP_PDN, 1);
    vTaskDelay(pdMS_TO_TICKS(10)); // clocks are already running
    esp_err_t e = amp_write(0x00, 0x00);
    e |= amp_write(0x7f, 0x00); // book 0, page 0
    e |= amp_write(0x03, 0x02); // high impedance, digital part on
    e |= amp_write(0x33, 0x00); // I2S, 16 bit
    e |= amp_write(0x54, 0x10); // -8 dB: full scale is 11.7 V, what the 11.9 V rail can give
    vTaskDelay(pdMS_TO_TICKS(10));
    e |= amp_write(0x03, 0x03); // play
    if (e) ESP_LOGE(TAG, "amplifier does not answer");
    return e == ESP_OK;
}
static void amp_stop(void)
{
    amp_write(0x03, 0x02);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(PIN_AMP_PDN, 0);
}

static void sound_task(void *arg)
{
    static int16_t mono[AUDIO_BLOCK], frame[AUDIO_BLOCK * 2];
    bool on = false;
    int64_t retry = 0;
    (void)arg;
    for (;;) {
        bool want = atomic_load(&s_amp_want);
        if (want && !on && esp_timer_get_time() >= retry) {
            on = amp_start();
            if (!on) {
                gpio_set_level(PIN_AMP_PDN, 0);
                retry = esp_timer_get_time() + 1000000;
            }
        } else if (!want && on) {
            amp_stop();
            on = false;
        }
        audio_render(mono);
        for (int i = 0; i < AUDIO_BLOCK; i++) {
            frame[2 * i] = mono[i]; // left drives channel A, the speaker
            frame[2 * i + 1] = 0;
        }
        size_t n;
        i2s_channel_write(s_i2s, frame, sizeof frame, &n, portMAX_DELAY);
    }
}

// The card is mounted when a recording is first wanted. After a failure it is
// switched off, so the next try starts afresh.
FILE *hal_recording(int number)
{
    static sdmmc_card_t *card;
    char path[32];
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!card) {
            gpio_set_level(PIN_SD_PWR_N, 0);
            vTaskDelay(pdMS_TO_TICKS(50));
            sdmmc_host_t host = SDMMC_HOST_DEFAULT();
            host.max_freq_khz = SDMMC_FREQ_DEFAULT; // 20 MHz is a thousand times what a recording needs
            sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
            slot.width = 4;
            slot.clk = PIN_SD_CLK; slot.cmd = PIN_SD_CMD;
            slot.d0 = PIN_SD_D0; slot.d1 = PIN_SD_D1; slot.d2 = PIN_SD_D2; slot.d3 = PIN_SD_D3;
            esp_vfs_fat_sdmmc_mount_config_t mc = {.max_files = 3};
            if (esp_vfs_fat_sdmmc_mount("/sd", &host, &slot, &mc, &card) != ESP_OK) {
                card = NULL;
                gpio_set_level(PIN_SD_PWR_N, 1);
                ESP_LOGE(TAG, "no memory card");
                return NULL;
            }
        }
        snprintf(path, sizeof path, "/sd/SOUNDS/%03d.AAC", number);
        FILE *f = fopen(path, "rb");
        if (f) return f;
        esp_vfs_fat_sdcard_unmount("/sd", card);
        card = NULL;
        gpio_set_level(PIN_SD_PWR_N, 1);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return NULL;
}

void hal_init(void)
{
    out_pin(PIN_BOOST_EN, 0);
    out_pin(PIN_AMP_PDN, 0);
    out_pin(PIN_SD_PWR_N, 1);

    gpio_config_t in = {.pin_bit_mask = 1ull << PIN_RESET_BTN | 1ull << PIN_ENC_A | 1ull << PIN_ENC_B | 1ull << PIN_ENC_SW |
                                        1ull << PIN_PWR_BTN | 1ull << PIN_AMP_FAULT_N,
                        .mode = GPIO_MODE_INPUT};
    ESP_ERROR_CHECK(gpio_config(&in)); // every line has its pull-up on the board

    ledc_timer_config_t tm = {.speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_12_BIT, .timer_num = LEDC_TIMER_0,
                              .freq_hz = 19500, .clk_cfg = LEDC_USE_APB_CLK}; // above hearing
    ESP_ERROR_CHECK(ledc_timer_config(&tm));
    for (int i = 0; i < CH_COUNT; i++) {
        ledc_channel_config_t ch = {.gpio_num = k_led[i], .speed_mode = LEDC_LOW_SPEED_MODE, .channel = i, .timer_sel = LEDC_TIMER_0};
        ESP_ERROR_CHECK(ledc_channel_config(&ch));
    }

    adc_oneshot_unit_init_cfg_t au = {.unit_id = ADC_UNIT_1};
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&au, &s_adc));
    adc_oneshot_chan_cfg_t ac = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12};
    for (int pin = PIN_CC1_SENSE; pin <= PIN_V5_SENSE; pin++) ESP_ERROR_CHECK(adc_oneshot_config_channel(s_adc, pin - 1, &ac));
    adc_cali_curve_fitting_config_t cc = {.unit_id = ADC_UNIT_1, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12};
    if (adc_cali_create_scheme_curve_fitting(&cc, &s_cali) != ESP_OK) s_cali = NULL;

    i2c_master_bus_config_t bc = {.i2c_port = I2C_NUM_0, .sda_io_num = PIN_I2C_SDA, .scl_io_num = PIN_I2C_SCL,
                                  .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7};
    ESP_ERROR_CHECK(i2c_new_master_bus(&bc, &s_bus));
    i2c_device_config_t dc = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = RTC_ADDR, .scl_speed_hz = 400000};
    ESP_ERROR_CHECK(i2c_master_bus_add_device(s_bus, &dc, &s_rtc));
    dc.device_address = AMP_ADDR;
    ESP_ERROR_CHECK(i2c_master_bus_add_device(s_bus, &dc, &s_amp));

    i2s_chan_config_t cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cfg.auto_clear = true;
    cfg.dma_desc_num = 8; // 85 ms of sound in hand: erasing flash stops all other code for about 50 ms
    cfg.dma_frame_num = AUDIO_BLOCK;
    ESP_ERROR_CHECK(i2s_new_channel(&cfg, &s_i2s, NULL));
    i2s_std_config_t sc = {.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(48000),
                           .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
                           .gpio_cfg = {.mclk = I2S_GPIO_UNUSED, .bclk = PIN_I2S_BCLK_R, .ws = PIN_I2S_LRCK, .dout = PIN_I2S_DOUT, .din = I2S_GPIO_UNUSED}};
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_i2s, &sc));
    ESP_ERROR_CHECK(i2s_channel_enable(s_i2s));

    esp_timer_handle_t kt;
    esp_timer_create_args_t ka = {.callback = knob_poll, .name = "knob"};
    ESP_ERROR_CHECK(esp_timer_create(&ka, &kt));
    ESP_ERROR_CHECK(esp_timer_start_periodic(kt, 500));
    audio_init();
    xTaskCreatePinnedToCore(sound_task, "sound", 4096, NULL, 15, NULL, 1);
}

void hal_controls(controls_t *c)
{
    c->power_down = !gpio_get_level(PIN_PWR_BTN);
    c->action_down = !gpio_get_level(PIN_ENC_SW);
    c->reset_down = !gpio_get_level(PIN_RESET_BTN);
    c->detents = atomic_exchange(&s_detents, 0);
}

static int millivolts(int pin)
{
    int raw = 0, mv = 0;
    adc_oneshot_read(s_adc, pin - 1, &raw); // ADC1 channel n is GPIO n + 1
    if (!s_cali || adc_cali_raw_to_voltage(s_cali, raw, &mv) != ESP_OK) mv = raw * 3100 / 4095;
    return mv;
}
void hal_volts(hal_volts_t *v)
{
    v->cc1_mv = millivolts(PIN_CC1_SENSE);
    v->cc2_mv = millivolts(PIN_CC2_SENSE);
    v->rail_mv = 2 * millivolts(PIN_V5_SENSE);
}

void hal_boost(bool on) { gpio_set_level(PIN_BOOST_EN, on); }
void hal_amp(bool on) { atomic_store(&s_amp_want, on); }
void hal_sound(float v, int sound, bool alarm, sound_controls_t c) { audio_set(v, sound, alarm, c); }

void hal_light(const uint32_t duty[CH_COUNT])
{
    // The driver only takes whole counts. The register has four more bits that
    // the hardware spreads over 16 periods, which the low end of a fade needs.
    for (int i = 0; i < CH_COUNT; i++) {
        LEDC.channel_group[0].channel[i].duty.duty = duty[i];
        LEDC.channel_group[0].channel[i].conf0.sig_out_en = 1;
        LEDC.channel_group[0].channel[i].conf1.duty_start = 1;
        LEDC.channel_group[0].channel[i].conf0.low_speed_update = 1;
    }
}

bool hal_clock_read(time_t *utc)
{
    uint8_t r[7], reg = 0x00, flag_reg = 0x0e, flag; // 0x00 to 0x06: seconds to year
    if (i2c_master_transmit_receive(s_rtc, &flag_reg, 1, &flag, 1, 20) != ESP_OK) return false;
    if (flag & 0x02) return false; // V2F: the cell ran out, the time is lost
    if (i2c_master_transmit_receive(s_rtc, &reg, 1, r, 7, 20) != ESP_OK) return false;
    return rtc_decode(r, utc);
}
void hal_clock_set(time_t utc)
{
    uint8_t b[8] = {0x00};
    rtc_encode(utc, b + 1);
    esp_err_t e = i2c_master_transmit(s_rtc, (uint8_t[]){0x0f, 0x01}, 2, 20); // stop the count while writing
    e |= i2c_master_transmit(s_rtc, b, 8, 20);
    e |= i2c_master_transmit(s_rtc, (uint8_t[]){0x0e, 0x00}, 2, 20); // clear the lost-power flags
    e |= i2c_master_transmit(s_rtc, (uint8_t[]){0x0f, 0x00}, 2, 20);
    if (e) ESP_LOGE(TAG, "clock not set");
}
bool hal_console_word(const char *line) { (void)line; return false; }

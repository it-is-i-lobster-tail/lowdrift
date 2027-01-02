#include "audio.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "card.h"
#include "hal.h"
#include <math.h>
#include <stdatomic.h>
#include <string.h>

// The card can keep a read waiting, so recordings are read and decoded in a
// task of their own, half a second ahead of the sound task.
#define AHEAD_BYTES (48 * 1024)
#define LOW (4 * AUDIO_BLOCK * 2)
#define FILE_TIMEOUT_US 2000000

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static struct { float volume; int sound; bool alarm; sound_controls_t c; } s_want;
static renderer_t *s_engine;
static mixer_t s_mix;
static StreamBufferHandle_t s_ahead;
static player_t *s_player;
static audio_status_t s_status = {.source = "none", .level_db = -99};

// ---- Recordings ------------------------------------------------------------
enum { FILE_IDLE, FILE_OPENING, FILE_PLAYING, FILE_FAILED };
static atomic_int s_arrived = -1; // a recording that was just sent from the phone
static atomic_int s_file_open = -1, s_file_want = -1, s_file_state = FILE_IDLE; // the sound task asks, the file task answers

static size_t file_read(void *f, uint32_t at, void *to, size_t n)
{
    return fseek(f, (long)at, SEEK_SET) ? 0 : hal_card_read(to, n, f);
}
static void file_task(void *arg)
{
    static int16_t pcm[AAC_FRAME];
    (void)arg;
    for (int have = -1;;) {
        int want = atomic_load(&s_file_want);
        if (want == have) { ulTaskNotifyTake(pdTRUE, portMAX_DELAY); continue; }
        have = want;
        if (want < 0) { atomic_store(&s_file_state, FILE_IDLE); continue; }
        atomic_store(&s_file_open, want);
        FILE *f = card_open(want);
        long size = f && !fseek(f, 0, SEEK_END) ? ftell(f) : 0;
        bool ok = size > 0 && player_open(s_player, file_read, f, (uint32_t)size);
        while (ok && atomic_load(&s_file_want) == want && (ok = player_next(s_player, pcm))) {
            for (size_t done = 0; done < sizeof pcm && atomic_load(&s_file_want) == want;)
                done += xStreamBufferSend(s_ahead, (uint8_t *)pcm + done, sizeof pcm - done, pdMS_TO_TICKS(50));
            atomic_store(&s_file_state, FILE_PLAYING);
            s_status.loops = (int)s_player->loops;
        }
        if (f) card_close(f, size > 0 && (ok || s_player->bad_run < 1)); // a bad file is not a bad card
        atomic_store(&s_file_open, -1);
        if (!ok) atomic_store(&s_file_state, FILE_FAILED);
    }
}
static TaskHandle_t s_file_task;
static void file_ask(int number)
{
    if (atomic_load(&s_file_want) == number) return;
    if (number >= 0) atomic_store(&s_file_state, FILE_OPENING);
    atomic_store(&s_file_want, number);
    xTaskNotifyGive(s_file_task);
}
// One block of the recording. Runs down softly if the card stops answering.
static void file_block(int16_t *out)
{
    static float gain;
    size_t left = xStreamBufferBytesAvailable(s_ahead), got = xStreamBufferReceive(s_ahead, out, AUDIO_BLOCK * 2, 0) / 2;
    if (got < AUDIO_BLOCK) {
        memset(out + got, 0, (AUDIO_BLOCK - got) * 2);
        if (gain > 0) s_status.gaps++;
    }
    float to = left < LOW ? fmaxf(gain - 0.34f, 0) : fminf(gain + 0.1f, 1), step = (to - gain) / AUDIO_BLOCK;
    for (int i = 0; i < AUDIO_BLOCK; i++) out[i] = (int16_t)((float)out[i] * (gain += step));
    gain = to;
}

// ---- The sound task's side -------------------------------------------------
void audio_init(void)
{
    s_engine = heap_caps_malloc(renderer_size(), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s_player = heap_caps_malloc(sizeof *s_player, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s_ahead = xStreamBufferCreate(AHEAD_BYTES, 1);
    configASSERT(s_engine && s_player && s_ahead);
    renderer_init(s_engine, (uint64_t)esp_random() << 32 | esp_random());
    xTaskCreatePinnedToCore(file_task, "recordings", 8192, NULL, 5, &s_file_task, 1);
}
void audio_set(float volume, int sound, bool alarm, sound_controls_t c)
{
    taskENTER_CRITICAL(&s_lock);
    s_want.volume = volume;
    s_want.sound = sound;
    s_want.alarm = alarm;
    s_want.c = c;
    taskEXIT_CRITICAL(&s_lock);
}
audio_status_t audio_status(void) { return s_status; }
void audio_arrived(int recording) { atomic_store(&s_arrived, recording); }
bool audio_uses(int recording) { return atomic_load(&s_file_open) == recording; }

void audio_render(int16_t out[AUDIO_BLOCK])
{
    static int16_t file[AUDIO_BLOCK];
    static int64_t asked;
    static play_t what; // what is playing, which lags behind what is wanted while a file opens
    static int sound = -1, broken = -1, loaded = -1;
    static sound_controls_t controls;
    int64_t t0 = esp_timer_get_time();
    taskENTER_CRITICAL(&s_lock);
    float volume = s_want.volume;
    int id = s_want.sound;
    bool alarm = s_want.alarm;
    sound_controls_t c = s_want.c;
    taskEXIT_CRITICAL(&s_lock);

    bool silent = volume <= 0 && mixer_quiet(&s_mix, what);
    int arrived = atomic_exchange(&s_arrived, -1);
    if (arrived >= 0 && arrived == broken) broken = loaded = -1;
    if (silent) { broken = -1; sound = -1; } // turning it on again tries the card again
    if (volume > 0 && id >= SOUND_FILE && id != SOUND_TONE) {
        int number = id - SOUND_FILE;
        if (loaded != number && number != broken && mixer_quiet(&s_mix, PLAY_FILE)) {
            file_ask(-1);
            if (atomic_load(&s_file_state) == FILE_IDLE) { // the file task has let go of the buffer
                xStreamBufferReset(s_ahead);
                file_ask(number);
                loaded = number;
                asked = t0;
            }
        }
        int state = atomic_load(&s_file_state);
        size_t ready = xStreamBufferBytesAvailable(s_ahead);
        if (loaded == number && state == FILE_PLAYING && ready >= AHEAD_BYTES / 2) { what = PLAY_FILE; sound = id; asked = t0; }
        else if (loaded == number && (state == FILE_FAILED || t0 - asked > FILE_TIMEOUT_US)) broken = number;
        if (number == broken) { // ALM-5: an alarm is never lost to a bad card
            what = alarm ? PLAY_CHIME : PLAY_ENGINE;
            sound = SOUND_BASEMENT_AC;
            controls = k_sound_defaults[sound];
        } else if (sound < 0) volume = 0; // still opening, nothing else playing
        else if (what == PLAY_FILE && sound != id) volume = 0; // fade one recording out before the next
    } else if (volume > 0) {
        what = id == SOUND_TONE ? PLAY_CHIME : PLAY_ENGINE;
        sound = id == SOUND_TONE ? 0 : id;
        controls = c;
    }
    if (loaded >= 0 && mixer_quiet(&s_mix, PLAY_FILE) && (silent || (what != PLAY_FILE && (id < SOUND_FILE || id == SOUND_TONE)))) {
        file_ask(-1);
        loaded = -1;
    }
    bool use_file = loaded >= 0 && (what == PLAY_FILE || !mixer_quiet(&s_mix, PLAY_FILE));
    if (use_file) file_block(file);
    mixer_render(&s_mix, s_engine, out, use_file ? file : NULL, AUDIO_BLOCK, volume, what, sound < 0 || sound >= SOUND_COUNT ? 0 : sound, controls);

    static float energy;
    float e = 0;
    for (int i = 0; i < AUDIO_BLOCK; i++) e += (float)out[i] * (float)out[i];
    energy += (e / AUDIO_BLOCK - energy) * 0.1f;
    s_status.level_db = 10 * log10f(energy / (32768.0f * 32768.0f) + 1e-10f);
    s_status.source = volume <= 0 ? "none" : what == PLAY_FILE ? "file" : what == PLAY_CHIME ? "tone" : "engine";
    int us = (int)(esp_timer_get_time() - t0);
    if (us > s_status.worst_us) s_status.worst_us = us;
}

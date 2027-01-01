// Simulator only: counts the instructions the sound code needs, and prints
// samples to compare with the same code on a PC. See sim/bench.py.
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_task_wdt.h"
#include "sound.h"
#include <stdio.h>
#include <stdlib.h>

extern const uint8_t rain_start[] asm("_binary_rain_aac_start"), rain_end[] asm("_binary_rain_aac_end");
static float s_out[1024];
static uint32_t time_engine(renderer_t *r, int blocks)
{
    uint32_t t = 0;
    for (int i = 0; i < blocks; i++) {
        uint32_t a = esp_cpu_get_cycle_count();
        renderer_render(r, s_out, 1024);
        t += esp_cpu_get_cycle_count() - a;
        esp_task_wdt_reset();
    }
    return t / (uint32_t)blocks;
}
void bench(void)
{
    uint32_t a = esp_cpu_get_cycle_count();
    __asm__ volatile(".rept 10000\n nop.n\n .endr");
    printf("BENCH ruler %lu\n", (unsigned long)(esp_cpu_get_cycle_count() - a)); // 10000 instructions
    renderer_t *r = heap_caps_malloc(renderer_size(), MALLOC_CAP_INTERNAL);
    for (int s = 0; s < SOUND_COUNT; s++) {
        renderer_init(r, 0x10D21F7);
        a = esp_cpu_get_cycle_count();
        renderer_set(r, s, k_sound_defaults[s]);
        uint32_t set = esp_cpu_get_cycle_count() - a;
        renderer_restart(r);
        uint32_t t = time_engine(r, 24);
        printf("BENCH sound%d block %lu set %lu\nPCM %d", s, (unsigned long)t, (unsigned long)set, s);
        for (int i = 0; i < 32; i++) printf(" %.7e", s_out[i * 32]);
        printf("\n");
    }
    renderer_init(r, 1); // the most work there is: blending two sounds that both hum
    renderer_set(r, SOUND_TOWER_FAN, k_sound_defaults[SOUND_TOWER_FAN]);
    renderer_restart(r);
    time_engine(r, 4);
    renderer_set(r, SOUND_BOX_FAN, k_sound_defaults[SOUND_BOX_FAN]);
    printf("BENCH crossfade block %lu\n", (unsigned long)time_engine(r, 24));
    free(r);
    aac_t *d = heap_caps_malloc(sizeof *d, MALLOC_CAP_INTERNAL);
    aac_work_t *w = heap_caps_malloc(sizeof *w, MALLOC_CAP_INTERNAL);
    aac_init();
    aac_reset(d);
    const uint8_t *p = rain_start;
    uint32_t t = 0, worst = 0;
    for (int i = 0; i < 48; i++) {
        int n = aac_frame_length(p);
        a = esp_cpu_get_cycle_count();
        aac_decode(d, w, p, (size_t)n, s_out);
        a = esp_cpu_get_cycle_count() - a;
        t += a;
        if (a > worst) worst = a;
        p += n;
        esp_task_wdt_reset();
    }
    printf("BENCH aac block %lu worst %lu\nPCM 10", (unsigned long)(t / 48), (unsigned long)worst);
    for (int i = 0; i < 32; i++) printf(" %.7e", s_out[i * 32]);
    printf("\nBENCH done\n");
    free(d);
    free(w);
}

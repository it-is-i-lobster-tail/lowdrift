// Host tests for components/sound. Run with: make -C test
#include "sound.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int fails, checks;
#define CHECK(x) do { checks++; if (!(x)) { fails++; printf("FAIL %s:%d  %s\n", __func__, __LINE__, #x); } } while (0)
static float db(double power) { return (float)(10 * log10(power + 1e-20)); }

// Loudness and spectrum of the app's own renders, from compare/fingerprint.py
static const float k_app[SOUND_COUNT][8] = {
#include "app_fingerprint.inc"
};
static void test_matches_app(renderer_t *r)
{
    static float b[1024];
    static const float hz[7] = {60, 120, 250, 500, 1000, 2000, 4000};
    float worst = 0;
    for (int s = 0; s < SOUND_COUNT; s++) {
        renderer_init(r, 0x10D21F7); renderer_set(r, s, k_sound_defaults[s]); renderer_restart(r);
        double e[8] = {0}; float st[7][4] = {{0}};
        for (int i = 0; i < 562; i++) { // 12 s, the first 2 left out
            renderer_render(r, b, 1024);
            for (int k = 0; k < 1024; k++) {
                if (i >= 94) e[7] += b[k] * b[k];
                for (int f = 0; f < 7; f++) { // octave-wide band-passes, RBJ cookbook
                    float w = 6.2831853f * hz[f] / 48000, al = sinf(w) / 2.8f, a0 = 1 + al;
                    float y = (al * (b[k] - st[f][1]) + 2 * cosf(w) * st[f][2] - (1 - al) * st[f][3]) / a0;
                    st[f][1] = st[f][0]; st[f][0] = b[k]; st[f][3] = st[f][2]; st[f][2] = y;
                    if (i >= 94) e[f] += y * y;
                }
            }
        }
        for (int f = 0; f < 8; f++) worst = fmaxf(worst, fabsf(db(e[f] / (468 * 1024)) - k_app[s][f]));
    }
    printf("  ten sounds against the app: worst level error in any band %.4f dB\n", worst);
    CHECK(worst < 0.01f);
}

static void test_changes(renderer_t *r) // nothing a user does may click or go wild
{
    static float b[512]; unsigned seed = 5; float last = 0, jump = 0, peak = 0; int nan = 0;
    renderer_init(r, 1); renderer_set(r, 2, k_sound_defaults[2]); renderer_restart(r);
    for (int i = 0; i < 6000; i++) {
        if (rand_r(&seed) % 40 == 0) {
            sound_controls_t c = {(uint8_t)(rand_r(&seed) % 101), (uint8_t)(rand_r(&seed) % 101), (uint8_t)(rand_r(&seed) % 101), (uint8_t)(rand_r(&seed) % 101), (uint8_t)(rand_r(&seed) % 101)};
            renderer_set(r, rand_r(&seed) % SOUND_COUNT, c);
        }
        renderer_render(r, b, 512);
        for (int k = 0; k < 512; k++) { nan += !isfinite(b[k]); jump = fmaxf(jump, fabsf(b[k] - last)); peak = fmaxf(peak, fabsf(b[k])); last = b[k]; }
    }
    CHECK(!nan && peak < 0.97f && jump < 0.1f);
}

// ---- recordings ------------------------------------------------------------
typedef struct { uint8_t *p; uint32_t n; int broken; } mem_t;
static size_t mem_read(void *f, uint32_t at, void *to, size_t n)
{
    mem_t *m = f;
    if (m->broken || at >= m->n) return 0;
    if (n > m->n - at) n = m->n - at;
    memcpy(to, m->p + at, n);
    return n;
}
static mem_t load(const char *name)
{
    FILE *f = fopen(name, "rb"); mem_t m = {0};
    if (!f) { printf("no %s\n", name); exit(1); }
    fseek(f, 0, SEEK_END); m.n = (uint32_t)ftell(f); rewind(f);
    m.p = malloc(m.n); if (fread(m.p, 1, m.n, f) != m.n) exit(1);
    fclose(f); return m;
}
static mem_t copy(const mem_t *m, uint32_t n) { mem_t c = {malloc(n ? n : 1), n, 0}; memcpy(c.p, m->p, n < m->n ? n : m->n); return c; }

static void test_decoder(void) // against samples from a reference decoder
{
    static const char *const name[] = {"mixed_fdk", "sweep_fdk", "clicks_ffmpeg", "chord_faac"};
    static aac_t a; static aac_work_t w; static float y[1024];
    for (int i = 0; i < 4; i++) {
        char path[60]; snprintf(path, sizeof path, "audio/%s.aac", name[i]); mem_t m = load(path);
        snprintf(path, sizeof path, "audio/%s.s16", name[i]); mem_t ref = load(path);
        aac_init(); aac_reset(&a); int bad = 0; float worst = 0; uint32_t k = 0;
        for (uint32_t at = 0; at < m.n;) {
            int n = aac_frame_length(m.p + at); if (!n) { bad++; break; }
            bad += !aac_decode(&a, &w, m.p + at, (size_t)n, y); at += (uint32_t)n;
            for (int j = 0; j < 1024 && 2 * k + 1 < ref.n; j++, k++)
                if (k >= 1024) worst = fmaxf(worst, fabsf(fmaxf(-32768, fminf(32767, y[j] * 32768)) - (int16_t)(ref.p[2 * k] | ref.p[2 * k + 1] << 8)));
        }
        CHECK(!bad && k > 40000 && worst < 1.01f); // within rounding to 16 bits
        free(m.p); free(ref.p);
    }
}

static void test_loops(void) // AUD-3
{
    static player_t p; static int16_t b[1024]; mem_t m = load("../sim/rain.aac");
    CHECK(player_open(&p, mem_read, &m, m.n) && p.blend > 40);
    double low = 0, high = -99; int n = 0, last = 0, jump = 0, inside = 0; double e = 0;
    while (p.loops < 20 && player_next(&p, b)) {
        for (int i = 0; i < 1024; i++) {
            if (n > 4) { e += (double)b[i] * b[i]; int d = abs(b[i] - last); if (p.step) jump = d > jump ? d : jump; else inside = d > inside ? d : inside; }
            last = b[i];
        }
        if (++n > 5 && n % 10 == 0) { double l = db(e / 10240 / 32768 / 32768); if (n > 20) { low = fmin(low, l); high = fmax(high, l); } e = 0; }
    }
    CHECK(p.loops == 20 && p.errors == 0);
    printf("  20 loops: level stays within %.2f dB, biggest step %d in a blend and %d elsewhere\n", high - low, jump, inside);
    CHECK(high - low < 3 && jump <= inside * 1.1);
    free(m.p);
}

static void test_damage(void)
{
    static player_t p; static int16_t b[1024]; unsigned seed = 11; mem_t good = load("../sim/rain.aac");
    for (int i = 1; i < 40; i++) { mem_t c = copy(&good, good.n - (uint32_t)i); CHECK(!player_open(&p, mem_read, &c, c.n)); free(c.p); } // cut short
    for (uint32_t n = 0; n < 400; n += 7) { mem_t c = copy(&good, n); CHECK(!player_open(&p, mem_read, &c, c.n)); free(c.p); }
    mem_t wav = copy(&good, 5000); memcpy(wav.p, "RIFF", 4); CHECK(!player_open(&p, mem_read, &wav, wav.n)); free(wav.p);
    int opened = 0;
    for (int round = 0; round < 400; round++) { // random damage: never a crash, and the sound goes on
        mem_t c = copy(&good, good.n);
        for (int k = rand_r(&seed) % 60; k >= 0; k--) c.p[rand_r(&seed) % c.n] = (uint8_t)rand_r(&seed);
        if (player_open(&p, mem_read, &c, c.n)) { opened++; for (int i = 0; i < 320; i++) if (!player_next(&p, b)) break; }
        free(c.p);
    }
    CHECK(opened > 50);
    for (int round = 0; round < 3000; round++) { // whole frames of nonsense
        static aac_t a; static aac_work_t w; static float y[1024]; int n = 20 + rand_r(&seed) % 700; uint8_t *f = malloc((size_t)n); // exact size, so reading past it is caught
        for (int i = 0; i < n; i++) f[i] = (uint8_t)rand_r(&seed);
        memcpy(f, (uint8_t[]){0xff, 0xf1, 0x4c, (uint8_t)(0x40 | n >> 11), (uint8_t)(n >> 3), (uint8_t)(n << 5 | 0x1f), 0xfc}, 7);
        if (round % 2) f[7] = 0;
        aac_init(); aac_decode(&a, &w, f, (size_t)n, y); free(f);
    }
    CHECK(player_open(&p, mem_read, &good, good.n)); for (int i = 0; i < 20; i++) player_next(&p, b);
    good.broken = 1; int k = 0; while (k < 200 && player_next(&p, b)) k++; CHECK(k < 100); // card pulled out: reported within 2 s
    free(good.p);
}

// ---- mixer -----------------------------------------------------------------
static void test_mixer(renderer_t *r)
{
    static int16_t b[512], file[512]; mixer_t m = {0}; unsigned seed = 9; int last = 0, jump = 0, peak = 0, sound = 2;
    play_t what = PLAY_ENGINE; float vol = 0; float phase = 0;
    renderer_init(r, 3);
    for (int i = 0; i < 20000; i++) {
        if (rand_r(&seed) % 60 == 0) what = (play_t)(rand_r(&seed) % 3);
        if (rand_r(&seed) % 90 == 0) sound = rand_r(&seed) % SOUND_COUNT;
        if (rand_r(&seed) % 50 == 0) vol = rand_r(&seed) % 3 ? (float)(rand_r(&seed) % 61) / 100 : 0;
        for (int k = 0; k < 512; k++) { file[k] = (int16_t)(8000 * sinf(phase)); phase += 0.03f; if (phase > 6.2831853f) phase -= 6.2831853f; }
        mixer_render(&m, r, b, file, 512, vol, what, sound, k_sound_defaults[sound]);
        for (int k = 0; k < 512; k++) { jump = abs(b[k] - last) > jump ? abs(b[k] - last) : jump; peak = abs(b[k]) > peak ? abs(b[k]) : peak; last = b[k]; }
    }
    CHECK(jump < 2500 && peak < 30000);
    memset(&m, 0, sizeof m); peak = 0; jump = 0; last = 0;
    for (int i = 0; i < 1500; i++) { // the alarm tone alone
        mixer_render(&m, r, b, NULL, 512, i < 1200 ? 1 : 0, PLAY_CHIME, 0, k_sound_defaults[0]);
        for (int k = 0; k < 512; k++) { jump = abs(b[k] - last) > jump ? abs(b[k] - last) : jump; peak = abs(b[k]) > peak ? abs(b[k]) : peak; last = b[k]; }
    }
    CHECK(peak > 8000 && peak < 32767 && jump < 2500 && last == 0 && mixer_quiet(&m, PLAY_CHIME));
    CHECK(mixer_gain(0) == 0 && fabsf(20 * log10f(mixer_gain(0.6f)) + 6.66f) < 0.1f);
}

int main(void)
{
    renderer_t *r = malloc(renderer_size());
    test_matches_app(r); test_changes(r); test_decoder(); test_loops(); test_damage(); test_mixer(r);
    free(r);
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}

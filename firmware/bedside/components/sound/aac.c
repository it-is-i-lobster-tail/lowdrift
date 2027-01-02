#include "aac.h"
#include <math.h>
#include <string.h>
#include "aac_tables.inc"

enum { LONG, START, SHORT, STOP };
enum { BANDS_LONG = 49, BANDS_SHORT = 14, TNS_BANDS_LONG = 40, TNS_BANDS_SHORT = 14, BOOK_NOISE = 13 };

static float s_sine[2][1024], s_kbd[2][1024]; // [0] long, [1] short (128 used)
static float s_pow43[256], s_fft[512][2], s_twist[2][512][2];

static void kbd(float *w, int n, double alpha)
{
    double sum = 0, total = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i <= n; i++) {
            double x = 2.0 * i / n - 1, t = M_PI * alpha * sqrt(1 - x * x), term = 1, bessel = 1;
            for (int k = 1; k < 50; k++) { term *= t / (2 * k) * (t / (2 * k)); bessel += term; }
            if (!pass) total += bessel;
            else if ((sum += bessel, i < n)) w[i] = (float)sqrt(sum / total);
        }
    }
}
void aac_init(void)
{
    if (s_pow43[1] == 1) return;
    for (int s = 0; s < 2; s++) {
        int n = s ? 128 : 1024;
        for (int i = 0; i < n; i++) s_sine[s][i] = sinf((float)M_PI / (2 * n) * (i + 0.5f));
        kbd(s_kbd[s], n, s ? 6 : 4);
        for (int k = 0; k < n / 2; k++) {
            double a = 2 * M_PI * (k + 0.125) / (2 * n), scale = sqrt(1.0 / n); // applied twice
            s_twist[s][k][0] = (float)(scale * cos(a));
            s_twist[s][k][1] = (float)(scale * sin(a));
        }
    }
    for (int i = 0; i < 256; i++) {
        s_fft[i][0] = (float)cos(2 * M_PI * i / 512);
        s_fft[i][1] = (float)sin(2 * M_PI * i / 512);
    }
    for (int i = 0; i < 256; i++) s_pow43[i] = (float)pow(i, 4.0 / 3);
}
void aac_reset(aac_t *a) { memset(a, 0, sizeof *a); a->noise = 1; }

// ---- Bits. Reading past the end gives zeros and sets `bad`. -----------------
typedef struct { const uint8_t *p; uint32_t pos, end; bool bad; } bits_t;
static uint32_t get(bits_t *b, int n)
{
    uint32_t v = 0;
    if (b->pos + (uint32_t)n > b->end) { b->bad = true; b->pos = b->end; return 0; }
    for (; n > 0; n--, b->pos++) v = v << 1 | (b->p[b->pos >> 3] >> (7 - (b->pos & 7)) & 1);
    return v;
}
static int huff(bits_t *b, int book)
{
    int i = k_root[book];
    do i = k_tree[i][get(b, 1)]; while (i > 0 && !b->bad);
    return b->bad ? 0 : -i;
}

int aac_frame_length(const uint8_t *h)
{
    // sync, MPEG version either way, layer 0, LC, 48 kHz, one channel, one block
    if (h[0] != 0xff || (h[1] & 0xf6) != 0xf0 || (h[2] & 0xfd) != 0x4c || (h[3] & 0xc0) != 0x40 || (h[6] & 3)) return 0;
    int n = (h[3] & 3) << 11 | h[4] << 3 | h[5] >> 5;
    return n > (h[1] & 1 ? 7 : 9) && n <= AAC_MAX_BYTES ? n : 0;
}

// ---- One channel of one frame ----------------------------------------------
typedef struct {
    int seq, shape, max_band, groups, group_len[8], windows, bands;
    const uint16_t *edge;
    uint8_t book[8][51];
    int16_t sf[8][51];
    struct { uint8_t n; struct { uint8_t len, order, down; float a[13]; } f[3]; } tns[8];
} ics_t;

static bool read_sections(bits_t *b, ics_t *s)
{
    int bits = s->seq == SHORT ? 3 : 5, esc = (1 << bits) - 1;
    for (int g = 0; g < s->groups; g++)
        for (int band = 0; band < s->max_band;) {
            int book = (int)get(b, 4), len = 0, more;
            do { more = (int)get(b, bits); len += more; } while (more == esc && !b->bad);
            if (b->bad || band + len > s->max_band || book == 12 || book > BOOK_NOISE) return false;
            while (len--) s->book[g][band++] = (uint8_t)book;
        }
    return true;
}
static bool read_scales(bits_t *b, ics_t *s, int gain)
{
    int noise = gain - 90;
    bool first = true;
    for (int g = 0; g < s->groups; g++)
        for (int i = 0; i < s->max_band; i++) {
            if (s->book[g][i] == BOOK_NOISE) {
                noise += first ? (int)get(b, 9) - 256 : huff(b, 0) - 60;
                first = false;
                if (noise < -400 || noise > 200) return false;
                s->sf[g][i] = (int16_t)noise;
            } else if (s->book[g][i]) {
                gain += huff(b, 0) - 60;
                if (gain < 0 || gain > 255) return false;
                s->sf[g][i] = (int16_t)gain;
            }
        }
    return !b->bad;
}
static bool read_tns(bits_t *b, ics_t *s)
{
    bool sh = s->seq == SHORT;
    for (int w = 0; w < s->windows; w++) {
        int n = (int)get(b, sh ? 1 : 2), res = n ? (int)get(b, 1) + 3 : 0;
        s->tns[w].n = (uint8_t)n;
        for (int f = 0; f < n; f++) {
            int len = (int)get(b, sh ? 4 : 6), order = (int)get(b, sh ? 3 : 5);
            if (order > (sh ? 7 : 12)) return false;
            s->tns[w].f[f].len = (uint8_t)len;
            s->tns[w].f[f].order = (uint8_t)order;
            if (!order) continue;
            s->tns[w].f[f].down = (uint8_t)get(b, 1);
            int bits = res - (int)get(b, 1);
            float *a = s->tns[w].f[f].a, t[13];
            a[0] = 1;
            for (int m = 1; m <= order; m++) {
                int c = (int)get(b, bits);
                if (c >> (bits - 1)) c -= 1 << bits;
                float k = sinf((float)c * (float)M_PI / (float)((1 << res) + (c >= 0 ? -1 : 1)));
                for (int i = 1; i < m; i++) t[i] = a[i] + k * a[m - i];
                for (int i = 1; i < m; i++) a[i] = t[i];
                a[m] = k;
            }
        }
    }
    return !b->bad;
}
static bool read_tuple(bits_t *b, int book, int16_t *q)
{
    static const uint8_t base[12] = {0, 3, 3, 3, 3, 9, 9, 8, 8, 13, 13, 17};
    bool sign = book <= 2 || book == 5 || book == 6;
    int n = book <= 4 ? 4 : 2, m = base[book], v = huff(b, book);
    for (int i = n - 1; i >= 0; i--) { q[i] = (int16_t)(v % m - (sign ? m / 2 : 0)); v /= m; }
    if (sign) return !b->bad;
    bool neg[4] = {0};
    for (int i = 0; i < n; i++) if (q[i]) neg[i] = get(b, 1);
    for (int i = 0; i < n; i++) {
        if (book == 11 && q[i] == 16) {
            int e = 4;
            while (get(b, 1)) if (++e > 12) return false;
            q[i] = (int16_t)((1 << e) + (int)get(b, e));
        }
        if (neg[i]) q[i] = (int16_t)-q[i];
    }
    return !b->bad;
}

static bool read_spectrum(aac_t *a, bits_t *b, ics_t *s, aac_work_t *w, const uint8_t pulse[9])
{
    memset(w->q, 0, sizeof w->q);
    for (int g = 0, win = 0; g < s->groups; win += s->group_len[g++])
        for (int i = 0; i < s->max_band; i++) {
            int book = s->book[g][i];
            if (!book || book == BOOK_NOISE) continue;
            for (int k = 0; k < s->group_len[g]; k++)
                for (int j = s->edge[i]; j < s->edge[i + 1]; j += book <= 4 ? 4 : 2)
                    if (!read_tuple(b, book, &w->q[128 * (win + k) + j])) return false;
        }
    if (pulse[0]) {
        int k = s->edge[pulse[0] - 1];
        for (int i = 0; i < 4 && pulse[2 * i + 2]; i++) {
            k += pulse[2 * i + 1];
            if (k >= 1024) return false;
            w->q[k] = (int16_t)(w->q[k] + (w->q[k] > 0 ? pulse[2 * i + 2] : -pulse[2 * i + 2]));
        }
    }
    memset(w->coef, 0, sizeof w->coef);
    for (int g = 0, win = 0; g < s->groups; win += s->group_len[g++])
        for (int i = 0; i < s->max_band; i++) {
            int book = s->book[g][i];
            for (int k = 0; book && k < s->group_len[g]; k++) {
                float *c = &w->coef[128 * (win + k)], energy = 0;
                const int16_t *q = &w->q[128 * (win + k)];
                if (book == BOOK_NOISE) {
                    for (int j = s->edge[i]; j < s->edge[i + 1]; j++) {
                        a->noise = a->noise * 1664525 + 1013904223;
                        c[j] = (float)((int32_t)a->noise >> 8);
                        energy += c[j] * c[j];
                    }
                    float scale = exp2f(0.25f * s->sf[g][i]) / sqrtf(energy + 1e-9f);
                    for (int j = s->edge[i]; j < s->edge[i + 1]; j++) c[j] *= scale;
                    continue;
                }
                float scale = exp2f(0.25f * (s->sf[g][i] - 100));
                for (int j = s->edge[i]; j < s->edge[i + 1]; j++) {
                    int v = q[j] < 0 ? -q[j] : q[j];
                    float m = (v < 256 ? s_pow43[v] : (float)v * cbrtf((float)v)) * scale;
                    c[j] = q[j] < 0 ? -m : m;
                }
            }
        }
    return true;
}

static void apply_tns(const ics_t *s, float *coef)
{
    int limit = s->seq == SHORT ? TNS_BANDS_SHORT : TNS_BANDS_LONG;
    if (limit > s->max_band) limit = s->max_band;
    for (int w = 0; w < s->windows; w++, coef += 128)
        for (int f = 0, top = s->bands; f < s->tns[w].n; f++) {
            int bottom = top - s->tns[w].f[f].len, order = s->tns[w].f[f].order;
            if (bottom < 0) bottom = 0;
            int lo = s->edge[bottom < limit ? bottom : limit], hi = s->edge[top < limit ? top : limit];
            int step = s->tns[w].f[f].down ? -1 : 1;
            float *x = coef + (step > 0 ? lo : hi - 1);
            for (int n = 0; n < hi - lo; n++, x += step)
                for (int i = 1; i <= order && i <= n; i++) *x -= s->tns[w].f[f].a[i] * x[-i * step];
            top = bottom;
        }
}

// n inputs to 2n samples, through a complex FFT of n / 2
static void imdct(const float *x, int n, float (*z)[2], float *y)
{
    const float (*tw)[2] = s_twist[n == 128];
    int m = n / 2, e = m / 2;
    for (int k = 0, r = 0; k < m; k++) { // r counts with its bits reversed
        float a = x[2 * k], b = x[n - 1 - 2 * k];
        z[r][0] = b * tw[k][0] - a * tw[k][1];
        z[r][1] = a * tw[k][0] + b * tw[k][1];
        int bit = m >> 1;
        while (r & bit) { r ^= bit; bit >>= 1; }
        r |= bit;
    }
    for (int half = 1; half < m; half *= 2)
        for (int j = 0, stride = 256 / half; j < half; j++) {
            float c = s_fft[j * stride][0], s = s_fft[j * stride][1];
            for (int i = j; i < m; i += 2 * half) {
                float *p = z[i], *q = z[i + half], re = q[0] * c - q[1] * s, im = q[1] * c + q[0] * s;
                q[0] = p[0] - re; q[1] = p[1] - im;
                p[0] += re; p[1] += im;
            }
        }
    for (int k = 0; k < m; k++) {
        float re = z[k][0], im = z[k][1];
        z[k][0] = re * tw[k][0] - im * tw[k][1];
        z[k][1] = im * tw[k][0] + re * tw[k][1];
    }
    for (int k = 0; k < e; k++) {
        y[2 * k] = z[e + k][1];          y[2 * k + 1] = -z[e - 1 - k][0];
        y[m + 2 * k] = z[k][0];          y[m + 2 * k + 1] = -z[m - 1 - k][1];
        y[n + 2 * k] = z[e + k][0];      y[n + 2 * k + 1] = -z[e - 1 - k][1];
        y[n + m + 2 * k] = -z[k][1];     y[n + m + 2 * k + 1] = z[m - 1 - k][0];
    }
}

static void to_samples(aac_t *a, const ics_t *s, aac_work_t *w, float *out)
{
    float (*win[2])[1024] = {s_sine, s_kbd};
    float (*rise)[1024] = win[a->shape], (*fall)[1024] = win[s->shape], *y = w->y;
    if (s->seq == SHORT) {
        float part[256];
        memset(y, 0, sizeof w->y);
        for (int k = 0; k < 8; k++) {
            imdct(&w->coef[128 * k], 128, (float (*)[2])w->z, part);
            const float *up = k ? fall[1] : rise[1];
            for (int i = 0; i < 128; i++) {
                y[448 + 128 * k + i] += part[i] * up[i];
                y[576 + 128 * k + i] += part[128 + i] * fall[1][127 - i];
            }
        }
    } else {
        imdct(w->coef, 1024, (float (*)[2])w->z, y);
        for (int i = 0; i < 1024; i++) {
            if (s->seq != STOP) y[i] *= rise[0][i];
            else y[i] *= i < 448 ? 0 : i < 576 ? rise[1][i - 448] : 1;
            if (s->seq != START) y[1024 + i] *= fall[0][1023 - i];
            else y[1024 + i] *= i < 448 ? 1 : i < 576 ? fall[1][575 - i] : 0;
        }
    }
    for (int i = 0; i < 1024; i++) out[i] = (a->overlap[i] + y[i]) * (1.0f / 32768);
    memcpy(a->overlap, y + 1024, sizeof a->overlap);
    a->shape = (uint8_t)s->shape;
}

static bool read_channel(aac_t *a, bits_t *b, ics_t *s, aac_work_t *w)
{
    memset(s, 0, sizeof *s);
    int gain = (int)get(b, 8);
    get(b, 1);
    s->seq = (int)get(b, 2);
    s->shape = (int)get(b, 1);
    bool sh = s->seq == SHORT;
    s->bands = sh ? BANDS_SHORT : BANDS_LONG;
    s->edge = sh ? k_band_short : k_band_long;
    s->windows = sh ? 8 : 1;
    s->groups = 1;
    s->group_len[0] = 1;
    s->max_band = (int)get(b, sh ? 4 : 6);
    if (sh)
        for (int i = 0; i < 7; i++) {
            if (get(b, 1)) s->group_len[s->groups - 1]++;
            else s->group_len[s->groups++] = 1;
        }
    else if (get(b, 1)) return false; // prediction is not part of LC
    if (s->max_band > s->bands || !read_sections(b, s) || !read_scales(b, s, gain)) return false;
    uint8_t pulse[9] = {0}; // start band + 1, then offset and height of up to four
    if (get(b, 1)) {
        int n = (int)get(b, 2) + 1;
        pulse[0] = (uint8_t)(get(b, 6) + 1);
        if (sh || pulse[0] > BANDS_LONG) return false;
        for (int i = 0; i < n; i++) {
            pulse[2 * i + 1] = (uint8_t)get(b, 5);
            pulse[2 * i + 2] = (uint8_t)get(b, 4);
        }
    }
    if (get(b, 1) && !read_tns(b, s)) return false;
    if (get(b, 1)) return false; // gain control: not LC either
    return read_spectrum(a, b, s, w, pulse);
}

bool aac_decode(aac_t *a, aac_work_t *w, const uint8_t *frame, size_t bytes, float out[AAC_FRAME])
{
    ics_t s;
    bool have = false, ok = bytes >= AAC_HEADER && aac_frame_length(frame) == (int)bytes;
    bits_t b = {frame, ok ? (frame[1] & 1 ? 56 : 72) : 0, (uint32_t)bytes * 8, false};
    while (ok && !b.bad) {
        uint32_t id = get(&b, 3), n;
        if (id == 7) break;
        switch (id) {
        case 0: // the one channel
            get(&b, 4);
            ok = !have && read_channel(a, &b, &s, w);
            have = true;
            break;
        case 4: // data nobody here needs
            get(&b, 4);
            id = get(&b, 1);
            n = get(&b, 8);
            if (n == 255) n += get(&b, 8);
            if (id) b.pos = (b.pos + 7) & ~7u;
            b.pos += 8 * n;
            break;
        case 6: // filler
            n = get(&b, 4);
            if (n == 15) n += get(&b, 8) - 1;
            b.pos += 8 * n;
            break;
        default: ok = false;
        }
        if (b.pos > b.end) b.bad = true;
    }
    if (ok && have && !b.bad) {
        apply_tns(&s, w->coef);
        to_samples(a, &s, w, out);
        return true;
    }
    for (int i = 0; i < 1024; i++) out[i] = a->overlap[i] * (1.0f / 32768);
    memset(a->overlap, 0, sizeof a->overlap);
    return false;
}

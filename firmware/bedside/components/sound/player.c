#include "sound.h"
#include <math.h>
#include <string.h>

#define TAIL_BYTES (96 * 1024) // enough to find the last seconds without reading the whole file
#define LEAD_IN 3              // frames of silence that encoders put at the start
#define LEAD_OUT 3             // and padding at the end
#define GIVE_UP 50             // damaged frames in a row, about a second

static size_t fetch(player_t *p, uint32_t at, uint8_t *to, size_t n)
{
    size_t done = 0;
    while (done < n && at < p->size) {
        if (at < p->cache_at || at >= p->cache_at + p->cache_n) {
            p->cache_at = at;
            p->cache_n = p->read(p->file, at, p->cache, sizeof p->cache);
            if (!p->cache_n || p->cache_n > sizeof p->cache) { p->cache_n = 0; break; }
        }
        size_t from = at - p->cache_at, k = p->cache_n - from;
        if (k > n - done) k = n - done;
        memcpy(to + done, p->cache + from, k);
        done += k;
        at += (uint32_t)k;
    }
    return done;
}
static int length_at(player_t *p, uint32_t at)
{
    uint8_t h[AAC_HEADER];
    if (fetch(p, at, h, sizeof h) != sizeof h) return 0;
    int n = aac_frame_length(h);
    return n && at + (uint32_t)n <= p->size ? n : 0;
}
// Frames from here to the end of the file, or 0 if they do not end exactly there.
static int chain(player_t *p, uint32_t at)
{
    int frames = 0, n;
    while (at < p->size && (n = length_at(p, at))) { at += (uint32_t)n; frames++; }
    return at == p->size ? frames : 0;
}
static uint32_t skip(player_t *p, uint32_t at, int frames)
{
    while (frames-- > 0) at += (uint32_t)length_at(p, at);
    return at;
}

bool player_open(player_t *p, sound_read_t read, void *file, uint32_t size)
{
    aac_init();
    memset(p, 0, sizeof *p);
    p->read = read;
    p->file = file;
    p->size = size;
    aac_reset(&p->now.aac);
    if (!length_at(p, 0)) return false;
    uint32_t tail = size > TAIL_BYTES ? size - TAIL_BYTES : 0, last = tail + 4 * AAC_MAX_BYTES;
    int frames = chain(p, tail);
    while (!frames && tail && tail < last) // not on a frame yet: the next start is less than a frame away
        frames = chain(p, ++tail);
    if (frames < 4 * (LEAD_IN + LEAD_OUT)) return false;
    frames -= LEAD_OUT + (tail ? 0 : LEAD_IN);
    p->blend = frames / 4 < PLAYER_BLEND ? frames / 4 : PLAYER_BLEND;
    p->blend_at = skip(p, tail, frames + (tail ? 0 : LEAD_IN) - p->blend);
    p->start = skip(p, 0, LEAD_IN - 1); // one early, to fill the decoder's overlap
    return true;
}

static bool decode(player_t *p, aac_t *a, uint32_t *at, float *out)
{
    int n = length_at(p, *at);
    bool ok = n && fetch(p, *at, p->frame, (size_t)n) == (size_t)n;
    ok = aac_decode(a, &p->work, p->frame, ok ? (size_t)n : 0, out) && ok;
    if (n) *at += (uint32_t)n;
    else // lost: look for the next frame that is followed by another
        for (int i = 0; i < 2 * AAC_MAX_BYTES && *at < p->size; i++) {
            ++*at;
            if ((n = length_at(p, *at)) && (*at + (uint32_t)n == p->size || length_at(p, *at + (uint32_t)n))) break;
        }
    if (ok) p->bad_run = 0;
    else { p->errors++; p->bad_run++; }
    return p->bad_run < GIVE_UP;
}

bool player_next(player_t *p, int16_t out[AAC_FRAME])
{
    static float a[AAC_FRAME];
    if (!p->blend) return false;
    if (!p->step && p->now.at >= p->blend_at) {
        aac_reset(&p->next.aac);
        p->next.at = p->start;
        if (!decode(p, &p->next.aac, &p->next.at, p->mix)) return false;
        p->step = 1;
    }
    if (!decode(p, &p->now.aac, &p->now.at, a)) return false;
    if (p->step) {
        if (!decode(p, &p->next.aac, &p->next.at, p->mix)) return false;
        for (int i = 0; i < AAC_FRAME; i++) { // equal power: the two ends are unrelated sounds
            float x = ((float)(p->step - 1) + (float)i / AAC_FRAME) / (float)p->blend * 1.5707963f;
            a[i] = a[i] * cosf(x) + p->mix[i] * sinf(x);
        }
        if (p->step++ == p->blend) {
            p->now = p->next;
            p->step = 0;
            p->loops++;
        }
    }
    for (int i = 0; i < AAC_FRAME; i++) {
        float y = a[i] * 32767;
        out[i] = (int16_t)(y > 32767 ? 32767 : y < -32767 ? -32767 : y);
    }
    return true;
}

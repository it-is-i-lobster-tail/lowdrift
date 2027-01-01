#include "link.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// Files of recording 7 in the folder: 007.AAC and 007.INF (title) when it is
// complete, 007.PRT and 007.PIF while it is arriving. Only .AAC is ever played.
#define TITLE 40
#define TELL 4096       // bytes between two "received" events
#define SYNC 65536      // and between two moments that survive a power cut
#define SIZE_LIMIT (200u * 1024 * 1024)
#define FIRMWARE_LIMIT (3u * 1024 * 1024)
#define INFO 52
static const uint8_t k_mark[4] = {'L', 'D', 'R', '1'};

uint32_t link_crc(uint32_t crc, const void *data, size_t n)
{
    static const uint32_t t[16] = {0, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
                                   0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c};
    const uint8_t *p = data;
    for (crc = ~crc; n--; p++) {
        crc = t[(crc ^ *p) & 15] ^ crc >> 4;
        crc = t[(crc ^ *p >> 4) & 15] ^ crc >> 4;
    }
    return ~crc;
}
static void p32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> 8 * i); }
static uint32_t g32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

typedef struct { char s[96]; } name_t;
static name_t name(const link_transfer_t *t, int number, const char *ext)
{
    name_t n;
    snprintf(n.s, sizeof n.s, "%s/%03d.%s", t->io->dir, number, ext);
    return n;
}
static long size_of(name_t n) { struct stat st; return stat(n.s, &st) ? -1 : (long)st.st_size; }

// info: mark, size, CRC, title filled with zeros
static bool read_info(const link_transfer_t *t, int number, const char *ext, uint8_t info[INFO])
{
    FILE *f = fopen(name(t, number, ext).s, "rb");
    bool ok = f && fread(info, 1, INFO, f) == INFO && !memcmp(info, k_mark, 4);
    if (f) fclose(f);
    return ok;
}
static bool close_synced(FILE *f)
{
    bool ok = !fflush(f) && !fsync(fileno(f));
    return !fclose(f) && ok;
}
static void drop(link_transfer_t *t) // put the work down; a recording can be picked up again later
{
    if (t->kind == MOVE_FIRMWARE) t->io->fw_abort();
    if (t->file) close_synced(t->file);
    t->file = NULL;
    t->kind = MOVE_NONE;
}
void link_transfer_init(link_transfer_t *t, const link_io_t *io) { memset(t, 0, sizeof *t); t->io = io; }
void link_lost(link_transfer_t *t) { drop(t); }

static link_status_t begin(link_transfer_t *t, const uint8_t *a, size_t n)
{
    uint8_t want[INFO] = {0}, have[INFO];
    if (n < 9 || n > 9 + TITLE || a[0] >= SOUND_FILE_MAX) return LINK_BAD;
    memcpy(want, k_mark, 4);
    memcpy(want + 4, a + 1, 8);
    memcpy(want + 12, a + 9, n - 9);
    drop(t);
    t->number = a[0];
    t->size = g32(a + 1);
    t->crc = g32(a + 5);
    if (!t->size || t->size > SIZE_LIMIT) return LINK_BAD;
    if (!t->io->card()) return LINK_NO_CARD;
    mkdir(t->io->dir, 0777);
    name_t part = name(t, t->number, "PRT");
    long got = size_of(part);
    bool same = got >= 0 && (uint32_t)got <= t->size && read_info(t, t->number, "PIF", have) && !memcmp(have + 4, want + 4, 8);
    if (!same) {
        remove(part.s);
        got = 0;
    }
    if (t->io->free_bytes() < t->size - (uint32_t)got + 1024 * 1024) return LINK_FULL;
    if (!same || memcmp(have, want, INFO)) {
        FILE *f = fopen(name(t, t->number, "PIF").s, "wb");
        if (!f) return LINK_CARD_ERROR;
        bool ok = fwrite(want, 1, INFO, f) == INFO;
        if (!close_synced(f) || !ok) return LINK_CARD_ERROR;
    }
    t->file = fopen(part.s, "ab");
    if (!t->file) return LINK_CARD_ERROR;
    t->kind = MOVE_FILE;
    t->at = t->told = t->synced = (uint32_t)got;
    t->gap = false;
    return LINK_OK;
}

static size_t read_at(void *f, uint32_t at, void *to, size_t n) { return fseek(f, (long)at, SEEK_SET) ? 0 : fread(to, 1, n, f); }

static link_status_t finish(link_transfer_t *t)
{
    static uint8_t buf[1024];
    if (t->kind != MOVE_FILE || t->at != t->size) return LINK_BAD;
    if (t->io->in_use(t->number)) return LINK_BUSY; // ask again once it has stopped playing
    bool ok = close_synced(t->file);
    t->file = NULL;
    t->kind = MOVE_NONE;
    if (!ok) return LINK_CARD_ERROR;
    name_t part = name(t, t->number, "PRT"), info = name(t, t->number, "PIF");
    FILE *f = fopen(part.s, "rb");
    if (!f) return LINK_CARD_ERROR;
    uint32_t crc = 0, total = 0;
    for (size_t k; (k = fread(buf, 1, sizeof buf, f)) > 0; total += (uint32_t)k) crc = link_crc(crc, buf, k);
    link_status_t st = total == t->size && crc == t->crc ? LINK_OK : LINK_DAMAGED;
    if (st == LINK_OK) {
        player_t *p = malloc(sizeof *p);
        if (!p) st = LINK_BUSY;
        else if (!player_open(p, read_at, f, total)) st = LINK_NOT_PLAYABLE;
        free(p);
    }
    fclose(f);
    if (st == LINK_BUSY) return st;
    if (st != LINK_OK) { // nothing worth resuming
        remove(part.s);
        remove(info.s);
        return st;
    }
    name_t aac = name(t, t->number, "AAC"), title = name(t, t->number, "INF");
    remove(title.s);
    if (rename(info.s, title.s)) return LINK_CARD_ERROR; // from here on, link_recover finishes the job
    remove(aac.s);
    if (rename(part.s, aac.s)) return LINK_CARD_ERROR;
    return LINK_OK;
}

// After a power cut between the last steps of finish: a .PRT with an .INF and no
// .PIF was checked and only missed its new name.
void link_recover(const link_io_t *io)
{
    link_transfer_t t = {.io = io};
    for (int i = 0; i < SOUND_FILE_MAX; i++)
        if (size_of(name(&t, i, "PRT")) >= 0 && size_of(name(&t, i, "PIF")) < 0 && size_of(name(&t, i, "INF")) >= 0) {
            remove(name(&t, i, "AAC").s);
            rename(name(&t, i, "PRT").s, name(&t, i, "AAC").s);
        }
}

static uint8_t *list(link_transfer_t *t, int first, uint8_t *p, const uint8_t *end)
{
    uint8_t *next = p++, info[INFO];
    for (int i = first; i < SOUND_FILE_MAX; i++) {
        long size = size_of(name(t, i, "AAC"));
        bool whole = size >= 0;
        if (!whole && size_of(name(t, i, "PRT")) < 0) continue;
        if (!read_info(t, i, whole ? "INF" : "PIF", info)) memset(info, 0, INFO);
        size_t len = strnlen((char *)info + 12, TITLE);
        if (p + 7 + len > end) { *next = (uint8_t)i; return p; }
        *p++ = (uint8_t)i;
        *p++ = whole;
        p32(p, whole ? (uint32_t)size : g32(info + 4));
        p[4] = (uint8_t)len;
        memcpy(p + 5, info + 12, len);
        p += 5 + len;
    }
    *next = 255;
    return p;
}

size_t link_transfer(link_transfer_t *t, const uint8_t *msg, size_t n, uint8_t reply[LINK_MESSAGE_MAX])
{
    if (n < 2 || n > LINK_MESSAGE_MAX) return 0;
    const uint8_t *a = msg + 2;
    uint8_t *p = reply + 3;
    link_status_t st = LINK_OK;
    n -= 2;
    switch (msg[0]) {
    case OP_LIST:
        if (n != 1) st = LINK_BAD;
        else if (!t->io->card()) st = LINK_NO_CARD;
        else p = list(t, a[0], p, reply + LINK_MESSAGE_MAX);
        break;
    case OP_SEND:
        st = begin(t, a, n);
        p32(p, t->at);
        p += 4;
        break;
    case OP_FINISH: st = finish(t); break;
    case OP_DELETE:
        if (n != 1 || a[0] >= SOUND_FILE_MAX) { st = LINK_BAD; break; }
        if (!t->io->card()) { st = LINK_NO_CARD; break; }
        if (t->io->in_use(a[0])) { st = LINK_BUSY; break; }
        if (t->kind == MOVE_FILE && t->number == a[0]) drop(t);
        static const char *const ext[] = {"PRT", "PIF", "AAC", "INF"};
        for (int i = 0; i < 4; i++) remove(name(t, a[0], ext[i]).s);
        break;
    case OP_CANCEL: drop(t); break;
    case OP_FIRMWARE:
        drop(t);
        t->size = n == 4 ? g32(a) : 0;
        if (!t->size || t->size > FIRMWARE_LIMIT) { st = LINK_BAD; break; }
        if (!t->io->fw_begin(t->size)) { st = LINK_REFUSED; break; }
        t->kind = MOVE_FIRMWARE;
        t->at = t->told = 0;
        t->gap = false;
        p32(p, 0);
        p += 4;
        break;
    case OP_FIRMWARE_FINISH:
        if (t->kind != MOVE_FIRMWARE || t->at != t->size) { st = LINK_BAD; break; }
        t->kind = MOVE_NONE;
        if (!t->io->fw_end()) st = LINK_REFUSED;
        break;
    default: st = LINK_UNKNOWN;
    }
    if (st != LINK_OK) p = reply + 3;
    reply[0] = msg[0] | 0x80;
    reply[1] = msg[1];
    reply[2] = (uint8_t)st;
    return (size_t)(p - reply);
}

static void tell(link_transfer_t *t)
{
    uint8_t ev[6] = {EV_RECEIVED, 0};
    p32(ev + 2, t->at);
    t->told = t->at;
    t->io->send(ev, sizeof ev);
}

void link_data(link_transfer_t *t, const uint8_t *b, size_t n)
{
    if (t->kind == MOVE_NONE || n <= 4) return;
    uint32_t at = g32(b);
    n -= 4;
    if (at != t->at || n > t->size - t->at) {
        if (!t->gap || at <= t->bad) tell(t); // once a round; the blocks already on their way are dropped quietly
        t->gap = true;
        t->bad = at;
        return;
    }
    t->gap = false;
    bool ok = t->kind == MOVE_FILE ? fwrite(b + 4, 1, n, t->file) == n : t->io->fw_write(b + 4, n);
    if (ok && t->kind == MOVE_FILE && t->at + n - t->synced >= SYNC) {
        ok = !fflush(t->file) && !fsync(fileno(t->file));
        t->synced = t->at + (uint32_t)n;
    }
    if (!ok) { // the next message finds out
        drop(t);
        return;
    }
    t->at += (uint32_t)n;
    if (t->at - t->told >= TELL || t->at == t->size) tell(t);
}

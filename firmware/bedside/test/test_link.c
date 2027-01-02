// Host tests for components/link. Run with: make -C test
#include "link.h"
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
static int fails, checks;
#define CHECK(x) do { checks++; if (!(x)) { fails++; printf("FAIL %s:%d  %s\n", __func__, __LINE__, #x); } } while (0)

static settings_t s; static device_t d; static outputs_t o; static link_effect_t fx; static uint8_t rep[LINK_MESSAGE_MAX]; static size_t rn;
static int ask(const void *m, size_t n)
{
    static const link_info_t info = {"1.2.3", 30000};
    rn = link_control(&s, &d, &o, 1800000000, &info, m, n, rep, &fx);
    if (rn < 3 || rep[0] != (((const uint8_t *)m)[0] | 0x80) || rep[1] != ((const uint8_t *)m)[1]) return -1;
    return rep[2];
}
#define ASK(...) ask((uint8_t[]){__VA_ARGS__}, sizeof((uint8_t[]){__VA_ARGS__}))

static void test_control(void)
{
    settings_defaults(&s); device_init(&d, &s, 1800000000, 0);
    CHECK(ASK(OP_HELLO, 9) == LINK_OK && rep[3] == LINK_VERSION && rn == 16 && !memcmp(rep + 11, "1.2.3", 5));
    CHECK(ASK(OP_STATE, 1) == LINK_OK && rn == 19);
    CHECK(ASK(OP_DO, 1, ASK_ON) == LINK_OK && fx.ask == ASK_ON && !fx.changed); CHECK(ASK(OP_DO, 1, 6) == LINK_BAD && !fx.ask); CHECK(ASK(OP_DO, 1) == LINK_BAD);
    CHECK(ASK(OP_SET, 1, 1, 45, 0, 4, 0x70, 0x17, 5, 7, 0) == LINK_OK && fx.changed && s.volume == 45 && s.light_kelvin == 6000 && s.sound == 7);
    CHECK(ASK(OP_SET, 1, 1, 50, 0, 3, 101, 0) == LINK_BAD && s.volume == 45 && !fx.changed); // all or nothing
    CHECK(ASK(OP_SET, 1, 1, 70, 0) == LINK_BAD && ASK(OP_SET, 1, 2, 80, 0, 1, 70, 0) == LINK_OK && s.volume == 70);
    CHECK(ASK(OP_SET, 1, 2, 60, 0) == LINK_OK && s.volume == 60); CHECK(ASK(OP_SET, 1, 1, 44, 1) == LINK_BAD); CHECK(ASK(OP_SET, 1, 5, 255, 0) == LINK_BAD);
    CHECK(ASK(OP_GET, 1) == LINK_OK && rn == 11 && rep[3] == 60 && rep[4] == 60 && rep[6] == 0x70 && rep[7] == 0x17);
    CHECK(ASK(OP_SET_CONTROLS, 1, 4, 1, 2, 3, 4, 100) == LINK_OK && s.controls[4].hum == 3); CHECK(ASK(OP_SET_CONTROLS, 1, 4, 1, 2, 3, 4, 101) == LINK_BAD); CHECK(ASK(OP_SET_CONTROLS, 1, 10, 1, 2, 3, 4, 5) == LINK_BAD);
    CHECK(ASK(OP_GET_CONTROLS, 1, 4) == LINK_OK && rn == 9 && rep[8] == 100);
    CHECK(ASK(OP_SET_ALARM, 1, 9, 1, 0x3e, 6, 45, 20, 55, 255) == LINK_OK && s.alarms[9].minute == 45 && s.alarms[9].sunrise_min == 20);
    CHECK(ASK(OP_SET_ALARM, 1, 9, 1, 0x3e, 24, 45, 20, 55, 255) == LINK_BAD && s.alarms[9].hour == 6); CHECK(ASK(OP_SET_ALARM, 1, 10, 1, 0, 1, 1, 1, 1, 1) == LINK_BAD);
    CHECK(ASK(OP_GET_ALARM, 1, 9) == LINK_OK && rn == 11 && rep[6] == 6 && rep[10] == 255);
    CHECK(ASK(OP_SET_ROUTINE, 1, 0x58, 2, 50, 30, 0x8c, 0x0a, 16, 60, 0, 5, 10, 0x08, 0x07, 2) == LINK_OK && s.winddown_steps == 2 && s.winddown[0].seconds == 600 && s.winddown[1].kelvin == 1800);
    CHECK(ASK(OP_GET_ROUTINE, 1) == LINK_OK && rn == 17); CHECK(ASK(OP_SET_ROUTINE, 1, 1, 0) == LINK_BAD);
    uint8_t t[2 + 8 + 60] = {OP_TIME, 3, 0x00, 0xd2, 0x49, 0x6b}; strcpy((char *)t + 10, "EST5EDT,M3.2.0,M11.1.0");
    CHECK(ask(t, 10 + 22) == LINK_OK && fx.time_set && fx.utc == 1800000000 && !strcmp(s.tz, "EST5EDT,M3.2.0,M11.1.0"));
    memset(t + 10, 'x', 60); CHECK(ask(t, 70) == LINK_BAD && !fx.time_set); t[7] = 9; CHECK(ask(t, 12) == LINK_BAD);
    CHECK(ASK(0x7e, 1) == LINK_UNKNOWN && ASK(0, 1) == LINK_UNKNOWN); CHECK(link_control(&s, &d, &o, 0, NULL, t, 1, rep, &fx) == 0);
    unsigned seed = 4; static const link_info_t info = {"x", 1};
    for (int i = 0; i < 300000; i++) { // whatever arrives, the settings stay valid
        size_t n = (size_t)(rand_r(&seed) % 40); uint8_t *m = malloc(n + 1); for (size_t k = 0; k < n; k++) m[k] = (uint8_t)(rand_r(&seed) % (k ? 256 : 16));
        size_t r = link_control(&s, &d, &o, 1800000000, &info, m, n, rep, &fx); free(m);
        if (r > LINK_MESSAGE_MAX || !settings_valid(&s)) { CHECK(!"settings damaged"); break; }
    }
}

// ---- files -----------------------------------------------------------------
static char dir[] = "/tmp/lowdrift-XXXXXX"; static uint64_t space = 1ull << 30; static bool have_card = true; static int playing = -1;
static uint32_t want; static int told; static bool signed_ok = true; static uint32_t fw_got; static bool fw_gone;
static bool card(void) { return have_card; }
static uint64_t room(void) { return space; }
static bool in_use(int n) { return n == playing; }
static void hear(const uint8_t *m, size_t n) { CHECK(n == 6 && m[0] == EV_RECEIVED); memcpy(&want, m + 2, 4); told++; }
static bool fb(uint32_t n) { (void)n; fw_got = 0; fw_gone = false; return true; }
static bool fw(const void *p, size_t n) { (void)p; fw_got += (uint32_t)n; return true; }
static bool fe(void) { return signed_ok; }
static void fa(void) { fw_gone = true; }
static const link_io_t io = {dir, card, room, in_use, hear, fb, fw, fe, fa};
static link_transfer_t t; static uint8_t *song; static uint32_t song_n;

static int tr(const void *m, size_t n) { rn = link_transfer(&t, m, n, rep); return rn < 3 ? -1 : rep[2]; }
static int begin(int number, const uint8_t *p, uint32_t n, const char *title)
{
    uint8_t m[2 + 9 + 40] = {OP_SEND, 5, (uint8_t)number}; uint32_t crc = link_crc(0, p, n);
    memcpy(m + 3, &n, 4); memcpy(m + 7, &crc, 4); memcpy(m + 11, title, strlen(title));
    int st = tr(m, 11 + strlen(title)); if (!st) memcpy(&want, rep + 3, 4); return st;
}
static void blocks(const uint8_t *p, uint32_t n, uint32_t upto, unsigned *seed, int lose) // like the app: goes back when told to
{
    uint8_t b[516]; uint32_t at = want; int seen = told;
    while (at < upto) {
        uint32_t k = n - at < 500 ? n - at : 500; memcpy(b, &at, 4); memcpy(b + 4, p + at, k);
        at += k;
        if (!lose || rand_r(seed) % lose) link_data(&t, b, 4 + k);
        if (told != seen) { seen = told; if (want < at - k || want > at) at = want; }
        if (at - want >= 16384 || (at == n && want != n)) at = want; // nothing heard for a whole window: again
    }
}
static bool is_song(int number)
{
    char p[80]; snprintf(p, sizeof p, "%s/%03d.AAC", dir, number); FILE *f = fopen(p, "rb"); if (!f) return false;
    uint8_t *b = malloc(song_n + 1); bool ok = fread(b, 1, song_n + 1, f) == song_n && !memcmp(b, song, song_n); free(b); fclose(f); return ok;
}
static bool exists(int number, const char *e) { char p[80]; snprintf(p, sizeof p, "%s/%03d.%s", dir, number, e); return !access(p, F_OK); }

static void test_files(void)
{
    unsigned seed = 2; link_transfer_init(&t, &io);
    CHECK(link_crc(0, "123456789", 9) == 0xcbf43926);
    CHECK(begin(3, song, song_n, "Rain") == LINK_OK && want == 0); blocks(song, song_n, song_n, &seed, 0); CHECK(!exists(3, "AAC"));
    CHECK(tr((uint8_t[]){OP_FINISH, 1}, 2) == LINK_OK && is_song(3) && !exists(3, "PRT") && !exists(3, "PIF"));
    CHECK(begin(4, song, song_n, "Lossy") == LINK_OK); blocks(song, song_n, song_n, &seed, 9); CHECK(tr((uint8_t[]){OP_FINISH, 1}, 2) == LINK_OK && is_song(4));
    CHECK(begin(5, song, song_n, "Later") == LINK_OK); blocks(song, song_n, song_n / 2, &seed, 0); link_lost(&t); // out of range
    CHECK(tr((uint8_t[]){OP_FINISH, 1}, 2) == LINK_BAD && !exists(5, "AAC"));
    CHECK(begin(6, song, 9000, "") == LINK_OK); // another one in between
    CHECK(begin(5, song, song_n, "Later") == LINK_OK && want >= song_n / 2 && want < song_n); blocks(song, song_n, song_n, &seed, 0); CHECK(tr((uint8_t[]){OP_FINISH, 1}, 2) == LINK_OK && is_song(5));
    CHECK(tr((uint8_t[]){OP_LIST, 1, 0}, 3) == LINK_OK && rep[3] == 255 && rep[4] == 3 && rep[5] == 1 && rep[10] == 4 && !memcmp(rep + 11, "Rain", 4));
    CHECK(rep[rn - 7] == 6 && rep[rn - 6] == 0); // begun, not complete
    uint8_t *other = malloc(song_n); memcpy(other, song, song_n); other[song_n - 9] ^= 1;
    CHECK(begin(6, other, song_n, "") == LINK_OK && want == 0); // not the same file: from the start
    other[700] ^= 1; blocks(other, song_n, song_n, &seed, 0); CHECK(tr((uint8_t[]){OP_FINISH, 1}, 2) == LINK_DAMAGED && !exists(6, "AAC") && !exists(6, "PRT"));
    memset(other, 7, song_n); CHECK(begin(3, other, song_n, "") == LINK_OK); blocks(other, song_n, song_n, &seed, 0); CHECK(tr((uint8_t[]){OP_FINISH, 1}, 2) == LINK_NOT_PLAYABLE && is_song(3)); // the old one stays
    free(other);
    playing = 3; CHECK(tr((uint8_t[]){OP_DELETE, 1, 3}, 3) == LINK_BUSY && is_song(3)); begin(3, song, song_n, ""); blocks(song, song_n, song_n, &seed, 0);
    CHECK(tr((uint8_t[]){OP_FINISH, 1}, 2) == LINK_BUSY); playing = -1; CHECK(tr((uint8_t[]){OP_FINISH, 1}, 2) == LINK_OK);
    CHECK(tr((uint8_t[]){OP_DELETE, 1, 3}, 3) == LINK_OK && !exists(3, "AAC") && !exists(3, "INF"));
    CHECK(begin(10, song, song_n, "") == LINK_OK); blocks(song, song_n, 9000, &seed, 0); CHECK(tr((uint8_t[]){OP_DELETE, 1, 10}, 3) == LINK_OK); // while it arrives
    for (uint32_t at = want; at < song_n; at += 500) { uint8_t k[504]; memcpy(k, &at, 4); memcpy(k + 4, song + at, 500 < song_n - at ? 500 : song_n - at); link_data(&t, k, 4 + (500 < song_n - at ? 500 : song_n - at)); }
    CHECK(!exists(10, "PRT") && !exists(10, "PIF") && tr((uint8_t[]){OP_FINISH, 1}, 2) == LINK_BAD);
    static uint8_t b[504]; uint32_t at; told = 0; CHECK(begin(10, song, 2000, "") == LINK_OK);
    #define BLOCK(o) (at = (o), memcpy(b, &at, 4), link_data(&t, b, 504), told)
    CHECK(BLOCK(0) == 0 && BLOCK(1000) == 1 && want == 500 && BLOCK(1500) == 1 && BLOCK(1000) == 2); // the second try was lost too: told again
    CHECK(BLOCK(500) == 2 && BLOCK(1000) == 2 && BLOCK(1501) == 3 && t.at == 1500); link_data(&t, b, 4); CHECK(t.at == 1500);
    b[0] = 0xdc; b[1] = 5; static uint8_t big[700]; memcpy(big, b, 4); link_data(&t, big, 604); CHECK(t.at == 1500 && BLOCK(1500) >= 4 && t.at == 2000); // never past the end
    CHECK(begin(10, song + 1, 2000, "") == LINK_OK && want == 0); CHECK(tr((uint8_t[]){OP_DELETE, 1, 10}, 3) == LINK_OK); // same size, another file
    space = song_n; CHECK(begin(7, song, song_n, "") == LINK_FULL); space = 1 << 30; have_card = false; CHECK(begin(7, song, song_n, "") == LINK_NO_CARD); have_card = true;
    CHECK(begin(200, song, song_n, "") == LINK_BAD && tr((uint8_t[]){OP_SEND, 1, 2}, 3) == LINK_BAD && tr((uint8_t[]){OP_LIST, 1}, 2) == LINK_BAD);
    for (int i = 20; i < 60; i++) { char p[80]; snprintf(p, sizeof p, "%s/%03d.AAC", dir, i); fclose(fopen(p, "wb")); }
    int next = 0, n = 0; while (next != 255) { CHECK(tr((uint8_t[]){OP_LIST, 1, (uint8_t)next}, 3) == LINK_OK && rn <= LINK_MESSAGE_MAX); for (size_t k = 4; k < rn; k += 7u + rep[k + 6]) n++; next = rep[3]; }
    CHECK(n == 42);
}

static void test_firmware(void)
{
    unsigned seed = 3; uint8_t m[6] = {OP_FIRMWARE, 1}; memcpy(m + 2, &song_n, 4);
    CHECK(tr(m, 6) == LINK_OK); want = 0; blocks(song, song_n, song_n, &seed, 7); CHECK(fw_got == song_n && tr((uint8_t[]){OP_FIRMWARE_FINISH, 1}, 2) == LINK_OK && !fw_gone);
    tr(m, 6); want = 0; blocks(song, song_n, song_n, &seed, 0); signed_ok = false; CHECK(tr((uint8_t[]){OP_FIRMWARE_FINISH, 1}, 2) == LINK_REFUSED); signed_ok = true;
    tr(m, 6); want = 0; blocks(song, song_n, 5000, &seed, 0); CHECK(tr((uint8_t[]){OP_FIRMWARE_FINISH, 1}, 2) == LINK_BAD); link_lost(&t); CHECK(fw_gone);
    memset(m + 2, 0xff, 4); CHECK(tr(m, 6) == LINK_BAD);
}

// Stop dead at every file operation in turn, as a power cut would, and look at
// what is left. Only whole operations: the card's own file system is tested in QEMU.
static int until;
int __real_rename(const char *a, const char *b); int __real_remove(const char *a); int __real_fsync(int f);
int __wrap_rename(const char *a, const char *b); int __wrap_remove(const char *a); int __wrap_fsync(int f);
int __wrap_rename(const char *a, const char *b) { if (until && !--until) _exit(9); return __real_rename(a, b); }
int __wrap_remove(const char *a) { if (until && !--until) _exit(9); return __real_remove(a); }
int __wrap_fsync(int f) { if (until && !--until) _exit(9); return __real_fsync(f); }
static void test_cuts(void)
{
    unsigned seed = 8; int cuts = 0;
    for (int k = 1; k < 60; k++) {
        begin(9, song, song_n, "old"); blocks(song, song_n, song_n, &seed, 0); CHECK(tr((uint8_t[]){OP_FINISH, 1}, 2) == LINK_OK);
        fflush(stdout); pid_t pid = fork();
        if (!pid) { until = k; begin(9, song, song_n, "new"); blocks(song, song_n, song_n, &seed, 0); tr((uint8_t[]){OP_FINISH, 1}, 2); _exit(0); }
        int st; waitpid(pid, &st, 0); link_recover(&io);
        CHECK(is_song(9)); // always the old one or the new one
        if (WEXITSTATUS(st) != 9) break;
        cuts++;
        CHECK(begin(9, song, song_n, "new") == LINK_OK); blocks(song, song_n, song_n, &seed, 0); CHECK(tr((uint8_t[]){OP_FINISH, 1}, 2) == LINK_OK && is_song(9));
    }
    printf("  power cut at each of %d steps of a transfer\n", cuts); CHECK(cuts >= 8);
}

int main(void)
{
    FILE *f = fopen("../sim/rain.aac", "rb"); song = malloc(200000); song_n = (uint32_t)fread(song, 1, 200000, f); fclose(f);
    if (!mkdtemp(dir)) return 1;
    setenv("TZ", "UTC0", 1);
    test_control(); test_files(); test_firmware(); test_cuts();
    DIR *q = opendir(dir); for (struct dirent *e; (e = readdir(q));) { char p[400]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name); if (e->d_name[0] != '.') __real_remove(p); } closedir(q); rmdir(dir);
    free(song); printf("%d checks, %d failed\n", checks, fails); return fails != 0;
}

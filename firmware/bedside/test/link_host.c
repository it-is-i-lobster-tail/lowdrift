// The device on a PC: its real behaviour and Bluetooth messages, with the radio
// replaced by lines of text. The app's tests talk to it (LowdriftDeviceTests).
//   ble HEX, blk HEX   a message, a file block        gone      the phone is out of reach
//   knob N, press, hold                               lose N    drop every Nth block
// Answers come back as BLE HEX. The folder in the argument is the memory card.
#include "link.h"
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void say(const uint8_t *m, size_t n)
{
    printf("BLE ");
    for (size_t i = 0; i < n; i++) printf("%02x", m[i]);
    printf("\n");
    fflush(stdout);
}
static bool card(void) { return !getenv("NO_CARD"); }
static uint64_t room(void) { return 1ull << 32; }
static bool in_use(int n) { (void)n; return false; }
static bool fw_begin(uint32_t n) { (void)n; return true; }
static bool fw_write(const void *p, size_t n) { (void)p; (void)n; return true; }
static bool fw_end(void) { return !getenv("REFUSE"); }
static void fw_abort(void) {}
static uint32_t ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000); }

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "check")) { // can the device play this file?
        FILE *f = fopen(argv[2], "rb");
        if (!f) return 2;
        static uint8_t b[1 << 22];
        uint32_t n = (uint32_t)fread(b, 1, sizeof b, f);
        fclose(f);
        char dir[] = "/tmp/lowdrift-check-XXXXXX";
        if (!mkdtemp(dir)) return 2;
        link_io_t io = {dir, card, room, in_use, say, fw_begin, fw_write, fw_end, fw_abort};
        static link_transfer_t t;
        uint8_t reply[LINK_MESSAGE_MAX], m[11] = {OP_SEND, 1, 0}, k[504];
        uint32_t crc = link_crc(0, b, n);
        link_transfer_init(&t, &io);
        memcpy(m + 3, &n, 4); memcpy(m + 7, &crc, 4);
        link_transfer(&t, m, 11, reply);
        for (uint32_t at = 0; at < n; at += 500) {
            uint32_t c = n - at < 500 ? n - at : 500;
            memcpy(k, &at, 4); memcpy(k + 4, b + at, c);
            link_data(&t, k, 4 + c);
        }
        link_transfer(&t, (uint8_t[]){OP_FINISH, 2}, 2, reply);
        printf("status %d\n", reply[2]);
        return reply[2];
    }
    static settings_t s;
    static device_t d;
    static link_transfer_t t;
    link_io_t io = {argc > 1 ? argv[1] : ".", card, room, in_use, say, fw_begin, fw_write, fw_end, fw_abort};
    controls_t c = {0};
    outputs_t o = {0};
    char line[2200];
    size_t n = 0;
    long offset = 0, blocks = 0;
    int lose = 0;
    uint32_t arrived = 0; // checksum of the blocks as they came in, to tell a bad line from a bad file
    uint32_t press_until = 0, told = 0;
    uint8_t last[LINK_MESSAGE_MAX] = {0};
    if (strlen(io.dir) > 80) { // file names have 96 letters in link/transfer.c, plenty on the device
        fprintf(stderr, "the folder's name is too long\n");
        return 2;
    }
    settings_defaults(&s);
    setenv("TZ", s.tz, 1);
    device_init(&d, &s, time(NULL), ms());
    link_transfer_init(&t, &io);
    for (bool clock = false;;) {
        struct pollfd p = {.fd = 0, .events = POLLIN};
        poll(&p, 1, 10);
        char ch;
        link_effect_t fx = {0};
        int got = 1;
        while (p.revents && (got = (int)read(0, &ch, 1)) == 1 && ch != '\n' && n + 1 < sizeof line) line[n++] = ch;
        if (got <= 0) return 0;
        if (p.revents) {
            line[n] = 0;
            n = 0;
            uint8_t m[1000], reply[LINK_MESSAGE_MAX];
            size_t k = 0;
            for (unsigned v; strlen(line) > 4 + 2 * k && sscanf(line + 4 + 2 * k, "%2x", &v) == 1 && k < sizeof m; k++) m[k] = (uint8_t)v;
            if (!strncmp(line, "ble ", 4) && k >= 2) {
                link_info_t info = {"1.2.3", 29000};
                size_t r = m[0] >= OP_LIST ? link_transfer(&t, m, k, reply) : link_control(&s, &d, &o, time(NULL) + offset, &info, m, k, reply, &fx);
                if (m[0] == OP_SEND) arrived = 0;
                if (m[0] == OP_FINISH && reply[2] == LINK_DAMAGED)
                    fprintf(stderr, "damaged: %u of %u bytes, wanted %08x, came in as %08x\n", (unsigned)t.at, (unsigned)t.size, (unsigned)t.crc, (unsigned)arrived);
                if (r) say(reply, r);
            } else if (!strncmp(line, "blk ", 4)) {
                uint32_t at = t.at;
                if (!lose || ++blocks % lose) link_data(&t, m, k);
                if (t.at > at) arrived = link_crc(arrived, m + 4, k - 4);
            } else if (!strcmp(line, "gone")) link_lost(&t);
            else if (!strncmp(line, "knob ", 5)) c.detents = atoi(line + 5);
            else if (!strncmp(line, "lose ", 5)) lose = atoi(line + 5);
            else if (!strcmp(line, "press")) press_until = ms() + 100;
            else if (!strcmp(line, "hold")) press_until = ms() + 3100;
        }
        if (fx.time_set) { clock = true; offset = (long)(fx.utc - time(NULL)); }
        if (fx.changed) { setenv("TZ", s.tz, 1); tzset(); device_reschedule(&d, time(NULL) + offset); }
        uint32_t now = ms();
        c.ask = fx.ask;
        c.action_down = press_until && (int32_t)(press_until - now) > 0;
        device_tick(&d, &c, 1700, 0, 5000, time(NULL) + offset, clock, now, &o);
        c.detents = 0;
        if (now - told >= 200) {
            uint8_t ev[LINK_MESSAGE_MAX], quiet[LINK_MESSAGE_MAX];
            size_t k = link_state(&s, &d, &o, time(NULL) + offset, ev);
            told = now;
            memcpy(quiet, ev, k);
            memset(quiet + 10, 0, 4);
            if (memcmp(quiet, last, k)) { memcpy(last, quiet, k); say(ev, k); }
        }
    }
}

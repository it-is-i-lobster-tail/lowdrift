#include "console.h"
#include "hal.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void console_init(void) { fcntl(STDIN_FILENO, F_SETFL, fcntl(STDIN_FILENO, F_GETFL) | O_NONBLOCK); }

static void run(char *line, settings_t *s, console_t *c)
{
    int i, h, m, days, rise, vol;
    long long t;
    char zone[48];
    if (!strcmp(line, "status")) c->status = true;
    else if (sscanf(line, "time %lld", &t) == 1) {
        hal_clock_set((time_t)t);
        c->changed = true;
    } else if (sscanf(line, "tz %47s", zone) == 1) {
        strcpy(s->tz, zone);
        c->changed = true;
    } else if (sscanf(line, "alarm %d %d:%d %d %d %d", &i, &h, &m, &days, &rise, &vol) == 6) {
        settings_t next = *s;
        if (i < 0 || i >= ALARM_MAX || h < 0 || h > 23 || m < 0 || m > 59 || days < 0 || days > 127 || rise < 0 ||
            rise > 60 || vol < 0 || vol > 100) {
            puts("ERR alarm: number hh:mm days sunrise volume");
            return;
        }
        next.alarms[i] = (alarm_t){1, (uint8_t)days, (uint8_t)h, (uint8_t)m, (uint8_t)rise, (uint8_t)vol};
        *s = next;
        c->changed = true;
    } else if (!hal_console_word(line)) {
        printf("ERR unknown: %s\n", line);
        return;
    }
    puts("OK");
}

void console_poll(settings_t *s, console_t *c)
{
    static char line[96];
    static size_t n;
    char ch;
    while (read(STDIN_FILENO, &ch, 1) == 1) {
        if (ch == '\n' || ch == '\r') {
            line[n] = 0;
            if (n) run(line, s, c);
            n = 0;
        } else if (n < sizeof line - 1) line[n++] = ch;
    }
}

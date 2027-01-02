// The Bluetooth messages of PROTOCOL.md, without the Bluetooth. Plain C, so the
// same code runs in the host tests and, over the serial port, in the simulator.
#pragma once
#include "core.h"
#include <stdio.h>

#define LINK_MESSAGE_MAX 180
#define LINK_VERSION 1
enum { OP_HELLO = 1, OP_STATE, OP_TIME, OP_DO, OP_SET, OP_GET, OP_SET_CONTROLS, OP_GET_CONTROLS, OP_SET_ALARM, OP_GET_ALARM,
       OP_SET_ROUTINE, OP_GET_ROUTINE, OP_LIST = 0x10, OP_SEND, OP_FINISH, OP_DELETE, OP_CANCEL, OP_FIRMWARE = 0x18,
       OP_FIRMWARE_FINISH, EV_STATE = 0x40, EV_RECEIVED = 0x50 };
typedef enum { LINK_OK, LINK_UNKNOWN, LINK_BAD, LINK_BUSY, LINK_NO_CARD, LINK_FULL, LINK_CARD_ERROR, LINK_DAMAGED,
               LINK_NOT_PLAYABLE, LINK_REFUSED } link_status_t;

// Messages below OP_LIST: quick, answered by the control loop.
typedef struct { bool changed, time_set; time_t utc; ask_t ask; } link_effect_t;
typedef struct { const char *version; uint32_t free_mb; } link_info_t;
size_t link_control(settings_t *s, const device_t *d, const outputs_t *o, time_t utc, const link_info_t *info,
                    const uint8_t *msg, size_t n, uint8_t reply[LINK_MESSAGE_MAX], link_effect_t *fx);
size_t link_state(const settings_t *s, const device_t *d, const outputs_t *o, time_t utc, uint8_t out[LINK_MESSAGE_MAX]); // event 40

// OP_LIST and above, and the file bytes: slow, for a task of its own.
typedef struct {
    const char *dir; // folder of the recordings
    bool (*card)(void);              // ready to use
    uint64_t (*free_bytes)(void);
    bool (*in_use)(int recording);   // playing now
    void (*send)(const uint8_t *msg, size_t n);
    bool (*fw_begin)(uint32_t size); // firmware
    bool (*fw_write)(const void *p, size_t n);
    bool (*fw_end)(void);            // true if its signature is good
    void (*fw_abort)(void);
} link_io_t;
typedef struct {
    const link_io_t *io;
    FILE *file;
    enum { MOVE_NONE, MOVE_FILE, MOVE_FIRMWARE } kind;
    int number;
    uint32_t size, crc, at, told, synced, bad;
    bool gap;
} link_transfer_t;
void link_transfer_init(link_transfer_t *t, const link_io_t *io);
size_t link_transfer(link_transfer_t *t, const uint8_t *msg, size_t n, uint8_t reply[LINK_MESSAGE_MAX]);
void link_data(link_transfer_t *t, const uint8_t *block, size_t n);
void link_recover(const link_io_t *io); // once after the card is mounted
void link_lost(link_transfer_t *t); // the phone went away
uint32_t link_crc(uint32_t crc, const void *p, size_t n); // start with 0

// The memory card, shared by the player and by transfers from the phone.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#define CARD_DIR "/sd/SOUNDS"
void card_init(void);
bool card_ready(void);               // mounts it if needed
bool card_hold(void);                // ready, and stays mounted until card_release
void card_release(bool good);        // good = false: start the card afresh when nobody holds it
FILE *card_open(int recording);      // holds the card while it is open
void card_close(FILE *f, bool good);
uint64_t card_free(void);

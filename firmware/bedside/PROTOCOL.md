# LowDrift bedside device: Bluetooth messages, version 1

Bluetooth LE, no Wi-Fi, account or server. All numbers are little-endian.

## Service

Service `7a1c0001-5d0e-4b7a-9c52-10d21f700001`. The last byte of the first
group names the characteristic:

| UUID | Use | |
|---|---|---|
| `7a1c0002-...` | messages to the device | write with response |
| `7a1c0003-...` | answers and events from the device | notify |
| `7a1c0004-...` | file and firmware bytes | write without response |

All three need an encrypted, bonded link. A new phone is accepted only in the two
minutes after the knob was held for three seconds; the lamp breathes blue. At any
other time a phone that is not yet paired is disconnected and nothing about it is kept.

## Messages

To the device: `op, tag, payload`. Every message gets one answer: `op + 0x80,
tag, status, payload`. The tag is any number the app likes. A message is at most
180 bytes. Version 1 apps must ignore extra bytes at the end of an answer.

Status: 0 ok, 1 unknown message, 2 bad value, 3 busy, 4 no card, 5 card full,
6 card error, 7 file is damaged, 8 not a playable file, 9 firmware refused.

Sounds: 0 to 9 are the LowDrift sounds in the app's order, 16 to 215 are
recordings 0 to 199, 255 is the built-in alarm tone.

| op | Name | Payload | Answer |
|---|---|---|---|
| 01 | hello | | version u8, recordings u8, alarms u8, steps u8, card free in MB u32, firmware version text |
| 02 | state | | as event 40 |
| 03 | set time | UTC seconds i64, time zone text (POSIX rule) | |
| 04 | do | 1 on, 2 off, 3 wind-down, 4 stop alarm, 5 snooze | |
| 05 | set | field u8, value u16, repeated | |
| 06 | get settings | | volume, cap, light level, kelvin u16, sound, snooze minutes, swap u8 |
| 07 | set controls | sound, depth, airflow, hum, flutter, drift | |
| 08 | get controls | sound | sound, five values |
| 09 | set alarm | number, enabled, days, hour, minute, sunrise minutes, volume, sound | |
| 0A | get alarm | number | as set alarm |
| 0B | set routine | steps of seconds u16, level, volume, kelvin u16, sound | |
| 0C | get routine | | as set routine |
| 10 | list recordings | first number | next number (255 = end), then: number, complete u8, size u32, title length, title |
| 11 | send recording | number, size u32, CRC-32 u32, title (40 bytes at most) | start offset u32 |
| 12 | finish recording | | |
| 13 | delete recording | number | |
| 14 | cancel | | |
| 18 | send firmware | size u32 | start offset u32, always 0 |
| 19 | finish firmware | | then the device restarts |

Fields of `set`: 1 volume, 2 volume cap, 3 light level, 4 kelvin, 5 sound,
6 snooze minutes, 7 swap press and hold. All fields of a message apply, or none.
Days: bit 0 is Sunday; 0 means once.

Events have tag 0:

| op | Name | Payload |
|---|---|---|
| 40 | state | mode, flags, volume, sound, light level, kelvin u16, supply, UTC seconds u32, next alarm u32 |
| 50 | received | offset u32 that the device wants next |

Modes: 0 off, 1 on, 2 wind-down, 3 sunrise, 4 alarm, 5 snooze. Flags: 1 time is
right, 2 pairing open. Event 40 comes within a quarter of a second of any change,
whoever made it.

## Sending a file

1. `send recording`. If this same file (number, size and CRC) was begun before,
   the answer says where to go on.
2. Write blocks of `offset u32, bytes` to the third characteristic. Keep at most
   16 KB ahead of the last `received` event, which comes every 4 KB.
3. If a block goes missing, `received` repeats the offset the device wants. Go
   back to it.
4. `finish recording`. The device reads the whole file back, checks the CRC and
   that it can play it, and only then makes it a recording. This can take half a
   minute for a long file. Until then it cannot be played.

Recordings are AAC-LC, mono, 48 kHz, in ADTS frames, 94 kbps at most. Losing the
link or the power keeps what had arrived (the last 64 KB may be sent again).

Firmware goes the same way with 18 and 19, always from the start. It is accepted
only if it carries the project's signature, and if it does not run for ten
seconds the old one comes back.

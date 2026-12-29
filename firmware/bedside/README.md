# LowDrift bedside device: firmware

First version, for the main board in `hardware/bedside-main-board`. ESP-IDF
5.3.2, plain C. **It has only run in tests and in a simulator, never on a real
board.**

## What works

- On/off, the knob and its press, and the 10 second factory reset with countdown.
- White from 1800 K to 6500 K, fades with no visible steps, wind-down routine.
- Ten alarms with sunrise, snooze and a built-in tone. Daylight saving is
  handled without the phone. An alarm missed by up to 10 minutes because of a
  power cut still rings.
- Power sharing: reads what the USB supply offers and keeps lights and sound
  inside it, sound first. Cuts back if the 5 V rail sags.
- Settings survive a power cut.
- Drivers for the lights, clock chip, amplifier, knob and voltage sensing.

## Not written yet

Bluetooth, the ten LowDrift sounds and recorded sounds (so "on" is silent for
now), memory card, clock face, and firmware updates over Bluetooth. The two
firmware slots for updates are already laid out.

## Layout

| Path | What it is |
|---|---|
| `components/core` | All behaviour, no hardware. Runs on a PC in the tests |
| `main/hal_board.c`, `main/board.h` | The real board's drivers and pin numbers |
| `main/hal_sim.c` | Stands in for the board in the simulator |
| `main/console.c` | Serial commands: `status`, `time`, `tz`, `alarm` |
| `test` | Tests of the core, and a check of pin numbers against the KiCad layout |
| `sim/run.py` | Runs the ESP32-S3 program in QEMU and checks it |

## Test it

    make -C test
    python3 test/check_pins.py

In Espressif's container (`espressif/idf:v5.3.2`), which includes QEMU:

    idf.py -B build -D SDKCONFIG=build/sdkconfig build
    idf.py -B build-sim -D SDKCONFIG=build-sim/sdkconfig \
        -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.sim" build
    (cd build-sim && esptool.py --chip esp32s3 merge_bin --fill-flash-size 16MB -o flash.bin @flash_args)
    python3 sim/run.py

QEMU runs the real ESP32-S3 program, FreeRTOS and flash storage. It has no
light dimming, voltage sensing, I2C or I2S hardware, so `hal_board.c` is
compiled but not exercised. Its first test is the first real board.

## Measure on the first board

- Power of each strip colour (`k_watts` in `light.c`) and of the amplifier
  (`SOUND_FULL_W` in `device.c`). Both are estimates, and the power limit
  depends on them.
- The white mix, with a colour meter.
- Which way the knob turns. If it is backwards, swap the two wires in
  the knob cable.

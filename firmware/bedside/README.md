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
- All ten LowDrift sounds, made on the device with the app's five controls. Same
  seed, same waveform as the app: 41 renders differ by less than -138 dB.
- Recordings from the memory card, looped for ever. The last two seconds are
  blended into the start, so the loop cannot be heard.
- If a recording or the card fails, an alarm falls back to the built-in tone
  and a sleep sound to Basement AC.
- Settings survive a power cut.
- Drivers for the lights, clock chip, amplifier, memory card, knob and voltage
  sensing.

## Not written yet

Bluetooth (so sounds, alarms and recordings can only be set over the serial
console for now), clock face, and firmware updates over Bluetooth. The two
firmware slots for updates are already laid out.

## Recordings

`/SOUNDS/000.AAC` to `199.AAC` on a FAT card: AAC-LC, mono, 48 kHz, as a plain
ADTS `.aac` file. The app will convert whatever the user picks to this, at 94 kbps
at most. Other files are refused, and so is a file whose end is missing. To make
one by hand:

    ffmpeg -i any.mp3 -ac 1 -ar 48000 -c:a aac -b:a 94k 000.aac

## Layout

| Path | What it is |
|---|---|
| `components/core` | All behaviour, no hardware. Runs on a PC in the tests |
| `components/sound` | The LowDrift sounds, AAC decoder, loops and mixing. Also runs on a PC |
| `tools/characters.py` | Copies the sound settings from the app's Swift source. Run it after changing them |
| `main/audio.c` | Chooses what plays, reads recordings ahead, and the fall-backs |
| `main/hal_board.c`, `main/board.h` | The real board's drivers and pin numbers |
| `main/hal_sim.c` | Stands in for the board in the simulator |
| `main/console.c` | Serial commands: `status`, `time`, `tz`, `alarm`, `sound` |
| `test` | Tests of the core, and a check of pin numbers against the KiCad layout |
| `sim/run.py` | Runs the ESP32-S3 program in QEMU and checks it |

## Test it

    make -C test
    python3 test/check_pins.py
    test/compare/run.sh      # against the app's own engine; needs Swift and numpy

The audio files in `test/audio` and `sim/rain.aac` are made from arithmetic. Nothing
here is a recording.

In Espressif's container (`espressif/idf:v5.3.2`), which includes QEMU:

    idf.py -B build -D SDKCONFIG=build/sdkconfig build
    idf.py -B build-sim -D SDKCONFIG=build-sim/sdkconfig \
        -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.sim" build
    (cd build-sim && esptool.py --chip esp32s3 merge_bin --fill-flash-size 16MB -o flash.bin @flash_args)
    python3 sim/run.py
    python3 sim/bench.py     # how much processor time the sounds need

QEMU runs the real ESP32-S3 program, FreeRTOS and flash storage. It has no
light dimming, voltage sensing, I2C, I2S or memory card hardware, so `hal_board.c` is
compiled but not exercised. Its first test is the first real board.

## Processor time

Counted in the simulator, as a share of one of the two cores at 240 MHz. The
chip also waits for memory and for its floating-point unit, which the simulator
does not model, so the second column allows two clocks per instruction.

| | 1 clock | 2 clocks |
|---|---|---|
| One LowDrift sound | 16% | 31% |
| Changing between two of them | 30% | 61% |
| One recording, twice that during the two-second blend | 4% | 9% |

## Measure on the first board

- Processor time: `audio_us` in `status` must stay well under 10,700.
- Loudness: volume 60 should be about 60 dBA at 1 m and volume 100 about 66, by
  calculation (`mixer_gain` in `mixer.c`).

- Power of each strip colour (`k_watts` in `light.c`) and of the amplifier
  (`SOUND_FULL_W` in `device.c`). Both are estimates, and the power limit
  depends on them.
- The white mix, with a colour meter.
- Which way the knob turns. If it is backwards, swap the two wires in
  the knob cable.

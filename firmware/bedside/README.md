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
- Bluetooth LE for the app: clock, lights, sounds, alarms, routine, recordings and
  status. `PROTOCOL.md` describes every message. Hold the knob for three seconds
  to let a new phone pair; the lamp breathes blue and it closes after two minutes.
- Recordings are sent from the phone with progress, and go on where they stopped. A file
  becomes a recording only after the whole of it was read back and checked.
- Firmware updates over Bluetooth, accepted only with the project's signature. If
  the new one does not run for ten seconds, the old one comes back.
- Drivers for the lights, clock chip, amplifier, memory card, knob and voltage
  sensing.

## Not written yet

The app's side of Bluetooth, the clock face, and colours other than white.

Pairing shows no number to compare, because there is no display yet. So within the
two minutes after the knob was held, any phone in range can pair.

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
| `components/link` | The Bluetooth messages and file transfers, without the Bluetooth. Also runs on a PC |
| `main/ble.c` | The radio: who may connect, pair and listen |
| `main/app_link.c`, `main/card.c` | Hand messages to the right task; share the memory card between playing and receiving |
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
    python3 test/check_protocol.py
    test/compare/run.sh      # against the app's own engine; needs Swift and numpy

The audio files in `test/audio` and `sim/rain.aac` are made from arithmetic. Nothing
here is a recording.

The build signs the firmware with `signing_key.pem` in this folder, which git
ignores. Make one once, inside the container:

    espsecure.py generate_signing_key --version 2 signing_key.pem

Keep that file and a copy somewhere safe and private. A device accepts updates only from
the key it was first loaded with. Without it, the only way to update is the USB cable,
and anybody who has it can make firmware the device accepts.

In Espressif's container (`espressif/idf:v5.3.2`), which includes QEMU:

    idf.py -B build -D SDKCONFIG=build/sdkconfig build
    idf.py -B build-sim -D SDKCONFIG=build-sim/sdkconfig \
        -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.sim" build
    (cd build-sim && esptool.py --chip esp32s3 merge_bin --fill-flash-size 16MB -o flash.bin @flash_args)
    python3 sim/run.py
    python3 sim/bench.py     # how much processor time the sounds need

QEMU runs the real ESP32-S3 program, FreeRTOS and flash storage. It has no radio,
light dimming, voltage sensing, I2C, I2S or memory card hardware, so `hal_board.c`
and `ble.c` are compiled but not exercised. Their first test is the first real board.
In the simulator the phone's messages come over the serial port instead, and the
memory card is a FAT file system in spare flash.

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

- Bluetooth: pair two phones, try a third with pairing closed, reconnect in under
  3 seconds, transfer speed, and range beside the metal parts.
- Free memory with two phones connected and a recording playing. By calculation
  about 60 KB is left. The module's extra 8 MB is not used yet.
- Sound during a firmware update: erasing flash stops the program for tens of
  milliseconds, so it may crackle.
- Processor time: `audio_us` in `status` must stay well under 10,700.
- Loudness: volume 60 should be about 60 dBA at 1 m and volume 100 about 66, by
  calculation (`mixer_gain` in `mixer.c`).

- Power of each strip colour (`k_watts` in `light.c`) and of the amplifier
  (`SOUND_FULL_W` in `device.c`). Both are estimates, and the power limit
  depends on them.
- The white mix, with a colour meter.
- Which way the knob turns. If it is backwards, swap the two wires in
  the knob cable.

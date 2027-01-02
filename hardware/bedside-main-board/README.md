# LowDrift bedside device: main board, revision A

KiCad 7 project for the board inside the LowDrift bedside device. Nothing has
been built or ordered yet. This is a design for review.

| File | What it is |
|---|---|
| `lowdrift-bedside-main.kicad_pro` | Open this in KiCad 7 or later |
| `lowdrift-bedside-main.kicad_sch`, `.kicad_pcb` | Schematic and layout |
| `LowDrift.kicad_sym`, `LowDrift.pretty`, `LowDrift.3dshapes` | Parts that KiCad's own libraries lack, or lack a 3D file for. The 3D files are plain blocks at datasheet size |
| `schematic.pdf` | Schematic, one A2 sheet in ten blocks |
| `parts-list.csv` | Parts list |
| `simulation/` | ngspice models and a plot of the results |

## What is on it

- USB-C input with surge clamp, then a TPS25200 electronic fuse (about 2.7 A).
- TPS61088 boost converter, 5 V to 11.9 V, for the lights and the amplifier.
- TLV62569 buck converter, 5 V to 3.3 V.
- ESP32-S3-WROOM-1-N16R8. Its antenna hangs over a cut-out in the right edge.
- TAS5805M amplifier driving one 8 ohm speaker from channel A. Channel B goes
  to its own filter and plug (J8), for a tweeter that may be added later.
- Five low-side LED dimming channels for a 12 V common-anode strip.
- RV-8803 clock chip (1.5 ppm) with a CR1220 coin cell.
- microSD socket with switched power.
- Factory reset button at the back edge. Held at power-up, it is also the
  chip's boot button, so firmware can always be reloaded over USB.

## Size

80 x 50 mm, 4 layers, 1.6 mm. Parts reach 7.75 mm above the board and 1.75 mm
below it. The four M3 nuts sit 4 mm in from each corner.

## Connectors

Each plug is a different size, so none fits in the wrong socket. Pin 1 first:

| Ref | Use | Type | Pins |
|---|---|---|---|
| J3 | Speaker | JST XH, 2 | +, - |
| J4 | Lights | JST XH, 6 | 12 V, red, green, blue, cool white, warm white |
| J5 | Clock face | JST PH, 5 | GND, 5 V, 3.3 V, SDA, SCL |
| J6 | Volume knob | JST PH, 6 | 5 V, GND, A, B, switch, GND |
| J7 | On/off | JST PH, 2 | switch, GND |
| J8 | Tweeter, not used yet | JST GH, 2 | +, - |

J8 points up and locks. The other plugs go in from the front edge.

## If a tweeter is added

- 6 ohm or more. The plug is rated for 1 A, which is 6 W into 6 ohms.
- Put a capacitor in series with it, at the tweeter and not on this board. Its
  value depends on the tweeter. It stops low notes and faults from reaching the
  tweeter. For a 6 ohm tweeter split at about 4 kHz in the amplifier, 10 to
  12 uF (film or bipolar, 25 V or more) costs about 1 dB or less at 4 kHz.
- The firmware needs the split between speaker and tweeter, set in the
  amplifier, before channel B plays anything.

## Assembly note

Fit the coin cell before plugging in for the first time, so the clock chip
powers up at the slow rate it needs.

## Firmware must do this

- Read the USB-C current advertisement (`CC1_SENSE`, `CC2_SENSE`) and keep the
  total draw under 2.5 A. In practice that is about 8 W for lights and sound
  together on a 3 A supply, and about 4.5 W on a 1.5 A supply. Above that the
  5 V rail collapses and the controller resets.
- Raise `BOOST_EN` before turning on any light or the amplifier, and give the
  12 V rail 50 ms to settle.
- Turn the amplifier off (`AMP_PDN` low, or mute first) before `BOOST_EN` drops.
- Keep channel B silent until a tweeter is fitted: send zeros in the right half
  of each I2S frame, as the firmware does now.
- Leave IO35, IO36, IO37 and IO45 alone. The module uses the first three for
  its memory, and IO45 sets the flash voltage at power-up.

## Checks run on this revision

- Electrical rules check in KiCad 7.0.11: 0 errors, 0 warnings.
- Layout against schematic netlist: 0 differences, 0 unconnected pads.
- Design rules check: 8 errors and 4 warnings, all accepted. The 8 errors are
  the ring pad of each soldered M3 nut touching its own hole, which is how
  the manufacturer's footprint is drawn. The 4 warnings are printed outline
  marks that run off the board edge.
- Every chip's pin numbers were compared with its datasheet or with KiCad's own
  current library, and the support parts and limits with the datasheets. That
  check changed four things: MODE on the 12 V converter is now open (tied low,
  it could push the 12 V capacitors' charge back into the 5 V rail on a
  restart), R10 is 220k to suit, and R29 and C29 slow the clock chip's first
  power-up to the rate its maker asks for. A note that the input survives 20 V
  was wrong and is gone.
- Boost converter stability was calculated from datasheet values (phase margin
  about 88 degrees or more), not measured.
- ngspice runs of power-up, load steps, overload, light dimming and both output
  filters. The converter is a simplified model built from datasheet numbers, not
  the maker's own model, so it shows the design is sound on paper and no more.

## To confirm before ordering

- The pad order and common-anode wiring of the LED strip, on the real strip.
- The Grayhill 62S encoder's pin numbers, with a meter, when wiring J6. Its
  datasheet text reads 1 ground, 3 push switch, 4 output B, 5 output A,
  6 +5 V. Pin 2 is probably the other side of the switch.
  It is rated for 5.00 V +/- 0.25 V and the board's 5 V rail can sag below
  that under full load.
- Saturation current of L5 and L6. The figures come from a parts shop and from
  the high-temperature version's datasheet (2 A for a 10% drop, 4.1 A for 30%).
- Clearance for the fitted JST plugs. How far they stick out is an estimate.
- Stock and price of every part.
- Metal within 15 mm of the antenna: two of the board's own nuts and one foot
  screw are about 10 mm away, closer than the module maker advises. Bluetooth
  range should be tested on the first unit.

# Working on Lowdrift

Lowdrift is a free-forever, private, offline iPhone fan/AC noise generator for
sleep and focus. The experience is: open, select a sound, Play, lock the phone.
It is not a DAW. Read the README for the layout and how to test.

## Non-negotiables

- No ads, subscriptions, purchases, accounts, tracking, analytics, servers,
  networking or microphone. Settings stay on the device (UserDefaults).
  `scripts/privacy-audit.sh` must keep passing.
- The only permission is Bluetooth, and only for the optional bedside device
  (`firmware/bedside`):
  - Nothing may create a `CBCentralManager` until the person adds a device. Without
    one, the app behaves and looks as if the feature did not exist, apart from one row
    in Settings.
  - CoreBluetooth is used only in `BluetoothTransport.swift`, only with Lowdrift's own
    service, and only while the app is open.
  - Messages follow `firmware/bedside/PROTOCOL.md`. Change that file, the firmware and
    the app together.
  - A change to what is sent or stored changes `PRIVACY.md` and the in-app policy
    in the same pull request.
- Never put the owner's personal information (name, email, local paths such as
  `/Users/<name>`) in code, comments, commit messages, commit authors or
  trailers, branch names, or PR titles and bodies. PR bodies carry no
  "Requested by" line. `scripts/personal-info-check.sh` must keep passing.
- Swift and SwiftUI with Apple frameworks only; no third-party packages in the
  app.
- One main screen with two native sheets, Customize sound and Settings:
  - The lowercase “lowdrift” wordmark sits at the upper left and a gear at
    the upper right opens Settings. No tabs, onboarding or sleep timer.
  - Settings holds only: which sounds appear on the main screen, favorites,
    the bedside device row, and the on-device Terms of Service and Privacy Policy
    (no web links).
  - Once a bedside device is added, a lamp button beside the gear opens the device
    sheet. Everything about the device lives in that sheet.
  - The Customize sound row has no chevron.
  - Loudness comes from the hardware volume buttons; there is no in-app volume
    slider for the iPhone. The device sheet sets the bedside device's own volume.
- Launch selects the last-used sound (Basement AC on first launch) and stays
  paused. Never start audio the user didn't ask for.
- The ten sounds keep their names and subtitles: Soft Fan, Box Fan,
  Basement AC, Tower Fan, Deep Drift, Ceiling Fan, Window AC,
  Cabin Air, Desk Fan, Bedroom Fan.
- The main screen shows six sounds by default (Soft Fan, Box Fan, Basement AC,
  Tower Fan, Deep Drift, Bedroom Fan). Favorites are pinned to the top with a
  teal heart; the rest are sorted A to Z. A favorite is always shown, and at
  least one sound always stays on the main screen.

## Sound

- Everything is generated live from the PRNG. Never add recordings, pre-rendered
  buffers or loops. Audio files a person sends to their bedside device play only
  there, never in the app, and the app offers no files of its own.
- Depth = spectral warmth/body, Airflow = rush/turbulence texture, Hum = quiet
  motor harmonics.
  - Flutter = blade texture (Smooth ↔ Choppy), Drift = slow natural variation
    (Steady ↔ Wandering). Both sit at 50 by default, meaning the sound's own
    amount.
  - None of the five is a volume control, and they stay independent.
  - Extreme settings stay pleasant: no hiss, whine, pumping or sudden shifts.
- Basement AC is the signature sound: a soft, deep “whoooosh” with a little
  distant mechanical hum.
- Any tuning change must keep the LowdriftKit tests green. Listen with
  `lowdrift-render` before and after.

## Real-time audio rules

`NoiseRenderer.render` and the `AVAudioSourceNode` block must never allocate,
lock, log, do I/O, `await`, touch the main actor or UI, or block. That includes:

- no arrays,
- no stored global or static `let`s read on the audio thread (use computed
  constants),
- no `print`.

Hand values to the audio thread only through the atomic control words, and
interpolate every change.

## Power

- When paused, the engine is stopped: no timers, no polling, no work.
- The decorative waves animate only while the app is in the foreground, sound
  is playing and Reduce Motion is off. They are never an FFT/visualizer.

## UI

- Calm, airy, premium: SF Pro, SF Symbols, generous spacing, 16–20 pt corners,
  subtle shadows, restrained motion.
- Light mode first; dark mode is midnight blue. Use the `Palette` tokens (their
  contrast is unit-tested). Don't hard-code colors.
- Native controls and sheets; Liquid Glass only where the system provides it.
  Legibility comes first.
- Every control needs a VoiceOver label/value, works at the largest Dynamic Type
  sizes, has a large tap target and respects Reduce Motion.

## Versions and releases

- The version is set only in `Config/Version.xcconfig`; never add
  `MARKETING_VERSION` or `CURRENT_PROJECT_VERSION` to a target. Keep
  `CURRENT_PROJECT_VERSION = 1`: Xcode Cloud stamps real build numbers.
- Only Xcode Cloud builds and uploads. Staging and prod promote the build of a
  main commit and never rebuild. See `docs/RELEASING.md`.

## Honesty

Report what was compiled and tested, and on what. Physical-device checks (the
eight-hour locked session, energy profiling, interruptions, routes, remote
controls) count only when they were actually performed on an iPhone.

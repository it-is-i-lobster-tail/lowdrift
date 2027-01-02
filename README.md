# Lowdrift

A free, private, offline fan and air-conditioning sound generator for iPhone.
Open it, pick a sound, tap Play, lock the phone.

- Ten procedurally generated sounds: Soft Fan, Box Fan, Basement AC,
  Tower Fan, Deep Drift, Ceiling Fan, Window AC, Cabin Air, Desk Fan and
  Bedroom Fan. Nothing is a recording or a loop. Every sample is
  generated live from a long-period random number generator and shaped with
  lightweight filters.
- Six sounds on the main screen by default; choose which ones appear in
  Settings (the gear). Favorites are pinned to the top with a heart, and the
  rest are sorted A to Z. Long-press a card to favorite it.
- Five plain-language controls per sound (Depth, Airflow, Hum, Flutter, Drift). They are saved
  on the device, and each sound can be reset on its own.
- Background playback, Lock Screen and Control Center controls, headphone
  buttons, and Shortcuts/Siri (Play, Pause, Play a sound).
- Optional: control the DIY bedside device in `hardware/bedside-main-board` and
  `firmware/bedside` over Bluetooth: light, sound, alarms, wind-down and
  recordings. People without one see a single row in Settings and are never asked
  for anything.
- No ads, accounts, purchases, analytics, network access or microphone, and no
  permissions except Bluetooth if you add a bedside device. See [PRIVACY.md](PRIVACY.md).

## Build and run

Requirements: Xcode 16 or later (built against the current iOS SDK). The app
runs on iOS 17 and later, on iPhone.

1. Open `Lowdrift.xcodeproj`.
2. Choose the **Lowdrift** scheme and an iPhone simulator, then press Run.
3. To run it on your iPhone: select the Lowdrift target, open **Signing &
   Capabilities**, and pick your team. If the default bundle identifier
   `app.lowdrift.Lowdrift` is taken, change it to your own. No other setup,
   accounts, keys or packages are needed. The Background Modes → Audio
   capability is already declared in `Config/Info.plist`.

## Tests

| What | How | Covers |
|---|---|---|
| Sound engine and app logic | `cd LowdriftKit && swift test` (macOS or Linux), or open `LowdriftKit/Package.swift` in Xcode and press ⌘U | Output bounds and non-silence, no clipping/DC/NaN, slider ranges, loudness matching, independence of the controls, Flutter and Drift texture, fades, crossfades, glides, restarts, sustained generation (2 min in Debug, 10 min in Release), no repetition, render cost, persistence, reset, corrupt settings, shown sounds and favorites (defaults, ordering, rules, persistence), playback state machine, interruptions, route loss, retry, palette contrast |
| AVAudioEngine integration | `swift test` on macOS, or the LowdriftKit package in Xcode on an iPhone simulator | The real `AVAudioSourceNode` render block inside a real `AVAudioEngine` (offline manual rendering): stereo and mono outputs, the same signal on every channel, unity gain through the mixer |
| App UI | ⌘U in `Lowdrift.xcodeproj` (the Lowdrift scheme runs LowdriftUITests) | Fresh install opens on Basement AC, paused, with the six default cards A to Z; Settings shows and hides sounds and favorites pin to the top (also by long-press), surviving relaunch; Terms of Service and Privacy Policy open; selecting while paused stays paused; exactly five sliders; edits survive relaunch; Reset affects only that sound |
| Bedside device messages | `make -C firmware/bedside/test link_host`, then `swift test --filter LowdriftDeviceTests` | The app's side of `PROTOCOL.md` against the device's real firmware running on the computer: settings, alarms, wind-down, customized sounds, transfers with lost blocks, a lost link and a closed app, damaged files, updates; the daylight saving rule of every time zone. On macOS also converting WAV, FLAC and AAC files |
| Eight-hour render | `cd LowdriftKit && LOWDRIFT_OVERNIGHT_TEST=1 swift test -c release --filter testOvernightRenderStaysClean` | Eight simulated hours rendered offline: no NaN, peak below the limiter ceiling, minute-to-minute level steady |
| Privacy | `./scripts/privacy-audit.sh` | No network, tracking, recording, purchase or logging APIs in shipped code, Bluetooth in one file only, no other permission keys, empty privacy manifest |
| Personal info | `./scripts/personal-info-check.sh` | The owner's personal information (stored only as hashes) is absent from files, commit messages, commit authors and branch names; commits use noreply emails; no home-directory paths |

CI (`.github/workflows/ci.yml`) runs the package tests on Linux and macOS. It
also builds the app for the iOS Simulator with the newest installed Xcode, checks
the built app's Info.plist, App Intents metadata and linked frameworks, and runs
the UI tests and the AVAudioEngine tests in the simulator (`scripts/ci-ios.sh`).

Releases: Xcode Cloud builds every push to `main` for internal TestFlight
testers; merging `main` into `staging` promotes that same build to external
testers, and merging `staging` into `prod` submits it to the App Store. The
version lives only in `Config/Version.xcconfig`. See
[docs/RELEASING.md](docs/RELEASING.md).

### Listening without the app

`lowdrift-render` writes WAV previews of the real engine:

```sh
cd LowdriftKit
swift run -c release lowdrift-render                      # every sound, 30 s each, into ./previews
swift run -c release lowdrift-render basementAC --seconds 120 --depth 90
swift run -c release lowdrift-render all --speaker        # as heard through the phone's speaker
```

## Needs validation on a physical iPhone

These cannot be proven by automated tests or the simulator. They are pending
acceptance checks until someone actually runs them on a device:

1. **Eight-hour locked-screen session.** Start Basement AC, lock the phone, leave
   it overnight on power and once on battery. Listen for dropouts, seams,
   swells or clicks. Afterwards confirm the app still shows Pause and Now Playing
   is still correct.
2. **Energy.** In Xcode, use Debug Navigator → Energy Impact with the screen
   locked, then Instruments' *Power Profiler* / *Energy Log* over at least an
   hour. Compare against playing a similar-level audio file in another player.
   No battery percentage is claimed until this has been measured.
3. **Interruptions.** A phone call, FaceTime, Siri, an alarm, and another app
   starting audio. Lowdrift should stop, then resume only when iOS says it may
   and only if it was playing.
4. **Routes.** Unplug wired headphones and disconnect AirPods mid-playback (it
   should pause, not move to the speaker). Also try a Bluetooth speaker and
   AirPlay, and switch while playing (sample-rate changes rebuild the engine).
5. **Controls outside the app.** Lock Screen, Control Center, headphone
   play/pause, and Shortcuts (“Play Lowdrift”, “Pause Lowdrift”, “Play Deep
   Drift in Lowdrift”) with the app closed.
6. **Silent switch and Airplane Mode.** Sound continues in Silent Mode. With
   Airplane Mode on, everything works and no permission prompt ever appears.
   (Bluetooth is asked for only on Settings → Bedside device → Look for the Device.)
7. **Listening.** Tune by ear on the phone speaker and on good headphones: the
   presets should be clearly different at matched loudness, with no hiss, whine
   or pumping at any slider setting.
8. **Accessibility.** VoiceOver on every control, the largest Dynamic Type sizes,
   Increase Contrast, Reduce Motion (the waves stay still), and Dark Mode.
9. **Bedside device.** Everything over real Bluetooth: pairing with and without the
   knob held, two phones, reconnecting within 3 seconds, walking away during a
   transfer, pairing again after a factory reset, and an update. The Simulator has no
   Bluetooth, so `BluetoothTransport.swift` is only compiled there.

## How it is built

```
Lowdrift/                 SwiftUI app: one screen, the Customize and Settings sheets, App Intents
  App/                    App entry and the shared environment
  Device/                 The optional bedside device: adding it, and its own sheet
  Views/                  Main screen, cards, sheet, waves, theme
  Intents/                Play, Pause, Play a sound; Siri phrases
  Resources/              Asset catalog (icon, colors, artwork), privacy manifest
Config/Info.plist         Background audio, launch screen
Config/Version.xcconfig   The app's version, for every target
LowdriftKit/              Swift package with everything else
  LowdriftDSP             The procedural sound engine (real-time safe)
  LowdriftCore            Presets, on-device settings, playback state, palette
  LowdriftAudio           AVAudioEngine output, audio session events, Now Playing
  LowdriftDevice          Bedside device: messages, state, transfers, time zone rule
  LowdriftDeviceApple     Bluetooth, and converting audio files for the device
  LowdriftAnalysis        FFT and loudness measurement (tests and tools only)
  LowdriftRender          lowdrift-render command-line tool
scripts/                  CI, privacy audit, icon generator
scripts/release/          Version check, version bump, build lookup for promotion
ci_scripts/               Xcode Cloud: TestFlight tester notes
fastlane/                 Promotion lanes (find a build, beta, App Store); no building
docs/RELEASING.md         Branches, channels, versions and how to release
```

### The sound engine

Each sound is a voice with four layers, all driven by one xoshiro128+ generator
(period 2¹²⁸ − 1):

- **Airflow:** pink-tilted noise through state-variable band-pass and low-pass
  filters, which make the broad rush and its “whoosh” band.
- **Rumble:** separately filtered low noise for the distant HVAC body. It is
  high-passed so there is no uncontrolled sub-bass.
- **Motor:** up to eight quiet harmonics of a low motor tone, plus a narrow
  band of tonal noise. They are sized by their tone-to-noise ratio so that
  “More” never becomes a whine.
- **Microvariation:** very slow, smooth random drift (no LFOs) in brightness,
  level and motor speed.

The controls map to timbre, not volume:

- **Depth** moves the spectrum toward warm and bass-rich.
- **Airflow** changes the turbulence, the density of the rush band and the
  blade texture.
- **Hum** sets how present the motor is.

An analytic loudness model, fitted to ISO 532-1 loudness, sets the output gain
so the presets and slider positions stay at matched perceived loudness. A
headroom cap and a soft limiter keep the output clean. On the phone's built-in
speaker, deep bass the speaker cannot reproduce is removed rather than
overdriving it. At the most extreme Depth settings the headroom cap can leave
Deep Drift and Basement AC up to ~3 phon quieter than the others (~5 phon on
the phone speaker). That is a deliberate choice of clean sound over matched
loudness.

**Real-time rules.** The render callback never allocates, locks, logs, does
I/O or calls into the main thread. Controls cross threads as 32-bit atomic
words. The audio thread picks them up once per callback and interpolates every
change per sample. Starts fade in (1.1 s), pauses fade out (0.6 s), and preset
changes use an equal-power crossfade (1.4 s). After a pause fade the engine is
stopped completely, so a paused Lowdrift uses no CPU.

## Icon

`scripts/make_icons.py` draws the light, dark and tinted app icons and the Now
Playing artwork (requires Pillow and NumPy).

## License

MIT. See [LICENSE](LICENSE).

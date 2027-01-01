# Lowdrift privacy

Lowdrift collects nothing.

- **No data collection.** No analytics, crash reporting, advertising
  identifiers, accounts or sign-in.
- **No network.** The app contains no networking code and makes no network
  requests. It works the same in Airplane Mode.
- **One permission, only if you need it.** iOS asks for Bluetooth when you choose
  Settings → Bedside device → Add, and never before. Without a bedside device the
  app asks for nothing. No microphone, location, contacts, photos, local network
  or tracking prompts. Audio is played, never recorded.
- **Bluetooth goes to your own bedside device and nowhere else.** The app looks only
  for Lowdrift bedside devices and ignores everything else nearby. It uses Bluetooth
  only while it is open. The link is encrypted.
- **No purchases.** Free, with no subscriptions or in-app purchases.
- **On-device settings only.** The last selected sound, each sound's five
  Customize sound values, which sounds appear on the main screen, and which
  sounds are favorites are stored in the app's own `UserDefaults` on the
  iPhone. They are removed when the app is deleted, and are never transmitted
  except to your own bedside device, if you add one.
- **If you add a bedside device:**
  - The app sends it the time and time zone rule, and your alarms, wind-down steps,
    light and sound choices and Customize sound values. They are stored on the device
    so that it works without the phone.
  - The app remembers which device you added and which Customize sound values it
    has sent, in `UserDefaults`.
  - Audio files: the app reads only a file you pick, converts it on the iPhone, and
    sends the copy to the device. The copy on the iPhone is deleted once it is sent or
    cancelled. The file's name is sent too, as the recording's title. The title can
    be changed first.
  - Anyone whose phone is paired with the device can see and change what is stored on it.
  - Holding the device's reset button for ten seconds erases its settings, alarms and
    paired phones. Recordings stay until they are deleted in the app or the memory
    card is erased.
  - The device has no microphone or camera, does not use Wi-Fi, and reports nothing to
    anyone.

The app shows the same promise in Settings → Legal → Privacy Policy, alongside the
Terms of Service. Both are bundled text (`Lowdrift/Views/LegalDocumentView.swift`),
so nothing is loaded from the web.

## App Store privacy disclosure

- Data Used to Track You: **None**
- Data Linked to You: **None**
- Data Not Linked to You: **None** (“Data Not Collected”)

The bundled privacy manifest (`Lowdrift/Resources/PrivacyInfo.xcprivacy`)
declares no tracking, no tracking domains and no collected data. It lists one
required-reason API: `UserDefaults` (reason `CA92.1`, the app's own
settings). Nothing above changes this disclosure: what goes to the user's own device
never reaches the developer or anyone else.

`scripts/privacy-audit.sh` checks this in CI. It fails if shipped code uses
networking, tracking, location, recording, purchase or logging APIs, or uses
Bluetooth anywhere but in the one file that talks to the bedside device. It also
fails if `Info.plist` requests any permission other than Bluetooth, if the app could use
Bluetooth in the background or act as a Bluetooth accessory, or if the project gains
entitlements or third-party packages.

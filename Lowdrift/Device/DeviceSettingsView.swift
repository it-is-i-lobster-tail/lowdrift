import LowdriftDevice
import SwiftUI

/// Limits, buttons, update and removal. Also what Settings → Bedside device opens
/// once there is a device.
struct DeviceSettingsView: View {
    let manager: DeviceManager
    let device: BedsideDevice
    @State private var isAskingToUpdate = false

    var body: some View {
        Form {
            if device.link == .ready {
                Section {
                    DeviceSlider(title: "Loudest volume", low: "Silent", high: "Loud", range: 0 ... 100, spoken: { "\($0) percent" },
                                 value: Binding(get: { device.settings.volumeCap }, set: { new in device.update { $0.volumeCap = new } }))
                } footer: {
                    Text("The knob and the app can't go above this. Alarms have their own volume.")
                }
                Section("Alarm buttons") {
                    Picker("Press the knob to", selection: Binding(get: { device.settings.pressSnoozes }, set: { new in device.update { $0.pressSnoozes = new } })) {
                        Text("Stop").tag(false)
                        Text("Snooze").tag(true)
                    }
                    Stepper("Snooze for \(device.settings.snoozeMinutes) min", value: Binding(get: { device.settings.snoozeMinutes }, set: { new in device.update { $0.snoozeMinutes = new } }), in: 1 ... 60)
                }
                .foregroundStyle(Theme.primaryText)
                about
                Section { RemoveDeviceButton(manager: manager) }
            } else {
                DeviceLinkSection(manager: manager, device: device)
            }
        }
        .navigationTitle("Device settings")
        .navigationBarTitleDisplayMode(.inline)
        .deviceFailure(device)
    }

    @ViewBuilder private var about: some View {
        Section {
            LabeledContent("Version", value: device.info?.firmware ?? "")
            if device.hasCard, let free = device.info?.freeMegabytes {
                LabeledContent("Free on the card", value: (Int64(free) * 1_048_576).formatted(.byteCount(style: .file)))
            }
            if let transfer = device.transfer, transfer.isFirmware {
                switch transfer.phase {
                case let .failed(error): Text(error.message)
                case .checking: ProgressView { Text("Checking the update…") }
                default: ProgressView(value: transfer.fraction) { Text("Updating. Keep the app open.") }
                }
            } else if let update = manager.update {
                Button("Update to \(update.version)") { isAskingToUpdate = true }
                    .disabled(manager.isBusy)
                    .confirmationDialog("Update the bedside device?", isPresented: $isAskingToUpdate, titleVisibility: .visible) {
                        Button("Update") { Task { await device.update(to: update) } }
                    } message: {
                        Text("It takes a few minutes, then the device restarts. Keep the app open and the device plugged in. Alarms and recordings stay.")
                    }
            }
        } header: {
            Text("About")
        }
        .foregroundStyle(Theme.primaryText)
    }
}

import LowdriftCore
import LowdriftDevice
import SwiftUI

/// The bedside device's own sheet, opened with the lamp button that appears once a
/// device was added.
struct DeviceSheet: View {
    let manager: DeviceManager
    let device: BedsideDevice

    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            Form {
                if device.link == .ready {
                    DeviceNowSection(device: device)
                    DeviceLightSection(device: device)
                    DeviceSoundSection(device: device)
                    Section {
                        NavigationLink {
                            AlarmsView(device: device)
                        } label: {
                            LabeledContent("Alarms", value: nextAlarm)
                        }
                        .accessibilityIdentifier("device.alarms")
                        NavigationLink {
                            WindDownView(device: device)
                        } label: {
                            LabeledContent("Wind-down", value: windDownLength)
                        }
                        .accessibilityIdentifier("device.windDown")
                        NavigationLink {
                            RecordingsView(manager: manager, device: device)
                        } label: {
                            LabeledContent("Recordings", value: recordings)
                        }
                        .accessibilityIdentifier("device.recordings")
                        NavigationLink("Device settings") {
                            DeviceSettingsView(manager: manager, device: device)
                        }
                        .accessibilityIdentifier("device.settings")
                    }
                } else {
                    DeviceLinkSection(manager: manager, device: device)
                }
            }
            .navigationTitle("Bedside device")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .topBarTrailing) {
                    Button { dismiss() } label: { Image(systemName: "xmark").font(.body.weight(.semibold)) }
                        .accessibilityLabel("Close")
                        .accessibilityIdentifier("closeDevice")
                }
            }
            .deviceFailure(device)
        }
        .tint(Theme.accent)
        .presentationDragIndicator(.visible)
    }

    private var nextAlarm: String {
        guard let next = device.state?.nextAlarm else { return "None set" }
        return next.formatted(.dateTime.weekday(.abbreviated).hour().minute())
    }

    private var windDownLength: String { "\(device.windDown.reduce(0) { $0 + $1.minutes }) min" }

    private var recordings: String {
        if manager.isBusy { return "Sending…" }
        return "\((device.recordings ?? []).filter(\.isComplete).count)"
    }
}

/// While there is no link: what is happening, and what to do about it.
struct DeviceLinkSection: View {
    let manager: DeviceManager
    let device: BedsideDevice

    var body: some View {
        Section {
            if case let .problem(problem) = device.link {
                Text(problem.message).foregroundStyle(Theme.primaryText)
                Button("Try Again") { device.connect() }
            } else {
                HStack(spacing: 12) {
                    ProgressView()
                    Text("Connecting…").foregroundStyle(Theme.primaryText)
                }
                .accessibilityElement(children: .combine)
            }
        } footer: {
            Text("The device must be plugged in and in the same room. Its alarms and buttons work without the iPhone.")
        }
        Section { RemoveDeviceButton(manager: manager) }
    }
}

private struct DeviceNowSection: View {
    let device: BedsideDevice

    var body: some View {
        Section {
            VStack(alignment: .leading, spacing: 4) {
                Text(title).font(.title2.weight(.semibold)).foregroundStyle(Theme.primaryText)
                Text(detail).font(.subheadline).foregroundStyle(Theme.secondaryText)
            }
            .padding(.vertical, 4)
            .accessibilityElement(children: .combine)
            .accessibilityIdentifier("device.now")

            switch device.state?.mode ?? .off {
            case .alarm:
                action("Stop Alarm", "stop.circle", .stopAlarm)
                action("Snooze \(device.settings.snoozeMinutes) Minutes", "zzz", .snooze)
            case .snooze:
                action("Stop Alarm", "stop.circle", .stopAlarm)
            case .off:
                action("Turn On", "power", .on)
                action("Start Wind-down", "moon.stars", .windDown)
            case .on, .sunrise:
                action("Turn Off", "power", .off)
                action("Start Wind-down", "moon.stars", .windDown)
            case .windDown:
                action("Turn Off", "power", .off)
            }
        } footer: {
            if device.state?.clockIsRight == false {
                Text("The device's clock isn't set, so alarms can't ring at the right time. Close and open Lowdrift to set it again.")
            }
        }
    }

    private func action(_ title: String, _ symbol: String, _ action: BedsideDevice.Action) -> some View {
        Button {
            Task { await device.perform(action) }
        } label: {
            Label(title, systemImage: symbol).frame(minHeight: 30)
        }
        .accessibilityIdentifier("device.action.\(action)")
    }

    private var title: String {
        switch device.state?.mode ?? .off {
        case .off: return "Off"
        case .on: return "On"
        case .windDown: return "Winding down"
        case .sunrise: return "Sunrise"
        case .alarm: return "Alarm"
        case .snooze: return "Snoozing"
        }
    }

    private var detail: String {
        switch device.state?.mode ?? .off {
        case .on: return "Playing \(device.title(of: device.settings.sound))"
        case .sunrise, .off, .windDown, .alarm, .snooze:
            guard let next = device.state?.nextAlarm else { return "No alarm is set" }
            return "Next alarm \(next.formatted(.dateTime.weekday(.wide).hour().minute()))"
        }
    }
}

private struct DeviceLightSection: View {
    let device: BedsideDevice

    var body: some View {
        Section("Light") {
            DeviceSlider(title: "Brightness", low: "Off", high: "Bright", range: 0 ... 100, spoken: { "\($0) percent" },
                         value: Binding(get: { device.settings.lightLevel }, set: { new in device.update { $0.lightLevel = new } }))
            DeviceSlider(title: "Warmth", low: "Candle", high: "Daylight", range: DeviceSettings.kelvinRange, step: 50, spoken: { "\($0) kelvin" },
                         value: Binding(get: { device.settings.kelvin }, set: { new in device.update { $0.kelvin = new } }))
        }
    }
}

private struct DeviceSoundSection: View {
    let device: BedsideDevice

    var body: some View {
        Section("Sound") {
            DeviceSoundPicker(title: "Plays", device: device, hasTone: false,
                              sound: Binding(get: { device.settings.sound }, set: { new in device.update { $0.sound = new } }))
            DeviceSlider(title: "Volume", low: "Silent", high: "Loud", range: 0 ... max(1, device.settings.volumeCap), spoken: { "\($0) percent" },
                         value: Binding(get: { device.settings.volume }, set: { new in device.update { $0.volume = new } }))
        }
    }
}

/// A LowDrift sound or one of the recordings on the device.
struct DeviceSoundPicker: View {
    let title: String
    let device: BedsideDevice
    let hasTone: Bool
    @Binding var sound: DeviceSound

    var body: some View {
        Picker(title, selection: $sound) {
            if hasTone { Text("Alarm tone").tag(DeviceSound.alarmTone) }
            Section("Lowdrift sounds") {
                ForEach(Preset.alphabetical(Preset.allCases)) { Text($0.name).tag(DeviceSound.preset($0)) }
            }
            if !numbers.isEmpty {
                Section("Recordings") {
                    ForEach(numbers, id: \.self) { Text(device.title(of: .recording($0))).tag(DeviceSound.recording($0)) }
                }
            }
        }
        .foregroundStyle(Theme.primaryText)
    }

    /// The chosen one stays in the list even when its file is gone.
    private var numbers: [Int] {
        var numbers = (device.recordings ?? []).filter(\.isComplete).map(\.id)
        if case let .recording(number) = sound, !numbers.contains(number) { numbers.append(number) }
        return numbers
    }
}

struct DeviceSlider: View {
    let title: String
    let low: String
    let high: String
    let range: ClosedRange<Int>
    var step = 1
    let spoken: (Int) -> String
    @Binding var value: Int

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            Text(title).foregroundStyle(Theme.primaryText).accessibilityHidden(true)
            Slider(value: Binding(get: { Double(min(max(value, range.lowerBound), range.upperBound)) }, set: { value = Int($0.rounded()) }),
                   in: Double(range.lowerBound) ... Double(range.upperBound), step: Double(step)) { Text(title) }
                .accessibilityValue(spoken(value))
            HStack {
                Text(low)
                Spacer()
                Text(high)
            }
            .font(.footnote)
            .foregroundStyle(Theme.secondaryText)
            .accessibilityHidden(true)
        }
        .padding(.vertical, 4)
    }
}

struct RemoveDeviceButton: View {
    let manager: DeviceManager
    @State private var isAsking = false
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        Button("Remove From This iPhone", role: .destructive) { isAsking = true }
            .accessibilityIdentifier("device.remove")
            .confirmationDialog("Remove the bedside device?", isPresented: $isAsking, titleVisibility: .visible) {
                Button("Remove", role: .destructive) { manager.remove() }
            } message: {
                Text("The device keeps its alarms and recordings. To erase them too, hold its reset button for ten seconds. To pair again later, first forget LowDrift in Settings → Bluetooth.")
            }
    }
}

extension View {
    /// What the device refused, once, as an alert.
    func deviceFailure(_ device: BedsideDevice) -> some View {
        alert("Bedside device", isPresented: Binding(get: { device.failure != nil }, set: { if !$0 { device.failure = nil } }), presenting: device.failure) { _ in
            Button("OK") {}
        } message: { Text($0.message) }
    }
}

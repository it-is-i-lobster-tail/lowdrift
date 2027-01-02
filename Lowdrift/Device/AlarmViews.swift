import LowdriftDevice
import SwiftUI

/// The device's alarms. They ring without the iPhone.
struct AlarmsView: View {
    let device: BedsideDevice
    @State private var editing: DeviceAlarm?

    var body: some View {
        Form {
            Section {
                ForEach(device.usedAlarms) { alarm in
                    HStack {
                        Button { editing = alarm } label: {
                            VStack(alignment: .leading, spacing: 2) {
                                Text(alarm.timeText).font(.title2).foregroundStyle(alarm.isOn ? Theme.primaryText : Theme.secondaryText)
                                Text("\(alarm.daysText), \(device.title(of: alarm.sound))").font(.subheadline).foregroundStyle(Theme.secondaryText)
                            }
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .accessibilityHint("Changes this alarm.")
                        .accessibilityIdentifier("alarm.\(alarm.id)")
                        Toggle("Alarm at \(alarm.timeText)", isOn: Binding(get: { alarm.isOn }, set: { on in
                            var changed = alarm
                            changed.isOn = on
                            Task { await device.save(changed) }
                        }))
                        .labelsHidden()
                        .tint(Theme.accent)
                    }
                }
                .onDelete { places in
                    let ids = places.map { device.usedAlarms[$0].id }
                    Task { for id in ids { await device.deleteAlarm(id) } }
                }
                if let new = device.newAlarm {
                    Button { editing = new } label: { Label("Add Alarm", systemImage: "plus") }
                        .accessibilityIdentifier("alarm.add")
                }
            } footer: {
                Text(device.newAlarm == nil ? "The device holds ten alarms. Delete one to add another." : "Alarms are stored on the device and ring even if your iPhone is off or away. After a longer power cut, check that the device is on again.")
            }
        }
        .navigationTitle("Alarms")
        .navigationBarTitleDisplayMode(.inline)
        .sheet(item: $editing) { AlarmEditor(device: device, alarm: $0, isNew: device.alarms.first { [id = $0.id] in $0.id == id }?.isEmpty ?? true) }
        .deviceFailure(device)
    }
}

private struct AlarmEditor: View {
    let device: BedsideDevice
    @State var alarm: DeviceAlarm
    let isNew: Bool
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            Form {
                DatePicker("Time", selection: $alarm.time, displayedComponents: .hourAndMinute)
                    .datePickerStyle(.wheel)
                    .labelsHidden()
                    .frame(maxWidth: .infinity)
                Section("Repeat") {
                    ForEach(DeviceAlarm.week, id: \.self) { day in
                        Button {
                            if !alarm.weekdays.insert(day).inserted { alarm.weekdays.remove(day) }
                        } label: {
                            HStack {
                                Text(Calendar.current.weekdaySymbols[day - 1]).foregroundStyle(Theme.primaryText)
                                Spacer()
                                if alarm.weekdays.contains(day) { Image(systemName: "checkmark").foregroundStyle(Theme.accent).accessibilityHidden(true) }
                            }
                        }
                        .accessibilityAddTraits(alarm.weekdays.contains(day) ? .isSelected : [])
                    }
                }
                Section {
                    Picker("Sunrise", selection: $alarm.sunriseMinutes) {
                        ForEach(Array(Set([0, 5, 10, 15, 20, 30, 45, 60, alarm.sunriseMinutes])).sorted(), id: \.self) {
                            Text($0 == 0 ? "None" : "\($0) min before").tag($0)
                        }
                    }
                    DeviceSoundPicker(title: "Sound", device: device, hasTone: true, sound: $alarm.sound)
                    DeviceSlider(title: "Volume", low: "Silent", high: "Loud", range: 0 ... 100, spoken: { "\($0) percent" }, value: $alarm.volume)
                } footer: {
                    Text("If a recording can't be played, the alarm tone rings instead. With volume at silent, only the light wakes you.")
                }
                .foregroundStyle(Theme.primaryText)
                if !isNew {
                    Button("Delete Alarm", role: .destructive) {
                        dismiss()
                        Task { await device.deleteAlarm(alarm.id) }
                    }
                }
            }
            .navigationTitle(isNew ? "New alarm" : "Alarm")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button("Cancel") { dismiss() } }
                ToolbarItem(placement: .confirmationAction) {
                    Button("Save") {
                        alarm.isOn = true
                        dismiss()
                        Task { await device.save(alarm) }
                    }
                    .accessibilityIdentifier("alarm.save")
                }
            }
        }
        .tint(Theme.accent)
    }
}

private extension DeviceAlarm {
    /// Weekdays in the order of the person's calendar.
    static var week: [Int] { (0 ..< 7).map { (Calendar.current.firstWeekday - 1 + $0) % 7 + 1 } }

    /// On a fixed day without a clock change, so that every time exists.
    var time: Date {
        get { Calendar.current.date(from: DateComponents(year: 2027, month: 1, day: 15, hour: hour, minute: minute)) ?? Date() }
        set {
            let parts = Calendar.current.dateComponents([.hour, .minute], from: newValue)
            hour = parts.hour ?? 0
            minute = parts.minute ?? 0
        }
    }

    var timeText: String { time.formatted(date: .omitted, time: .shortened) }

    var daysText: String {
        switch weekdays {
        case []: return "Once"
        case Set(1 ... 7): return "Every day"
        case [2, 3, 4, 5, 6]: return "Weekdays"
        case [1, 7]: return "Weekends"
        default: return Self.week.filter(weekdays.contains).map { Calendar.current.shortWeekdaySymbols[$0 - 1] }.joined(separator: " ")
        }
    }
}

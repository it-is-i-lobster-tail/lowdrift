import LowdriftDevice
import SwiftUI

/// The steps that run one after the other when the knob is pressed at bedtime.
struct WindDownView: View {
    let device: BedsideDevice
    @State private var steps: [WindDownStep] = []
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        Form {
            ForEach($steps) { $step in
                Section("Step \((steps.firstIndex { $0.id == step.id } ?? 0) + 1)") {
                    Stepper("\(step.minutes) minutes", value: $step.minutes, in: 1 ... 480, step: step.minutes < 15 ? 1 : 5)
                    DeviceSlider(title: "Brightness", low: "Off", high: "Bright", range: 0 ... 100, spoken: { "\($0) percent" }, value: $step.lightLevel)
                    DeviceSlider(title: "Warmth", low: "Candle", high: "Daylight", range: DeviceSettings.kelvinRange, step: 50, spoken: { "\($0) kelvin" }, value: $step.kelvin)
                    DeviceSoundPicker(title: "Sound", device: device, hasTone: false, sound: $step.sound)
                    DeviceSlider(title: "Volume", low: "Silent", high: "Loud", range: 0 ... 100, spoken: { "\($0) percent" }, value: $step.volume)
                    if steps.count > 1 {
                        Button("Remove Step", role: .destructive) { steps.removeAll { $0.id == step.id } }
                    }
                }
                .foregroundStyle(Theme.primaryText)
            }
            Section {
                if steps.count < WindDownStep.most {
                    Button { steps.append(steps.last.map { WindDownStep(minutes: $0.minutes, lightLevel: 0, volume: $0.volume, kelvin: $0.kelvin, sound: $0.sound) } ?? WindDownStep()) } label: {
                        Label("Add Step", systemImage: "plus")
                    }
                }
            } footer: {
                Text("Press the knob to start. The device goes from step to step and turns off after the last one.")
            }
        }
        .navigationTitle("Wind-down")
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            ToolbarItem(placement: .confirmationAction) {
                Button("Save") {
                    dismiss()
                    Task { [steps] in await device.save(windDown: steps) }
                }
                .disabled(steps.isEmpty || steps == device.windDown)
                .accessibilityIdentifier("windDown.save")
            }
        }
        .onAppear { if steps.isEmpty { steps = device.windDown } }
        .onChange(of: device.windDown) { old, new in if steps.isEmpty || steps == old { steps = new } }
    }
}

import LowdriftCore
import LowdriftDevice
import SwiftUI

/// Settings → Bedside device, before there is one.
struct AddDeviceView: View {
    let manager: DeviceManager
    let close: () -> Void

    var body: some View {
        Form {
            Section {
                Label("Plug in the bedside device.", systemImage: "1.circle")
                Label("Hold its knob for three seconds. The lamp breathes blue for two minutes.", systemImage: "2.circle")
                Label("Tap Look for the Device.", systemImage: "3.circle")
            } header: {
                Text("Add a bedside device")
            } footer: {
                Text("Lowdrift uses Bluetooth only for this device, and only while the app is open. iOS asks for your permission once.")
            }
            .foregroundStyle(Theme.primaryText)

            if let candidate = manager.candidate {
                pairing(candidate)
            } else {
                looking
            }
        }
        .navigationTitle("Bedside device")
        .navigationBarTitleDisplayMode(.inline)
        .closesSettings(close)
        .onDisappear {
            manager.stopLooking()
            manager.dropCandidate()
        }
        .onChange(of: manager.candidate?.link) { _, link in
            if link == .ready {
                manager.keepCandidate()
                close()
            }
        }
    }

    @ViewBuilder private var looking: some View {
        Section {
            if let problem = manager.lookingProblem {
                Text(problem.message).foregroundStyle(Theme.primaryText)
            } else if manager.isLooking {
                ForEach(manager.found) { found in
                    Button {
                        manager.pair(found.id)
                    } label: {
                        Label(found.name, systemImage: "lamp.table")
                    }
                    .accessibilityHint("Pairs this iPhone with it.")
                    .accessibilityIdentifier("device.found")
                }
                HStack(spacing: 12) {
                    ProgressView()
                    Text("Looking nearby…").foregroundStyle(Theme.secondaryText)
                }
                .accessibilityElement(children: .combine)
            } else {
                Button("Look for the Device") { manager.look() }
                    .accessibilityIdentifier("device.look")
            }
        }
    }

    @ViewBuilder private func pairing(_ candidate: BedsideDevice) -> some View {
        Section {
            if case let .problem(problem) = candidate.link {
                Text(problem.message).foregroundStyle(Theme.primaryText)
                Button("Try Again") { candidate.connect() }
            } else if let failure = candidate.failure {
                Text(failure.message).foregroundStyle(Theme.primaryText)
                Button("Look Again") {
                    manager.dropCandidate()
                    manager.look()
                }
            } else {
                HStack(spacing: 12) {
                    ProgressView()
                    Text("Pairing… If iOS asks, tap Pair.").foregroundStyle(Theme.secondaryText)
                }
                .accessibilityElement(children: .combine)
            }
            Button("Cancel", role: .cancel) { manager.dropCandidate() }
        }
    }
}

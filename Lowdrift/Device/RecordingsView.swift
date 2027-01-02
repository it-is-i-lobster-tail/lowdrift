import LowdriftDevice
import LowdriftDeviceApple
import SwiftUI
import UniformTypeIdentifiers

/// Audio files on the device's memory card, and sending a new one.
struct RecordingsView: View {
    let manager: DeviceManager
    let device: BedsideDevice

    @State private var isPicking = false
    @State private var picked: URL?
    @State private var isNaming = false
    @State private var title = ""

    var body: some View {
        Form {
            if manager.isBusy || isFailed { sending }
            Section {
                ForEach((device.recordings ?? []).filter { $0.isComplete || !manager.isBusy }) { recording in
                    LabeledContent {
                        Text(recording.isComplete ? Int64(recording.size).formatted(.byteCount(style: .file)) : "Not finished")
                    } label: {
                        Text(recording.title.isEmpty ? "Recording \(recording.id + 1)" : recording.title).foregroundStyle(Theme.primaryText)
                    }
                }
                .onDelete { places in
                    let shown = (device.recordings ?? []).filter { $0.isComplete || !manager.isBusy }
                    let ids = places.map { shown[$0].id }
                    Task { for id in ids { await device.deleteRecording(id) } }
                }
                if device.hasCard {
                    Button { isPicking = true } label: { Label("Send an Audio File", systemImage: "plus") }
                        .disabled(manager.isBusy || device.recordings == nil || device.freeRecording == nil)
                        .accessibilityIdentifier("recordings.add")
                } else {
                    Text(DeviceError.noCard.message).foregroundStyle(Theme.primaryText)
                }
            } footer: {
                Text("Pick any audio file in Files that isn't protected. It is converted on your iPhone and sent only to your bedside device, where it plays in a loop. Keep Lowdrift open and nearby until it is sent: a long recording can take many minutes.")
            }
        }
        .navigationTitle("Recordings")
        .navigationBarTitleDisplayMode(.inline)
        .fileImporter(isPresented: $isPicking, allowedContentTypes: [.audio]) { result in
            guard case let .success(url) = result else { return }
            picked = url
            title = url.deletingPathExtension().lastPathComponent
            isNaming = true
        }
        .alert("Name this recording", isPresented: $isNaming) {
            TextField("Name", text: $title)
            Button("Send") { if let picked { manager.send(picked, title: title) } }
            Button("Cancel", role: .cancel) { picked = nil }
        } message: {
            Text("Everyone who uses the bedside device sees this name.")
        }
        .alert("Lowdrift", isPresented: Binding(get: { manager.conversionFailure != nil }, set: { if !$0 { manager.conversionFailure = nil } }), presenting: manager.conversionFailure) { _ in
            Button("OK") {}
        } message: { Text($0.message) }
        .deviceFailure(device)
    }

    private var isFailed: Bool {
        if case .failed = device.transfer?.phase, device.transfer?.isFirmware == false { return true } else { return false }
    }

    @ViewBuilder private var sending: some View {
        Section {
            if let done = manager.conversion {
                ProgressView(value: done) { Text("Converting…") }
            } else if let transfer = device.transfer {
                switch transfer.phase {
                case .sending: ProgressView(value: transfer.fraction) { Text("Sending \(transfer.title)") } currentValueLabel: { Text(transfer.fraction.formatted(.percent.precision(.fractionLength(0)))) }
                case .checking: ProgressView { Text("The device is checking \(transfer.title)") }
                case .waiting: Text("\(transfer.title) goes on when the device is back in reach.")
                case let .failed(error):
                    Text(error.message)
                    if device.hasUnsentRecording { Button("Try Again") { Task { await device.continueTransfer() } } }
                }
            }
            Button(isFailed ? "Dismiss" : "Cancel", role: .cancel) { manager.cancelSending() }
                .accessibilityIdentifier("recordings.cancel")
        }
        .foregroundStyle(Theme.primaryText)
    }
}

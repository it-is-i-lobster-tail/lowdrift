import Foundation
import LowdriftCore
import LowdriftDevice
import LowdriftDeviceApple
import Observation
import UIKit

/// Everything the app does with the optional bedside device. Without one, this only
/// reads one missing setting: nothing here touches Bluetooth before the person
/// taps Look for the Device.
@MainActor
@Observable
final class DeviceManager {
    /// The device that was added, if any.
    private(set) var device: BedsideDevice?
    /// The one being paired in the Add screen. It counts only once it has answered.
    private(set) var candidate: BedsideDevice?
    private(set) var isLooking = false
    /// 0 to 1 while a file is being converted.
    private(set) var conversion: Double?
    var conversionFailure: RecordingConverter.Failure?

    @ObservationIgnored private var candidateID: UUID?
    @ObservationIgnored private var converting: Task<Void, Never>?
    @ObservationIgnored private var isActive = false
    @ObservationIgnored private let store: DeviceStore
    @ObservationIgnored private let settings: SettingsStore
    @ObservationIgnored private let outbox: Outbox
    @ObservationIgnored private let isSimulated: Bool
    private var finder: BluetoothFinder?

    init(storage: KeyValueStorage, settings: SettingsStore, isSimulated: Bool) {
        store = DeviceStore(storage: storage)
        self.settings = settings
        self.isSimulated = isSimulated
        let caches = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask).first ?? FileManager.default.temporaryDirectory
        outbox = Outbox(folder: caches.appendingPathComponent("BedsideTransfer"))
        if let id = store.deviceID { device = make(id) }
        for name in [UIApplication.significantTimeChangeNotification, .NSSystemTimeZoneDidChange] {
            NotificationCenter.default.addObserver(forName: name, object: nil, queue: .main) { [weak self] _ in
                MainActor.assumeIsolated { self?.device?.clockChanged() }
            }
        }
    }

    private func make(_ id: UUID) -> BedsideDevice {
        BedsideDevice(transport: transport(id), store: store, outbox: outbox) { [settings] in settings.controls(for: $0) }
    }

    private func transport(_ id: UUID) -> DeviceTransport {
        #if DEBUG
        if isSimulated { return SimulatedDevice() }
        #endif
        return BluetoothTransport(id: id)
    }

    // MARK: - App life

    /// The link is used only while the app is open.
    func appBecameActive() {
        isActive = true
        device?.connect()
        keepAwakeWhileBusy()
    }

    func appWentToBackground() {
        isActive = false
        stopLooking()
        device?.disconnect()
        UIApplication.shared.isIdleTimerDisabled = false
    }

    /// A phone that locks itself would stop a transfer.
    func keepAwakeWhileBusy() { UIApplication.shared.isIdleTimerDisabled = isBusy && isActive }

    // MARK: - Adding and removing

    struct Found: Identifiable, Equatable {
        let id: UUID
        let name: String
    }

    var found: [Found] {
        guard isLooking else { return [] }
        if isSimulated { return [Found(id: UUID(uuidString: "00000000-0000-0000-0000-000000000001")!, name: "LowDrift")] }
        return (finder?.found ?? []).sorted { $0.signal > $1.signal }.map { Found(id: $0.id, name: $0.name) }
    }

    var lookingProblem: DeviceProblem? { isLooking ? finder?.problem : nil }

    /// iOS asks for permission here, the first time.
    func look() {
        isLooking = true
        guard !isSimulated else { return }
        if finder == nil { finder = BluetoothFinder() }
        finder?.start()
    }

    func stopLooking() {
        guard isLooking else { return }
        isLooking = false
        finder?.stop()
    }

    func pair(_ id: UUID) {
        stopLooking()
        candidateID = id
        candidate = make(id)
        candidate?.connect()
    }

    /// The device answered: from now on it is the person's device.
    func keepCandidate() {
        guard let candidate, let candidateID else { return }
        store.deviceID = candidateID
        device = candidate
        self.candidate = nil
        self.candidateID = nil
        finder = nil
        Task { await candidate.sendCustomizedSounds() }
    }

    func dropCandidate() {
        candidate?.disconnect()
        candidate = nil
        candidateID = nil
    }

    func remove() {
        cancelSending()
        outbox.clear()
        device?.disconnect()
        device = nil
        store.deviceID = nil
    }

    /// After Customize sound was closed.
    func soundsChanged() {
        guard let device, device.link == .ready else { return }
        Task { await device.sendCustomizedSounds() }
    }

    // MARK: - Sending audio files

    var isBusy: Bool { conversion != nil || device?.isTransferring == true }

    func send(_ file: URL, title: String) {
        guard !isBusy, let device, let number = device.freeRecording else { return }
        conversion = 0
        conversionFailure = nil
        converting = Task {
            defer { conversion = nil; converting = nil }
            let isScoped = file.startAccessingSecurityScopedResource()
            defer { if isScoped { file.stopAccessingSecurityScopedResource() } }
            do {
                try outbox.prepare()
                let output = try await RecordingConverter.convert(file, to: outbox.file) { [weak self] done in
                    Task { @MainActor in if self?.conversion != nil { self?.conversion = done } }
                }
                try Task.checkCancellation()
                try outbox.put(.init(number: number, title: title, size: output.size, crc: output.crc))
            } catch {
                outbox.clear()
                if !(error is CancellationError) { conversionFailure = error as? RecordingConverter.Failure ?? .failed }
                return
            }
            Task { await device.continueTransfer() }
        }
    }

    func cancelSending() {
        converting?.cancel()
        if let device, device.transfer != nil { Task { await device.cancelTransfer() } }
    }

    // MARK: - Updates

    /// The update that ships inside the app, if there is one and the device has another version.
    var update: FirmwareImage? {
        guard let installed = device?.info?.firmware, let image = Self.bundled, image.version != installed else { return nil }
        return image
    }

    private static let bundled: FirmwareImage? = Bundle.main.url(forResource: "bedside-firmware", withExtension: "bin")
        .flatMap { try? Data(contentsOf: $0) }.flatMap(FirmwareImage.init)
}

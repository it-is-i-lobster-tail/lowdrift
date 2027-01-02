#if os(Linux) || os(macOS)
import Foundation
@testable import LowdriftCore
@testable import LowdriftDevice
import XCTest

/// Talks to the bedside device's own firmware, running on this computer. Build it with
/// `make -C firmware/bedside/test link_host`, or these tests are skipped. In CI a
/// missing program fails.
@MainActor
final class FirmwareTests: XCTestCase {
    private final class Memory: KeyValueStorage {
        var values: [String: Any] = [:]
        func object(forKey key: String) -> Any? { values[key] }
        func set(_ value: Any?, forKey key: String) { values[key] = value }
        func removeObject(forKey key: String) { values[key] = nil }
    }

    /// The firmware behind two pipes.
    @MainActor
    final class Pipes: DeviceTransport {
        var onEvent: ((TransportEvent) -> Void)?
        var longestBlock = 185
        var isInReach = true
        var sentBlocks = 0
        private(set) var process: Process?
        private let input = Pipe(), output = Pipe()
        private var rest = Data()

        init(_ program: String, card: URL, environment: [String: String] = [:]) throws {
            signal(SIGPIPE, SIG_IGN)
            let process = Process()
            process.executableURL = URL(fileURLWithPath: program)
            process.arguments = [card.path]
            process.environment = ProcessInfo.processInfo.environment.merging(environment) { $1 }
            process.standardInput = input
            process.standardOutput = output
            output.fileHandleForReading.readabilityHandler = { [weak self] handle in
                let data = handle.availableData
                Task { @MainActor in self?.take(data) }
            }
            try process.run()
            self.process = process
        }

        private func take(_ data: Data) {
            rest.append(data)
            while let end = rest.firstIndex(of: 10) {
                let line = String(decoding: rest[rest.startIndex ..< end], as: UTF8.self)
                rest = Data(rest[(end + 1)...])
                guard isInReach, line.hasPrefix("BLE ") else { continue }
                let hex = Array(line.dropFirst(4).utf8)
                var message = Data()
                for i in stride(from: 0, to: hex.count - 1, by: 2) { message.append(UInt8(String(decoding: hex[i ... i + 1], as: UTF8.self), radix: 16)!) }
                onEvent?(.message(message))
            }
        }

        func line(_ text: String) { try? input.fileHandleForWriting.write(contentsOf: Data((text + "\n").utf8)) }
        private func hex(_ data: Data) -> String { data.map { ($0 < 16 ? "0" : "") + String($0, radix: 16) }.joined() }
        func connect() { Task { onEvent?(.connected) } }
        func disconnect() { line("gone") }
        func send(_ message: Data) { if isInReach { line("ble " + hex(message)) } }
        func sendBlock(_ block: Data) -> Bool {
            sentBlocks += 1
            if isInReach { line("blk " + hex(block)) }
            return true
        }
        func outOfReach() { isInReach = false; line("gone"); onEvent?(.disconnected) }
        func back() { isInReach = true; onEvent?(.connected) }
        func stop() {
            output.fileHandleForReading.readabilityHandler = nil
            process?.terminate()
        }
    }

    private var program = ""
    private var folder = URL(fileURLWithPath: "/")
    private var pipes: Pipes!
    private var storage = Memory()

    override func setUp() async throws {
        let root = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        program = root.appendingPathComponent("firmware/bedside/test/link_host").path
        if !FileManager.default.isExecutableFile(atPath: program) {
            if ProcessInfo.processInfo.environment["LOWDRIFT_NEED_FIRMWARE"] != nil { return XCTFail("link_host is not built") }
            throw XCTSkip("link_host is not built")
        }
        // Not the temporary directory: on a Mac its name is longer than the firmware has room for.
        folder = URL(fileURLWithPath: "/tmp/lowdrift-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder.appendingPathComponent("card"), withIntermediateDirectories: true)
    }

    override func tearDown() async throws {
        pipes?.stop()
        try? FileManager.default.removeItem(at: folder)
    }

    private func device(_ environment: [String: String] = [:], controls: @escaping (Preset) -> SoundControls = { $0.defaultControls }) async throws -> BedsideDevice {
        pipes = try Pipes(program, card: folder.appendingPathComponent("card"), environment: environment)
        return await phone(controls: controls)
    }

    private func phone(controls: @escaping (Preset) -> SoundControls = { $0.defaultControls }) async -> BedsideDevice {
        var patience = BedsideDevice.Patience()
        patience.block = 0.3
        let device = BedsideDevice(transport: pipes, store: DeviceStore(storage: storage), outbox: Outbox(folder: folder.appendingPathComponent("outbox")),
                                   patience: patience, controls: controls)
        device.connect()
        await until("connected") { device.link == .ready && device.recordings != nil }
        return device
    }

    private func until(_ what: String, seconds: Double = 10, line: UInt = #line, _ test: () -> Bool) async {
        let end = Date().addingTimeInterval(seconds)
        while !test(), Date() < end { try? await Task.sleep(for: .milliseconds(10)) }
        XCTAssertTrue(test(), what, line: line)
    }

    func testConnectingShowsTheDevice() async throws {
        let start = Date()
        let device = try await device()
        XCTAssertLessThan(Date().timeIntervalSince(start), 3)
        XCTAssertEqual(device.info?.firmware, "1.2.3")
        XCTAssertEqual(device.state?.mode, .off)
        XCTAssertEqual(device.state?.clockIsRight, true, "the app sets the clock")
        XCTAssertEqual(device.settings, DeviceSettings(), "the app's first values are the device's")
        XCTAssertEqual(device.alarms.count, 10)
        XCTAssertTrue(device.usedAlarms.isEmpty)
        XCTAssertFalse(device.windDown.isEmpty)
        XCTAssertEqual(device.recordings, [])
        XCTAssertNil(device.failure)
    }

    func testSettingsReachTheDeviceAndKnobReachesTheApp() async throws {
        let first = try await device()
        first.update { $0.volumeCap = 90 }
        for volume in 30 ... 70 { first.update { $0.volume = volume } } // a slider
        first.update { $0.kelvin = 5000; $0.lightLevel = 12; $0.sound = .preset(.cabinAir); $0.snoozeMinutes = 5; $0.pressSnoozes = true }
        XCTAssertEqual(first.settings.volume, 70, "shown at once")
        first.update { $0.volumeCap = 60 }
        XCTAssertEqual(first.settings.volume, 60)
        first.update { $0.kelvin = 99999 }
        await first.perform(.on)
        await until("on") { first.state?.mode == .on }
        try await Task.sleep(for: .milliseconds(300))
        pipes.line("knob -5")
        await until("knob") { first.settings.volume == 50 }
        XCTAssertNil(first.failure)
        let second = await phone()
        XCTAssertEqual(second.settings, first.settings)
        XCTAssertEqual(second.settings.kelvin, 6500)
        XCTAssertEqual(second.settings.sound, .preset(.cabinAir))
        XCTAssertEqual(second.state?.mode, .on)
    }

    func testAlarmsAndWindDown() async throws {
        let first = try await device()
        var alarm = try XCTUnwrap(first.newAlarm)
        alarm.hour = 6; alarm.minute = 45; alarm.weekdays = [1, 7]; alarm.sound = .preset(.deskFan)
        await first.save(alarm)
        await until("next alarm") { first.state?.nextAlarm != nil }
        let next = try XCTUnwrap(first.state?.nextAlarm), parts = Calendar.current.dateComponents([.weekday, .hour, .minute], from: next)
        XCTAssertEqual(parts.hour, 6); XCTAssertEqual(parts.minute, 45); XCTAssertTrue([1, 7].contains(parts.weekday))
        for _ in 1 ..< 10 { await first.save(try XCTUnwrap(first.newAlarm)) }
        XCTAssertNil(first.newAlarm, "all ten in use")
        await first.deleteAlarm(3)
        XCTAssertEqual(first.newAlarm?.id, 3)
        let steps = [WindDownStep(minutes: 20, lightLevel: 40, volume: 30, kelvin: 2200, sound: .preset(.boxFan)), WindDownStep(minutes: 90, lightLevel: 0, volume: 10, kelvin: 1800, sound: .preset(.deepDrift))]
        await first.save(windDown: steps)
        XCTAssertNil(first.failure)
        var bad = alarm
        bad.hour = 25
        await first.save(bad)
        XCTAssertEqual(first.failure, .badValue)
        XCTAssertEqual(first.alarms.first { $0.id == alarm.id }, alarm, "a refused edit is taken back")
        let second = await phone()
        await until("loaded") { second.windDown == steps }
        XCTAssertEqual(second.alarms, first.alarms)
    }

    func testCustomizedSoundsAreSentOnce() async throws {
        var mine = Preset.boxFan.defaultControls
        mine.depth = 12.4; mine.drift = 99.6
        let first = try await device(controls: { $0 == .boxFan ? mine : $0.defaultControls })
        let sent = try await first.ask(.controls, Data([1]))
        XCTAssertEqual(Array(sent), [1, 12, 65, 30, 50, 100])
        // Another phone changes it. This one didn't change anything since, so that stays.
        try await first.ask(.setControls, Data([1, 1, 2, 3, 4, 5]))
        await first.sendCustomizedSounds()
        let kept = try await first.ask(.controls, Data([1]))
        XCTAssertEqual(Array(kept), [1, 1, 2, 3, 4, 5])
        for (number, preset) in Preset.allCases.enumerated() {
            XCTAssertEqual(preset.soundProfile.rawValue, number, "the device counts sounds in this order")
            if preset != .boxFan {
                let bytes = try await first.ask(.controls, Data([UInt8(number)]))
                XCTAssertEqual(Data(bytes.dropFirst()), preset.defaultControls.deviceBytes, "the device starts with the same values")
            }
        }
    }

    // MARK: - Transfers

    private func put(_ device: BedsideDevice, title: String = "Rain 🌧 on the tent", times: Int = 1, damage: Bool = false) throws -> Data {
        let song = try Data(contentsOf: URL(fileURLWithPath: program).deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("sim/rain.aac"))
        let data = Data((0 ..< times).flatMap { _ in song })
        try device.outbox.prepare()
        try data.write(to: device.outbox.file)
        var crc = CRC32()
        crc.add(data)
        try device.outbox.put(.init(number: try XCTUnwrap(device.freeRecording), title: title, size: data.count, crc: damage ? crc.value ^ 1 : crc.value))
        return data
    }

    private func onCard(_ number: Int) -> Data? { try? Data(contentsOf: folder.appendingPathComponent("card/00\(number).AAC")) }

    func testChecksumIsTheDevices() {
        var crc = CRC32()
        crc.add(Data("123456789".utf8))
        XCTAssertEqual(crc.value, 0xCBF4_3926)
    }

    func testRecordingArrivesWhole() async throws {
        let device = try await device()
        let data = try put(device)
        await device.continueTransfer()
        XCTAssertNil(device.transfer); XCTAssertNil(device.outbox.item, "the copy on the phone is gone")
        XCTAssertEqual(onCard(0), data)
        XCTAssertEqual(device.recordings, [DeviceRecording(id: 0, isComplete: true, size: data.count, title: "Rain 🌧 on the tent")])
        XCTAssertEqual(device.title(of: .recording(0)), "Rain 🌧 on the tent")
        XCTAssertEqual(device.freeRecording, 1)
        await device.deleteRecording(0)
        XCTAssertEqual(device.recordings, [])
    }

    func testLostBlocksAreSentAgain() async throws {
        let device = try await device()
        pipes.line("lose 397")
        let data = try put(device, times: 3), plain = data.count / (pipes.longestBlock - 4)
        await device.continueTransfer()
        XCTAssertNil(device.transfer?.phase)
        XCTAssertEqual(onCard(0), data)
        XCTAssertLessThan(pipes.sentBlocks, plain * 3 / 2, "without sending everything over and over")
    }

    func testTransferGoesOnAfterTheLinkWasLost() async throws {
        let device = try await device()
        let data = try put(device, times: 20)
        let transfer = Task { await device.continueTransfer() }
        await until("half") { (device.transfer?.fraction ?? 0) > 0.5 }
        pipes.outOfReach()
        await transfer.value
        XCTAssertEqual(device.transfer?.phase, .waiting)
        XCTAssertNil(device.failure, "being out of reach is no error")
        XCTAssertNil(onCard(0))
        let before = pipes.sentBlocks
        pipes.back()
        await until("finished", seconds: 30) { device.transfer == nil && device.recordings?.first?.isComplete == true }
        XCTAssertEqual(onCard(0), data)
        XCTAssertLessThan(pipes.sentBlocks - before, data.count / (pipes.longestBlock - 4) * 6 / 10, "only the rest was sent")
    }

    func testTransferGoesOnAfterTheAppWasClosed() async throws {
        let device = try await device()
        let data = try put(device, times: 20)
        let transfer = Task { await device.continueTransfer() }
        await until("some") { (device.transfer?.fraction ?? 0) > 0.3 }
        device.disconnect()
        await transfer.value
        let next = await phone() // a fresh start with the same folder
        await until("finished", seconds: 30) { next.recordings?.first?.isComplete == true }
        XCTAssertEqual(onCard(0), data)
    }

    func testCancelRemovesEverything() async throws {
        let device = try await device()
        _ = try put(device, times: 20)
        let transfer = Task { await device.continueTransfer() }
        await until("some") { (device.transfer?.fraction ?? 0) > 0.2 }
        await device.cancelTransfer()
        await transfer.value
        XCTAssertNil(device.transfer); XCTAssertNil(device.outbox.item)
        await device.loadRecordings()
        XCTAssertEqual(device.recordings, [])
        XCTAssertNil(device.failure)
    }

    func testDamagedRecordingIsRefused() async throws {
        let device = try await device()
        _ = try put(device, damage: true)
        await device.continueTransfer()
        XCTAssertEqual(device.transfer?.phase, .failed(.damaged))
        XCTAssertNil(onCard(0)); XCTAssertNil(device.outbox.item)
        XCTAssertFalse(device.isTransferring)
    }

    func testNoCard() async throws {
        let device = try await device(["NO_CARD": "1"])
        XCTAssertFalse(device.hasCard)
        XCTAssertNil(device.failure)
    }

    private func image() throws -> FirmwareImage {
        var data = Data(count: 200_000)
        data[0] = 0xE9; data[12] = 9
        data.replaceSubrange(32 ..< 36, with: [0x32, 0x54, 0xCD, 0xAB])
        data.replaceSubrange(48 ..< 53, with: Data("2.0.1".utf8))
        return try XCTUnwrap(FirmwareImage(data))
    }

    func testUpdate() async throws {
        let device = try await device()
        let image = try image()
        XCTAssertEqual(image.version, "2.0.1")
        XCTAssertNil(FirmwareImage(Data(count: 1000)))
        await device.update(to: image)
        XCTAssertNil(device.transfer)
    }

    func testRefusedUpdate() async throws {
        let device = try await device(["REFUSE": "1"])
        await device.update(to: try image())
        XCTAssertEqual(device.transfer?.phase, .failed(.firmwareRefused))
    }
}
#endif

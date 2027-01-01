#if DEBUG
import Foundation
@testable import LowdriftCore
@testable import LowdriftDevice
import XCTest

/// The stand-in of the UI tests must be good enough to drive every screen.
@MainActor
final class SimulatedDeviceTests: XCTestCase {
    private final class Memory: KeyValueStorage {
        var values: [String: Any] = [:]
        func object(forKey key: String) -> Any? { values[key] }
        func set(_ value: Any?, forKey key: String) { values[key] = value }
        func removeObject(forKey key: String) { values[key] = nil }
    }

    func testEveryKindOfMessage() async throws {
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        let device = BedsideDevice(transport: SimulatedDevice(), store: DeviceStore(storage: Memory()), outbox: Outbox(folder: folder)) { $0.defaultControls }
        device.connect()
        for _ in 0 ..< 500 where device.recordings == nil { try await Task.sleep(for: .milliseconds(10)) }
        XCTAssertEqual(device.link, .ready)
        XCTAssertEqual(device.settings, DeviceSettings())
        XCTAssertEqual(device.recordings?.map(\.title), ["Rain on the tent"])
        XCTAssertEqual(device.windDown.count, 2)
        await device.perform(.on)
        await device.save(try XCTUnwrap(device.newAlarm))
        try await Task.sleep(for: .milliseconds(200))
        XCTAssertEqual(device.state?.mode, .on)
        XCTAssertNotNil(device.state?.nextAlarm)
        XCTAssertEqual(device.usedAlarms.count, 1)
        let data = Data(repeating: 7, count: 30000)
        try device.outbox.prepare()
        try data.write(to: device.outbox.file)
        try device.outbox.put(.init(number: try XCTUnwrap(device.freeRecording), title: "Two", size: data.count, crc: 0))
        await device.continueTransfer()
        XCTAssertNil(device.transfer)
        XCTAssertEqual(device.recordings?.count, 2)
        XCTAssertNil(device.failure)
    }

    func testDeviceStoreForgets() {
        let memory = Memory(), store = DeviceStore(storage: memory), id = UUID()
        XCTAssertNil(store.deviceID)
        store.deviceID = id
        store.setSentControls(Data([1, 2, 3, 4, 5]), .boxFan)
        XCTAssertEqual(DeviceStore(storage: memory).deviceID, id)
        XCTAssertEqual(DeviceStore(storage: memory).sentControls(.boxFan), Data([1, 2, 3, 4, 5]))
        store.deviceID = nil
        XCTAssertTrue(memory.values.isEmpty, "removing the device leaves nothing behind")
    }

    func testTitles() {
        XCTAssertEqual(DeviceRecording.titleBytes("  Rain \n"), Data("Rain".utf8))
        let long = DeviceRecording.titleBytes(String(repeating: "é", count: 30) + "🌧")
        XCTAssertEqual(String(decoding: long, as: UTF8.self), String(repeating: "é", count: 20), "never half a letter")
    }
}
#endif

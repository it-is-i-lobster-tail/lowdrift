#if DEBUG
import Foundation
import LowdriftCore

/// A stand-in for the bedside device, for the UI tests and for trying the screens in
/// the iOS Simulator, which has no Bluetooth. Not in the released app. The
/// real check of the messages is against the firmware itself (FirmwareTests).
@MainActor
public final class SimulatedDevice: DeviceTransport {
    public var onEvent: ((TransportEvent) -> Void)?
    public let longestBlock = 504

    private var mode: UInt8 = 0
    private var settings: [UInt8: UInt16] = [1: 30, 2: 60, 3: 60, 4: 2700, 5: 2, 6: 9, 7: 0]
    private var alarms = (0 ..< 10).map { Data([UInt8($0), 0, 0, 0, 0, 0, 0, 0]) }
    private var routine = [WindDownStep(minutes: 15, lightLevel: 30, volume: 30, kelvin: 2000), WindDownStep(minutes: 30, lightLevel: 0, volume: 20, kelvin: 1800)].reduce(Data()) { $0 + $1.bytes }
    private var controls = Preset.allCases.map(\.defaultControls.deviceBytes)
    private var recordings: [UInt8: (size: UInt32, title: Data)] = [0: (4_230_000, Data("Rain on the tent".utf8))]
    private var coming: (number: UInt8, size: UInt32, title: Data, got: UInt32)?
    private var isConnected = false

    public init() {}

    public func connect() {
        isConnected = true
        later { $0.onEvent?(.connected) }
    }

    public func disconnect() { isConnected = false }

    private func later(_ work: @escaping @MainActor (SimulatedDevice) -> Void) {
        Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(20))
            if let self, self.isConnected { work(self) }
        }
    }

    private func answer(_ data: Data) { later { $0.onEvent?(.message(data)) } }

    private var state: Data {
        var data = Data([mode, 1, UInt8(settings[1]!), UInt8(settings[5]!), UInt8(settings[3]!)])
        data.append(u16: settings[4]!)
        data.append(3)
        data.append(u32: UInt32(Date().timeIntervalSince1970))
        let next = alarms.filter { $0[1] == 1 }.compactMap { alarm in
            Calendar.current.nextDate(after: Date(), matching: DateComponents(hour: Int(alarm[3]), minute: Int(alarm[4])), matchingPolicy: .nextTime)
        }.min()
        data.append(u32: next.map { UInt32($0.timeIntervalSince1970) } ?? 0)
        return data
    }

    public func send(_ message: Data) {
        let bytes = Data(message), a = Data(bytes.dropFirst(2))
        var status: UInt8 = 0, reply = Data(), changed = false
        switch Op(rawValue: bytes[0]) {
        case .hello:
            reply = Data([1, 200, 10, 8])
            reply.append(u32: 29000)
            reply.append(Data("1.0.0".utf8))
        case .state: reply = state
        case .time, .cancel, .finishFirmware: break
        case .perform:
            mode = [1: 1, 2: 0, 3: 2, 4: 0, 5: 5][a[0]] ?? mode
            changed = true
        case .set:
            for i in stride(from: 0, to: a.count, by: 3) { settings[a[i]] = UInt16(a[i + 1]) | UInt16(a[i + 2]) << 8 }
            changed = true
        case .settings:
            reply = Data([1, 2, 3].map { UInt8(settings[$0]!) })
            reply.append(u16: settings[4]!)
            reply.append(Data([5, 6, 7].map { UInt8(settings[$0]!) }))
        case .setControls: controls[Int(a[0])] = Data(a.dropFirst())
        case .controls: reply = a + controls[Int(a[0])]
        case .setAlarm:
            alarms[Int(a[0])] = a
            changed = true
        case .alarm: reply = alarms[Int(a[0])]
        case .setRoutine: routine = a
        case .routine: reply = routine
        case .list:
            reply = Data([255])
            for (number, recording) in recordings.sorted(by: { $0.key < $1.key }) {
                reply.append(contentsOf: [number, 1])
                reply.append(u32: recording.size)
                reply.append(UInt8(recording.title.count))
                reply.append(recording.title)
            }
        case .send, .firmware:
            var reader = ByteReader(a)
            let number = Op(rawValue: bytes[0]) == .send ? reader.u8() ?? 0 : 0, size = reader.u32() ?? 0
            _ = reader.u32()
            coming = (number, size, reader.rest(), 0)
            reply = Data(count: 4)
        case .finish:
            if let coming { recordings[coming.number] = (coming.size, coming.title) } else { status = 2 }
            coming = nil
        case .delete: recordings[a[0]] = nil
        case nil: status = 1
        }
        answer(Data([bytes[0] | 0x80, bytes[1], status]) + reply)
        if changed { answer(Data([Event.state, 0]) + state) }
    }

    public func sendBlock(_ block: Data) -> Bool {
        guard let was = coming?.got else { return true }
        let now = was + UInt32(block.count - 4)
        coming?.got = now
        if now / 4096 != was / 4096 || now == coming?.size {
            var event = Data([Event.received, 0])
            event.append(u32: now)
            answer(event)
        }
        return true
    }
}
#endif

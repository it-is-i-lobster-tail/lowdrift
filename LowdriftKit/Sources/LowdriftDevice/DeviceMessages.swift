import Foundation
import LowdriftCore

// What the app and the bedside device say to each other: the Swift side of
// firmware/bedside/PROTOCOL.md. Numbers are little-endian.

enum Op: UInt8 {
    case hello = 0x01, state, time, perform, set, settings, setControls, controls, setAlarm, alarm, setRoutine, routine
    case list = 0x10, send, finish, delete, cancel
    case firmware = 0x18, finishFirmware
}

enum Event {
    static let state: UInt8 = 0x40
    static let received: UInt8 = 0x50
}

/// Why something did not work, in words a person can act on.
public enum DeviceError: Error, Equatable, Sendable {
    case disconnected, noAnswer, unknownMessage, badValue, busy, noCard, cardFull, cardError
    case damaged, notPlayable, firmwareRefused, badAnswer

    init?(status: UInt8) {
        switch status {
        case 0: return nil
        case 1: self = .unknownMessage
        case 2: self = .badValue
        case 3: self = .busy
        case 4: self = .noCard
        case 5: self = .cardFull
        case 6: self = .cardError
        case 7: self = .damaged
        case 8: self = .notPlayable
        case 9: self = .firmwareRefused
        default: self = .badAnswer
        }
    }

    public var message: String {
        switch self {
        case .disconnected: return "The bedside device is out of reach."
        case .noAnswer: return "The bedside device didn't answer. Try again."
        case .unknownMessage, .badAnswer: return "This version of the app and the bedside device don't understand each other. Update the app."
        case .badValue: return "The bedside device didn't accept that setting."
        case .busy: return "The bedside device is busy with this recording. Try again in a moment."
        case .noCard: return "There is no memory card in the bedside device."
        case .cardFull: return "The bedside device's memory card is full."
        case .cardError: return "The bedside device's memory card isn't working."
        case .damaged: return "The recording arrived damaged. Send it again."
        case .notPlayable: return "The bedside device can't play this recording."
        case .firmwareRefused: return "The bedside device refused the update. It keeps working as before."
        }
    }
}

/// A sound the device can play.
public enum DeviceSound: Hashable, Sendable {
    case preset(Preset)
    case recording(Int)
    case alarmTone

    static let firstRecording = 16
    public static let recordingCount = 200

    public init?(id: Int) {
        switch id {
        case 0 ..< Preset.allCases.count: self = .preset(Preset.allCases[id])
        case Self.firstRecording ..< Self.firstRecording + Self.recordingCount: self = .recording(id - Self.firstRecording)
        case 255: self = .alarmTone
        default: return nil
        }
    }

    public var id: Int {
        switch self {
        case let .preset(preset): return Preset.allCases.firstIndex(of: preset) ?? 0
        case let .recording(number): return Self.firstRecording + number
        case .alarmTone: return 255
        }
    }
}

/// Event 40: what the device is doing now.
public struct DeviceState: Equatable, Sendable {
    public enum Mode: UInt8, Sendable { case off, on, windDown, sunrise, alarm, snooze }

    public var mode: Mode
    public var clockIsRight: Bool
    public var pairingIsOpen: Bool
    public var volume: Int
    public var sound: DeviceSound
    public var lightLevel: Int
    public var kelvin: Int
    /// 0 when no alarm is set.
    public var nextAlarm: Date?

    init?(_ data: Data) {
        var bytes = ByteReader(data)
        guard let mode = bytes.u8().flatMap(Mode.init(rawValue:)), let flags = bytes.u8(), let volume = bytes.u8(),
              let sound = bytes.u8().flatMap({ DeviceSound(id: Int($0)) }), let level = bytes.u8(), let kelvin = bytes.u16(),
              bytes.u8() != nil, bytes.u32() != nil, let next = bytes.u32()
        else { return nil }
        self.mode = mode
        clockIsRight = flags & 1 != 0
        pairingIsOpen = flags & 2 != 0
        self.volume = Int(volume)
        self.sound = sound
        lightLevel = Int(level)
        self.kelvin = Int(kelvin)
        nextAlarm = next == 0 ? nil : Date(timeIntervalSince1970: TimeInterval(next))
    }
}

public struct DeviceSettings: Equatable, Sendable {
    public static let kelvinRange = 1800 ... 6500

    public var volume = 30
    public var volumeCap = 60
    public var lightLevel = 60
    public var kelvin = 2700
    public var sound: DeviceSound = .preset(.launchDefault)
    public var snoozeMinutes = 9
    /// Off: a press stops the alarm and holding snoozes it. On: the other way round.
    public var pressSnoozes = false

    public init() {}

    init?(_ data: Data) {
        var bytes = ByteReader(data)
        guard let volume = bytes.u8(), let cap = bytes.u8(), let level = bytes.u8(), let kelvin = bytes.u16(),
              let sound = bytes.u8().flatMap({ DeviceSound(id: Int($0)) }), let snooze = bytes.u8(), let swap = bytes.u8()
        else { return nil }
        self.volume = Int(volume)
        volumeCap = Int(cap)
        lightLevel = Int(level)
        self.kelvin = Int(kelvin)
        self.sound = sound
        snoozeMinutes = Int(snooze)
        pressSnoozes = swap != 0
    }

    enum Field: UInt8, CaseIterable { case volume = 1, volumeCap, lightLevel, kelvin, sound, snoozeMinutes, pressSnoozes }

    func value(_ field: Field) -> UInt16 {
        switch field {
        case .volume: return UInt16(volume)
        case .volumeCap: return UInt16(volumeCap)
        case .lightLevel: return UInt16(lightLevel)
        case .kelvin: return UInt16(kelvin)
        case .sound: return UInt16(sound.id)
        case .snoozeMinutes: return UInt16(snoozeMinutes)
        case .pressSnoozes: return pressSnoozes ? 1 : 0
        }
    }

    /// Kept inside what the device accepts, so one odd value never blocks the rest.
    var valid: DeviceSettings {
        var copy = self
        copy.volumeCap = min(max(volumeCap, 0), 100)
        copy.volume = min(max(volume, 0), copy.volumeCap)
        copy.lightLevel = min(max(lightLevel, 0), 100)
        copy.kelvin = min(max(kelvin, Self.kelvinRange.lowerBound), Self.kelvinRange.upperBound)
        copy.snoozeMinutes = min(max(snoozeMinutes, 1), 60)
        if sound == .alarmTone { copy.sound = .preset(.launchDefault) }
        return copy
    }
}

public struct DeviceAlarm: Equatable, Identifiable, Sendable {
    /// Its place on the device, 0 to 9.
    public let id: Int
    public var isOn = false
    /// 1 is Sunday and 7 is Saturday, as in `Calendar`. Empty: once.
    public var weekdays: Set<Int> = []
    public var hour = 0
    public var minute = 0
    public var sunriseMinutes = 0
    public var volume = 0
    public var sound: DeviceSound = .alarmTone

    /// The device has ten places and no "deleted" mark: an alarm that is off, at
    /// midnight, silent and without sunrise is an empty place.
    public var isEmpty: Bool { self == DeviceAlarm(id: id, sound: sound) }

    public init(id: Int, sound: DeviceSound = .alarmTone) {
        self.id = id
        self.sound = sound
    }

    public static func new(id: Int) -> DeviceAlarm {
        var alarm = DeviceAlarm(id: id)
        alarm.isOn = true
        alarm.hour = 7
        alarm.sunriseMinutes = 20
        alarm.volume = 50
        alarm.weekdays = [2, 3, 4, 5, 6]
        return alarm
    }

    init?(_ data: Data) {
        var bytes = ByteReader(data)
        guard let id = bytes.u8(), let on = bytes.u8(), let days = bytes.u8(), let hour = bytes.u8(), let minute = bytes.u8(),
              let sunrise = bytes.u8(), let volume = bytes.u8(), let sound = bytes.u8().flatMap({ DeviceSound(id: Int($0)) })
        else { return nil }
        self.id = Int(id)
        isOn = on != 0
        weekdays = Set((1 ... 7).filter { days & 1 << ($0 - 1) != 0 })
        self.hour = Int(hour)
        self.minute = Int(minute)
        sunriseMinutes = Int(sunrise)
        self.volume = Int(volume)
        self.sound = sound
    }

    var bytes: Data {
        let days = weekdays.filter { (1 ... 7).contains($0) }.reduce(UInt8(0)) { $0 | 1 << ($1 - 1) }
        return Data([UInt8(id), isOn ? 1 : 0, days, UInt8(hour), UInt8(minute), UInt8(sunriseMinutes), UInt8(volume), UInt8(sound.id)])
    }
}

public struct WindDownStep: Equatable, Identifiable, Sendable {
    public static let most = 8

    public let id = UUID()
    public var minutes: Int
    public var lightLevel: Int
    public var volume: Int
    public var kelvin: Int
    public var sound: DeviceSound

    public init(minutes: Int = 15, lightLevel: Int = 30, volume: Int = 25, kelvin: Int = 2000, sound: DeviceSound = .preset(.launchDefault)) {
        self.minutes = minutes
        self.lightLevel = lightLevel
        self.volume = volume
        self.kelvin = kelvin
        self.sound = sound
    }

    public static func == (a: WindDownStep, b: WindDownStep) -> Bool { a.bytes == b.bytes }

    static func steps(_ data: Data) -> [WindDownStep]? {
        var bytes = ByteReader(data), steps: [WindDownStep] = []
        while !bytes.isAtEnd {
            guard let seconds = bytes.u16(), let level = bytes.u8(), let volume = bytes.u8(), let kelvin = bytes.u16(),
                  let sound = bytes.u8().flatMap({ DeviceSound(id: Int($0)) })
            else { return nil }
            steps.append(WindDownStep(minutes: max(1, (Int(seconds) + 30) / 60), lightLevel: Int(level), volume: Int(volume), kelvin: Int(kelvin), sound: sound))
        }
        return steps
    }

    var bytes: Data {
        var data = Data()
        data.append(u16: UInt16(minutes * 60))
        data.append(contentsOf: [UInt8(lightLevel), UInt8(volume)])
        data.append(u16: UInt16(kelvin))
        data.append(UInt8(sound.id))
        return data
    }
}

public struct DeviceRecording: Equatable, Identifiable, Sendable {
    public static let longestTitle = 40

    public let id: Int
    public var isComplete: Bool
    public var size: Int
    public var title: String

    /// Cut to what the device stores, never in the middle of a letter.
    static func titleBytes(_ title: String) -> Data {
        var data = Data()
        for letter in title.trimmingCharacters(in: .whitespacesAndNewlines) {
            let bytes = Data(String(letter).utf8)
            if data.count + bytes.count > longestTitle { break }
            data.append(bytes)
        }
        return data
    }
}

/// "hello": what kind of device this is.
public struct DeviceInfo: Equatable, Sendable {
    public var protocolVersion: Int
    public var freeMegabytes: Int
    public var firmware: String

    init?(_ data: Data) {
        var bytes = ByteReader(data)
        guard let version = bytes.u8(), bytes.u8() != nil, bytes.u8() != nil, bytes.u8() != nil, let free = bytes.u32() else { return nil }
        protocolVersion = Int(version)
        freeMegabytes = Int(free)
        firmware = String(decoding: bytes.rest(), as: UTF8.self)
    }
}

struct ByteReader {
    private var data: Data
    init(_ data: Data) { self.data = data }

    var isAtEnd: Bool { data.isEmpty }
    mutating func u8() -> UInt8? { data.popFirst() }
    mutating func u16() -> UInt16? {
        guard data.count >= 2, let a = u8(), let b = u8() else { return nil }
        return UInt16(a) | UInt16(b) << 8
    }
    mutating func u32() -> UInt32? {
        guard data.count >= 4, let a = u16(), let b = u16() else { return nil }
        return UInt32(a) | UInt32(b) << 16
    }
    mutating func take(_ count: Int) -> Data? {
        guard data.count >= count else { return nil }
        defer { data.removeFirst(count) }
        return Data(data.prefix(count))
    }
    mutating func rest() -> Data { defer { data.removeAll() }; return Data(data) }
}

extension Data {
    mutating func append(u16 value: UInt16) { append(contentsOf: [UInt8(value & 255), UInt8(value >> 8)]) }
    mutating func append(u32 value: UInt32) { append(u16: UInt16(value & 0xFFFF)); append(u16: UInt16(value >> 16)) }
    mutating func append(i64 value: Int64) {
        let bits = UInt64(bitPattern: value)
        append(u32: UInt32(bits & 0xFFFF_FFFF)); append(u32: UInt32(bits >> 32))
    }
}

/// The CRC-32 that zip files use.
public struct CRC32: Sendable {
    private static let table: [UInt32] = (0 ..< 256).map { i in
        (0 ..< 8).reduce(UInt32(i)) { c, _ in c & 1 != 0 ? c >> 1 ^ 0xEDB8_8320 : c >> 1 }
    }
    private var state: UInt32 = ~0

    public init() {}
    public var value: UInt32 { ~state }
    public mutating func add(_ data: Data) {
        let table = Self.table
        for byte in data { state = table[Int((state ^ UInt32(byte)) & 255)] ^ state >> 8 }
    }
}

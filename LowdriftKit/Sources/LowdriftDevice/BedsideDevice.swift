import Foundation
import LowdriftCore
import Observation

/// One bedside device: what it is doing, its settings, and everything the app can
/// ask of it. Values shown are the device's own. An edit shows at once and is
/// taken back if the device doesn't accept it.
@MainActor
@Observable
public final class BedsideDevice {
    public enum Link: Equatable, Sendable {
        /// Not trying: the app is in the background.
        case idle
        case connecting
        /// State and settings are known.
        case ready
        case problem(DeviceProblem)
    }

    public private(set) var link: Link = .idle
    public private(set) var info: DeviceInfo?
    public private(set) var state: DeviceState?
    public private(set) var settings = DeviceSettings()
    public private(set) var alarms: [DeviceAlarm] = []
    public private(set) var windDown: [WindDownStep] = []
    /// Nil until the device was asked.
    public private(set) var recordings: [DeviceRecording]?
    public private(set) var hasCard = true
    public internal(set) var transfer: DeviceTransfer?
    /// The last thing that went wrong, until it is dismissed.
    public var failure: DeviceError?

    @ObservationIgnored let transport: DeviceTransport
    @ObservationIgnored private let store: DeviceStore
    @ObservationIgnored private let controls: (Preset) -> SoundControls
    @ObservationIgnored let outbox: Outbox
    @ObservationIgnored let patience: Patience

    @ObservationIgnored private var waiting: [UInt8: CheckedContinuation<Data, Error>] = [:]
    @ObservationIgnored private var tag: UInt8 = 0
    @ObservationIgnored private var unsent: [DeviceSettings.Field] = []
    @ObservationIgnored private var isSendingSettings = false
    @ObservationIgnored private var session = 0 // counts connections, so late answers of an old one are ignored
    @ObservationIgnored var received: [Int] = []
    @ObservationIgnored let wake = Wake()
    @ObservationIgnored var isMoving = false

    /// How long to wait, in seconds. Short in the tests.
    public struct Patience: Sendable {
        public var answer = 5.0
        /// The first answer also waits for the person to allow pairing.
        public var pairing = 60.0
        /// The device reads a whole recording back before it answers.
        public var checking = 300.0
        public var block = 3.0
        public init() {}
    }

    /// `controls` gives the Customize sound values on this phone.
    public init(transport: DeviceTransport, store: DeviceStore, outbox: Outbox, patience: Patience = Patience(),
                controls: @escaping (Preset) -> SoundControls) {
        self.transport = transport
        self.store = store
        self.outbox = outbox
        self.patience = patience
        self.controls = controls
        transport.onEvent = { [weak self] in self?.handle($0) }
    }

    // MARK: - Link

    public func connect() {
        guard link == .idle || isProblem else { return }
        link = .connecting
        transport.connect()
    }

    public func disconnect() {
        transport.disconnect()
        lost()
        link = .idle
    }

    private var isProblem: Bool { if case .problem = link { return true } else { return false } }

    private func handle(_ event: TransportEvent) {
        switch event {
        case .connected:
            session += 1
            link = .connecting
            let current = session
            Task { await synchronize(current) }
        case .disconnected:
            lost()
            if !isProblem, link != .idle { link = .connecting }
        case let .problem(problem):
            lost()
            link = .problem(problem)
        case .readyForBlocks:
            wake.fire()
        case let .message(data):
            read(data)
        }
    }

    private func lost() {
        session += 1
        let all = waiting
        waiting = [:]
        for answer in all.values { answer.resume(throwing: DeviceError.disconnected) }
        unsent = []
        wake.fire()
    }

    private func synchronize(_ current: Int) async {
        do {
            guard let info = DeviceInfo(try await ask(.hello, patience: patience.pairing)) else { throw DeviceError.badAnswer }
            guard info.protocolVersion == 1 else {
                transport.disconnect()
                link = .problem(.appTooOld)
                return
            }
            self.info = info
            try await setClock()
            try await refreshState()
            guard let settings = DeviceSettings(try await ask(.settings)) else { throw DeviceError.badAnswer }
            self.settings = settings
            guard current == session else { return }
            link = .ready
            try await loadAlarms()
            guard let steps = WindDownStep.steps(try await ask(.routine)) else { throw DeviceError.badAnswer }
            windDown = steps
            await sendCustomizedSounds()
            await loadRecordings()
            await continueTransfer()
        } catch DeviceError.disconnected {
            // The transport is trying again.
        } catch {
            guard current == session else { return }
            failure = error as? DeviceError ?? .badAnswer
        }
    }

    // MARK: - Messages

    @discardableResult
    func ask(_ op: Op, _ payload: Data = Data(), patience seconds: Double? = nil) async throws -> Data {
        var next = tag
        repeat { next = next == 255 ? 1 : next + 1 } while waiting[next] != nil
        tag = next
        let seconds = seconds ?? patience.answer
        let timer = Task { [weak self] in
            try await Task.sleep(for: .seconds(seconds))
            self?.waiting.removeValue(forKey: next)?.resume(throwing: DeviceError.noAnswer)
        }
        defer { timer.cancel() }
        let answer: Data = try await withCheckedThrowingContinuation { continuation in
            waiting[next] = continuation
            transport.send(Data([op.rawValue, next]) + payload)
        }
        guard let status = answer.first else { throw DeviceError.badAnswer }
        if let error = DeviceError(status: status) { throw error }
        return Data(answer.dropFirst())
    }

    private func read(_ message: Data) {
        var bytes = ByteReader(message)
        guard let op = bytes.u8(), let tag = bytes.u8() else { return }
        switch op {
        case Event.state:
            if let new = DeviceState(bytes.rest()) { take(new) }
        case Event.received:
            guard let offset = bytes.u32() else { return }
            received.append(Int(offset))
            wake.fire()
        default:
            waiting.removeValue(forKey: tag)?.resume(returning: bytes.rest())
        }
    }

    private func refreshState() async throws {
        guard let new = DeviceState(try await ask(.state)) else { throw DeviceError.badAnswer }
        take(new)
    }

    private func take(_ new: DeviceState) {
        let alarmsChanged = link == .ready && state.map { $0.nextAlarm != new.nextAlarm } ?? false
        state = new
        // While the person is moving a slider, theirs is the truth.
        if unsent.isEmpty, !isSendingSettings {
            settings.volume = new.volume
            settings.sound = new.sound
            settings.lightLevel = new.lightLevel
            settings.kelvin = new.kelvin
        }
        if alarmsChanged { Task { try? await loadAlarms() } } // rang, or changed from another phone
    }

    /// Does something and reports what went wrong. Being out of reach shows in `link`.
    @discardableResult
    private func attempt(_ work: () async throws -> Void) async -> Bool {
        do {
            try await work()
            return true
        } catch {
            let error = error as? DeviceError ?? .badAnswer
            if error != .disconnected { failure = error }
            return false
        }
    }

    // MARK: - Now

    public enum Action: UInt8, Sendable { case on = 1, off, windDown, stopAlarm, snooze }

    public func perform(_ action: Action) async {
        await attempt { try await ask(.perform, Data([action.rawValue])) }
    }

    /// Time, and the daylight saving rule for the coming years.
    public func setClock() async throws {
        var payload = Data()
        payload.append(i64: Int64(Date().timeIntervalSince1970.rounded()))
        payload.append(Data(TimeZoneRule.text(for: .current).utf8))
        try await ask(.time, payload)
    }

    /// The phone's clock or time zone changed while the app is open.
    public func clockChanged() {
        guard link == .ready else { return }
        Task { await attempt { try await setClock() } }
    }

    // MARK: - Settings

    /// Shows the change at once and sends it. While a message is under way only the
    /// newest values are kept, so a slider never builds up a queue.
    public func update(_ change: (inout DeviceSettings) -> Void) {
        let old = settings
        change(&settings)
        settings = settings.valid
        for field in DeviceSettings.Field.allCases where settings.value(field) != old.value(field) && !unsent.contains(field) { unsent.append(field) }
        if case let .preset(preset) = settings.sound, settings.sound != old.sound { Task { await sendCustomizedSound(preset) } }
        guard !isSendingSettings else { return }
        isSendingSettings = true
        Task {
            while !unsent.isEmpty {
                // The cap first, or a volume above the old one would be refused.
                let fields = unsent
                unsent = []
                var payload = Data()
                for field in fields {
                    payload.append(field.rawValue)
                    payload.append(u16: settings.value(field))
                }
                let sent = await attempt { try await ask(.set, payload) }
                if !sent {
                    unsent = []
                    if let data = try? await ask(.settings), let real = DeviceSettings(data) { settings = real }
                }
            }
            isSendingSettings = false
        }
    }

    // MARK: - Alarms and wind-down

    @ObservationIgnored private var alarmEdits = 0
    @ObservationIgnored private var alarmsBeingSaved = 0

    private func loadAlarms() async throws {
        var all: [DeviceAlarm] = [], edits: Int
        repeat { // again if the person changed one meanwhile: the list would be older than that
            edits = alarmEdits
            all = []
            for number in 0 ..< 10 {
                guard let alarm = DeviceAlarm(try await ask(.alarm, Data([UInt8(number)]))) else { throw DeviceError.badAnswer }
                all.append(alarm)
            }
        } while edits != alarmEdits || alarmsBeingSaved > 0
        alarms = all
    }

    /// The alarms someone made, by time of day.
    public var usedAlarms: [DeviceAlarm] {
        alarms.filter { !$0.isEmpty }.sorted { ($0.hour, $0.minute, $0.id) < ($1.hour, $1.minute, $1.id) }
    }

    /// Nil when all ten are in use.
    public var newAlarm: DeviceAlarm? { alarms.first(where: \.isEmpty).map { .new(id: $0.id) } }

    public func save(_ alarm: DeviceAlarm) async {
        guard let place = alarms.firstIndex(where: { $0.id == alarm.id }) else { return }
        let old = alarms[place]
        alarms[place] = alarm
        alarmEdits += 1
        alarmsBeingSaved += 1
        defer { alarmsBeingSaved -= 1 }
        if case let .preset(preset) = alarm.sound { await sendCustomizedSound(preset) }
        if await !attempt({ try await ask(.setAlarm, alarm.bytes) }), let place = alarms.firstIndex(where: { $0.id == alarm.id }) {
            alarms[place] = old
        }
    }

    public func deleteAlarm(_ id: Int) async { await save(DeviceAlarm(id: id)) }

    public func save(windDown steps: [WindDownStep]) async {
        guard !steps.isEmpty, steps.count <= WindDownStep.most else { return }
        let old = windDown
        windDown = steps
        for case let .preset(preset) in Set(steps.map(\.sound)) { await sendCustomizedSound(preset) }
        if await !attempt({ try await ask(.setRoutine, steps.reduce(Data()) { $0 + $1.bytes }) }) { windDown = old }
    }

    // MARK: - Customized sounds

    /// Sends the sounds that were customized on this phone since they were last
    /// sent. A second phone's own changes are left alone.
    public func sendCustomizedSounds() async {
        for preset in Preset.allCases { await sendCustomizedSound(preset) }
    }

    private func sendCustomizedSound(_ preset: Preset) async {
        let bytes = controls(preset).deviceBytes
        guard bytes != store.sentControls(preset) ?? preset.defaultControls.deviceBytes else { return }
        if await attempt({ try await ask(.setControls, Data([UInt8(DeviceSound.preset(preset).id)]) + bytes) }) {
            store.setSentControls(bytes, preset)
        }
    }

    // MARK: - Recordings

    public func title(of sound: DeviceSound) -> String {
        switch sound {
        case let .preset(preset): return preset.name
        case .alarmTone: return "Alarm tone"
        case let .recording(number):
            let title = recordings?.first { $0.id == number }?.title ?? ""
            return title.isEmpty ? "Recording \(number + 1)" : title
        }
    }

    public func loadRecordings() async {
        do {
            recordings = try await list()
            hasCard = true
        } catch DeviceError.noCard {
            recordings = []
            hasCard = false
        } catch {
            if error as? DeviceError != .disconnected { failure = error as? DeviceError ?? .badAnswer }
        }
    }

    private func list() async throws -> [DeviceRecording] {
        var all: [DeviceRecording] = [], next: UInt8 = 0
        while next != 255 {
            var bytes = ByteReader(try await ask(.list, Data([next])))
            guard let following = bytes.u8(), following > next else { throw DeviceError.badAnswer }
            while !bytes.isAtEnd {
                guard let number = bytes.u8(), let complete = bytes.u8(), let size = bytes.u32(), let length = bytes.u8(),
                      let title = bytes.take(Int(length))
                else { throw DeviceError.badAnswer }
                all.append(DeviceRecording(id: Int(number), isComplete: complete != 0, size: Int(size), title: String(decoding: title, as: UTF8.self)))
            }
            next = following
        }
        return all
    }

    public func deleteRecording(_ id: Int) async {
        // What was using it falls back to a LowDrift sound on the device, by design.
        await attempt { try await ask(.delete, Data([UInt8(id)])) }
        await loadRecordings()
    }
}

/// Lets one task wait until something happens, or for a while.
@MainActor
final class Wake {
    private var waiting: CheckedContinuation<Void, Never>?
    private var fired = false

    func fire() {
        if let waiting {
            self.waiting = nil
            waiting.resume()
        } else {
            fired = true
        }
    }

    /// False if nothing happened in time.
    func wait(seconds: Double) async -> Bool {
        if fired { fired = false; return true }
        var inTime = true
        let timer = Task { [weak self] in
            try await Task.sleep(for: .seconds(seconds))
            guard let self, self.waiting != nil else { return }
            inTime = false
            self.fire()
        }
        await withCheckedContinuation { waiting = $0 }
        timer.cancel()
        return inTime
    }
}

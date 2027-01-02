import Foundation

/// A recording or an update on its way to the device.
public struct DeviceTransfer: Equatable, Sendable {
    public enum Phase: Equatable, Sendable {
        case sending
        /// Everything is there; the device reads it back.
        case checking
        /// Goes on by itself when the device is back in reach.
        case waiting
        case failed(DeviceError)
    }

    public let title: String
    public let isFirmware: Bool
    public var fraction = 0.0
    public var phase = Phase.waiting
}

/// The one recording waiting to be sent, converted and ready. It is kept in a folder
/// until it is sent or cancelled, so a transfer goes on even after the app was closed.
public final class Outbox {
    public struct Item: Codable, Equatable, Sendable {
        public var number: Int
        public var title: String
        public var size: Int
        public var crc: UInt32

        public init(number: Int, title: String, size: Int, crc: UInt32) {
            self.number = number
            self.title = title
            self.size = size
            self.crc = crc
        }
    }

    private let folder: URL
    public var file: URL { folder.appendingPathComponent("recording.aac") }
    private var note: URL { folder.appendingPathComponent("recording.json") }

    /// In the caches: iOS may clear it, and never backs it up.
    public init(folder: URL) { self.folder = folder }

    /// An empty folder to convert into.
    public func prepare() throws {
        clear()
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
    }

    public var item: Item? {
        guard let data = try? Data(contentsOf: note), let item = try? JSONDecoder().decode(Item.self, from: data),
              let handle = try? FileHandle(forReadingFrom: file), let size = try? handle.seekToEnd(), size == UInt64(item.size)
        else { return nil }
        return item
    }

    /// Only now is it an item: a conversion that was cut short leaves none.
    public func put(_ item: Item) throws { try JSONEncoder().encode(item).write(to: note, options: .atomic) }
    public func clear() { try? FileManager.default.removeItem(at: folder) }
}

/// An update for the device, as the firmware build makes it.
public struct FirmwareImage: Sendable {
    public let data: Data
    public let version: String

    /// Nil if it isn't firmware for an ESP32-S3.
    public init?(_ data: Data) {
        let data = Data(data)
        guard data.count > 288, data[0] == 0xE9, data[12] == 9, data[32 ..< 36] == Data([0x32, 0x54, 0xCD, 0xAB]) else { return nil }
        self.data = data
        version = String(decoding: data[48 ..< 80].prefix { $0 != 0 }, as: UTF8.self)
    }
}

extension BedsideDevice {
    private static let window = 16384
    private static let tellEvery = 4096

    /// The next free place for a recording, or nil if all are taken.
    public var freeRecording: Int? {
        let taken = Set((recordings ?? []).map(\.id))
        return (0 ..< DeviceSound.recordingCount).first { !taken.contains($0) }
    }

    /// True while something is being sent, or waits to be.
    public var isTransferring: Bool {
        guard let transfer else { return false }
        if case .failed = transfer.phase { return false }
        return true
    }

    /// A failed transfer that could be tried again.
    public var hasUnsentRecording: Bool { outbox.item != nil }

    /// Sends what is in the outbox, now or when the device is back in reach.
    public func continueTransfer() async {
        guard !isMoving, let item = outbox.item else { return }
        isMoving = true
        defer { isMoving = false }
        if transfer == nil || transfer?.phase != .waiting { transfer = DeviceTransfer(title: item.title, isFirmware: false) }
        guard let handle = try? FileHandle(forReadingFrom: outbox.file) else { return }
        defer { try? handle.close() }
        do {
            var payload = Data([UInt8(item.number)])
            payload.append(u32: UInt32(item.size))
            payload.append(u32: item.crc)
            payload.append(DeviceRecording.titleBytes(item.title))
            let start = try await begin(.send, payload)
            try await move(item.size, from: start) { offset, count in
                try handle.seek(toOffset: UInt64(offset))
                return try handle.read(upToCount: count) ?? Data()
            }
            transfer?.phase = .checking
            try await ask(.finish, patience: patience.checking)
            outbox.clear()
            transfer = nil
            await loadRecordings()
        } catch DeviceError.disconnected {
            transfer?.phase = .waiting
        } catch is CancellationError {
            transfer = nil
        } catch {
            let error = error as? DeviceError ?? .badAnswer
            // These won't get better by trying again.
            if [.damaged, .notPlayable, .badValue].contains(error) { outbox.clear() }
            transfer?.phase = .failed(error)
            await loadRecordings()
        }
    }

    public func cancelTransfer() async {
        guard let current = transfer, !current.isFirmware else { return }
        let number = outbox.item?.number
        outbox.clear()
        transfer = nil
        wake.fire()
        _ = try? await ask(.cancel)
        if let number { _ = try? await ask(.delete, Data([UInt8(number)])) } // the part that had arrived
        await loadRecordings()
    }

    /// Updates the device. It restarts when it has accepted the update.
    public func update(to image: FirmwareImage) async {
        guard !isMoving, !isTransferring else { return }
        isMoving = true
        defer { isMoving = false }
        transfer = DeviceTransfer(title: image.version, isFirmware: true)
        do {
            var payload = Data()
            payload.append(u32: UInt32(image.data.count))
            let start = try await begin(.firmware, payload)
            try await move(image.data.count, from: start) { offset, count in image.data[offset ..< offset + count] }
            transfer?.phase = .checking
            try await ask(.finishFirmware, patience: patience.checking)
            transfer = nil
        } catch {
            transfer?.phase = .failed(error as? DeviceError ?? .badAnswer)
        }
    }

    private func begin(_ op: Op, _ payload: Data) async throws -> Int {
        received = []
        var answer = ByteReader(try await ask(op, payload))
        guard let start = answer.u32() else { throw DeviceError.badAnswer }
        return Int(start)
    }

    private func move(_ size: Int, from start: Int, read: (Int, Int) throws -> Data) async throws {
        let most = max(20, transport.longestBlock) - 4
        var heard = start, next = start, silence = 0
        transfer?.phase = .sending
        func show() { transfer?.fraction = Double(heard) / Double(max(1, size)) }
        show()
        while heard < size {
            guard transfer != nil else { throw CancellationError() }
            guard link == .ready else { throw DeviceError.disconnected }
            while next < size, next - heard < Self.window {
                let count = min(most, size - next)
                var block = Data()
                block.append(u32: UInt32(next))
                let bytes = try read(next, count)
                guard bytes.count == count else { throw DeviceError.damaged }
                block.append(bytes)
                guard transport.sendBlock(block) else { break }
                next += count
            }
            if received.isEmpty {
                if await !wake.wait(seconds: patience.block) { // blocks or their answer got lost: go back
                    silence += 1
                    if silence > 5 { throw DeviceError.noAnswer }
                    next = heard
                }
                continue
            }
            silence = 0
            let offset = received.removeFirst()
            // The device speaks every 4 KB. Anything sooner means that a block is missing.
            if offset != size, offset - heard < Self.tellEvery { next = offset }
            heard = min(size, max(heard, offset))
            show()
        }
    }
}

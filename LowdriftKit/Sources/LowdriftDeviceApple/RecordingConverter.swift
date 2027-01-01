#if canImport(AVFAudio)
import AVFAudio
import Foundation
import LowdriftDevice

/// Turns an audio file into the one kind the bedside device plays: AAC-LC, mono,
/// 48 kHz, 94 kbps at most, as a plain ADTS file. All of it happens on the phone.
public enum RecordingConverter {
    public enum Failure: Error, Equatable {
        case unreadable, tooLong, failed

        public var message: String {
            switch self {
            case .unreadable: return "iOS can't read this file. It may be protected or damaged, or it may not be audio. Nothing was sent."
            case .tooLong: return "This file is too long for the bedside device. The most is about four hours. Nothing was sent."
            case .failed: return "The file couldn't be converted. Check that the iPhone has free space. Nothing was sent."
            }
        }
    }

    public struct Output: Equatable, Sendable {
        public let size: Int
        public let crc: UInt32
        public let seconds: Double
    }

    static let sampleRate = 48000.0
    static let mostSeconds = 4.0 * 3600
    /// The frame headers add 2.6 kbps.
    static let mostBitRate = 94000 - 2700

    public static func convert(_ source: URL, to target: URL, progress: @escaping @Sendable (Double) -> Void) async throws -> Output {
        try await Task.detached(priority: .userInitiated) { try run(source, target, progress) }.cancelling()
    }

    private static func run(_ source: URL, _ target: URL, _ progress: @Sendable (Double) -> Void) throws -> Output {
        guard let file = try? AVAudioFile(forReading: source), file.length > 0 else { throw Failure.unreadable }
        let rate = file.processingFormat.sampleRate, seconds = Double(file.length) / rate
        guard seconds <= mostSeconds else { throw Failure.tooLong }

        var description = AudioStreamBasicDescription(
            mSampleRate: sampleRate, mFormatID: kAudioFormatMPEG4AAC, mFormatFlags: 0, mBytesPerPacket: 0,
            mFramesPerPacket: 1024, mBytesPerFrame: 0, mChannelsPerFrame: 1, mBitsPerChannel: 0, mReserved: 0
        )
        guard let mono = AVAudioFormat(standardFormatWithSampleRate: rate, channels: 1), let aac = AVAudioFormat(streamDescription: &description),
              let converter = AVAudioConverter(from: mono, to: aac),
              let all = AVAudioPCMBuffer(pcmFormat: file.processingFormat, frameCapacity: 8192),
              let mixed = AVAudioPCMBuffer(pcmFormat: mono, frameCapacity: 8192)
        else { throw Failure.unreadable }
        converter.bitRateStrategy = AVAudioBitRateStrategy_Constant
        guard let bitRate = (converter.applicableEncodeBitRates ?? []).map(\.intValue).filter({ $0 > 0 && $0 <= mostBitRate }).max() else { throw Failure.failed }
        converter.bitRate = bitRate

        guard FileManager.default.createFile(atPath: target.path, contents: nil), let output = try? FileHandle(forWritingTo: target) else { throw Failure.failed }
        defer { try? output.close() }
        let packets = AVAudioCompressedBuffer(format: aac, packetCapacity: 16, maximumPacketSize: converter.maximumOutputPacketSize)
        var crc = CRC32(), size = 0, readFailed = false, percent = -1

        while true {
            try Task.checkCancellation()
            var failure: NSError?
            let status = converter.convert(to: packets, error: &failure) { _, input in
                all.frameLength = 0
                if file.framePosition < file.length {
                    do { try file.read(into: all) } catch { readFailed = true }
                }
                guard all.frameLength > 0, mix(all, into: mixed) else {
                    input.pointee = .endOfStream
                    return nil
                }
                input.pointee = .haveData
                return mixed
            }
            if readFailed { throw Failure.unreadable }
            if status == .error || failure != nil { throw Failure.failed }
            if let descriptions = packets.packetDescriptions {
                var bytes = Data()
                for i in 0 ..< Int(packets.packetCount) {
                    let packet = descriptions[i], length = Int(packet.mDataByteSize)
                    bytes.append(contentsOf: header(length))
                    bytes.append(packets.data.advanced(by: Int(packet.mStartOffset)).assumingMemoryBound(to: UInt8.self), count: length)
                }
                do { try output.write(contentsOf: bytes) } catch { throw Failure.failed }
                crc.add(bytes)
                size += bytes.count
            }
            let now = Int(Double(file.framePosition) / Double(file.length) * 100)
            if now != percent { percent = now; progress(Double(now) / 100) }
            if status == .endOfStream { break }
        }
        guard size > 0 else { throw Failure.unreadable }
        return Output(size: size, crc: crc.value, seconds: seconds)
    }

    /// The average of all channels: nothing is lost and nothing can clip.
    private static func mix(_ all: AVAudioPCMBuffer, into mixed: AVAudioPCMBuffer) -> Bool {
        guard let from = all.floatChannelData, let to = mixed.floatChannelData?[0] else { return false }
        let channels = Int(all.format.channelCount), step = all.stride
        for frame in 0 ..< Int(all.frameLength) {
            var sum: Float = 0
            for channel in 0 ..< channels { sum += from[channel][frame * step] }
            to[frame] = sum / Float(channels)
        }
        mixed.frameLength = all.frameLength
        return true
    }

    /// The 7 bytes before every frame: AAC-LC, 48 kHz, one channel.
    static func header(_ payload: Int) -> [UInt8] {
        let length = payload + 7
        return [0xFF, 0xF1, 0x4C, UInt8(0x40 | length >> 11), UInt8(length >> 3 & 255), UInt8((length & 7) << 5 | 0x1F), 0xFC]
    }
}

private extension Task where Failure == Error {
    /// Waits for a detached task, and stops it when the waiting task is stopped.
    func cancelling() async throws -> Success {
        try await withTaskCancellationHandler { try await value } onCancel: { cancel() }
    }
}
#endif

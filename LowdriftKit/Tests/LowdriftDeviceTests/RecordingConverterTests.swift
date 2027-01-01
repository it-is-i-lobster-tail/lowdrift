#if canImport(AVFAudio)
import AVFAudio
@testable import LowdriftDevice
@testable import LowdriftDeviceApple
import XCTest

final class RecordingConverterTests: XCTestCase {
    private var folder = URL(fileURLWithPath: "/")

    override func setUpWithError() throws {
        folder = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
    }

    override func tearDown() { try? FileManager.default.removeItem(at: folder) }

    /// A tone on the left and another on the right.
    private func make(_ name: String, rate: Double, channels: AVAudioChannelCount, seconds: Double, settings: [String: Any]) throws -> URL {
        let url = folder.appendingPathComponent(name)
        let file = try AVAudioFile(forWriting: url, settings: settings)
        let count = AVAudioFrameCount(rate * seconds)
        let buffer = try XCTUnwrap(AVAudioPCMBuffer(pcmFormat: file.processingFormat, frameCapacity: count))
        buffer.frameLength = count
        for channel in 0 ..< Int(channels) {
            let data = try XCTUnwrap(buffer.floatChannelData?[channel]), pitch = channel == 0 ? 440.0 : 1000.0
            for i in 0 ..< Int(count) { data[i * buffer.stride] = Float(0.5 * sin(2 * .pi * pitch * Double(i) / rate)) }
        }
        try file.write(from: buffer)
        return url
    }

    private func level(_ samples: [Float], _ pitch: Double) -> Double {
        var re = 0.0, im = 0.0
        for (i, x) in samples.enumerated() { let a = 2 * Double.pi * pitch * Double(i) / 48000; re += Double(x) * cos(a); im += Double(x) * sin(a) }
        return 2 * (re * re + im * im).squareRoot() / Double(samples.count)
    }

    private func check(_ source: URL, seconds: Double, stereo: Bool) async throws {
        let target = folder.appendingPathComponent(source.lastPathComponent + ".aac")
        let output = try await RecordingConverter.convert(source, to: target) { _ in }
        let data = try Data(contentsOf: target)
        XCTAssertEqual(output.size, data.count)
        var crc = CRC32(); crc.add(data)
        XCTAssertEqual(output.crc, crc.value)
        XCTAssertLessThanOrEqual(Double(data.count) * 8 / seconds, 94000 * (1 + 0.1 / seconds), "94 kbps at most")
        var at = 0, frames = 0
        while at + 7 <= data.count { // one unbroken chain of frames
            XCTAssertEqual(data[at], 0xFF); XCTAssertEqual(data[at + 1], 0xF1)
            XCTAssertEqual(data[at + 2], 0x4C, "AAC-LC, 48 kHz"); XCTAssertEqual(data[at + 3] & 0xC0, 0x40, "mono")
            at += Int(data[at + 3] & 3) << 11 | Int(data[at + 4]) << 3 | Int(data[at + 5]) >> 5
            frames += 1
        }
        XCTAssertEqual(at, data.count)
        XCTAssertEqual(Double(frames) * 1024 / 48000, seconds, accuracy: 0.1)

        let back = try AVAudioFile(forReading: target)
        let buffer = try XCTUnwrap(AVAudioPCMBuffer(pcmFormat: back.processingFormat, frameCapacity: AVAudioFrameCount(seconds * 48000) + 8192))
        try back.read(into: buffer)
        let samples = Array(UnsafeBufferPointer(start: buffer.floatChannelData![0], count: Int(buffer.frameLength)).dropFirst(9600).prefix(48000))
        XCTAssertEqual(level(samples, 440), stereo ? 0.25 : 0.5, accuracy: 0.03, "left is there")
        if stereo { XCTAssertEqual(level(samples, 1000), 0.25, accuracy: 0.03, "right is there") }
        try device(accepts: target)
    }

    /// The device's own code checks the file, if it was built (see FirmwareTests).
    private func device(accepts file: URL) throws {
        #if os(macOS)
        let root = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        let program = root.appendingPathComponent("firmware/bedside/test/link_host")
        guard FileManager.default.isExecutableFile(atPath: program.path) else { return }
        let process = Process()
        process.executableURL = program
        process.arguments = ["check", file.path]
        process.standardOutput = FileHandle.nullDevice
        try process.run()
        process.waitUntilExit()
        XCTAssertEqual(process.terminationStatus, 0, "the device can play it")
        #endif
    }

    func testStereoWave() async throws {
        try await check(make("a.wav", rate: 44100, channels: 2, seconds: 5, settings: [AVFormatIDKey: kAudioFormatLinearPCM, AVSampleRateKey: 44100, AVNumberOfChannelsKey: 2, AVLinearPCMBitDepthKey: 16]), seconds: 5, stereo: true)
    }

    func testMonoFlac() async throws {
        try await check(make("b.flac", rate: 48000, channels: 1, seconds: 3, settings: [AVFormatIDKey: kAudioFormatFLAC, AVSampleRateKey: 48000, AVNumberOfChannelsKey: 1]), seconds: 3, stereo: false)
    }

    func testStereoAAC() async throws {
        try await check(make("c.m4a", rate: 44100, channels: 2, seconds: 4, settings: [AVFormatIDKey: kAudioFormatMPEG4AAC, AVSampleRateKey: 44100, AVNumberOfChannelsKey: 2, AVEncoderBitRateKey: 128_000]), seconds: 4, stereo: true)
    }

    func testLowRateWave() async throws {
        try await check(make("d.wav", rate: 22050, channels: 1, seconds: 3, settings: [AVFormatIDKey: kAudioFormatLinearPCM, AVSampleRateKey: 22050, AVNumberOfChannelsKey: 1, AVLinearPCMBitDepthKey: 16]), seconds: 3, stereo: false)
    }

    func testNotAudio() async throws {
        let url = folder.appendingPathComponent("e.mp3")
        try Data("not music".utf8).write(to: url)
        do {
            _ = try await RecordingConverter.convert(url, to: folder.appendingPathComponent("e.aac")) { _ in }
            XCTFail("accepted")
        } catch { XCTAssertEqual(error as? RecordingConverter.Failure, .unreadable) }
    }
}
#endif

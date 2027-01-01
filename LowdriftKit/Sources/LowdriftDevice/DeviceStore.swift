import Foundation
import LowdriftCore

/// What the app remembers about the bedside device, next to its other settings:
/// which one it is, and which Customize sound values it was last sent.
public final class DeviceStore {
    enum Key {
        static let device = "lowdrift.v1.device"
        static func sent(_ preset: Preset) -> String { "lowdrift.v1.device.sent.\(preset.rawValue)" }
    }

    private let storage: KeyValueStorage
    public init(storage: KeyValueStorage) { self.storage = storage }

    /// iOS's own name for it on this phone. It means nothing anywhere else.
    public var deviceID: UUID? {
        get { (storage.object(forKey: Key.device) as? String).flatMap(UUID.init(uuidString:)) }
        set {
            for preset in Preset.allCases { storage.removeObject(forKey: Key.sent(preset)) }
            if let newValue { storage.set(newValue.uuidString, forKey: Key.device) } else { storage.removeObject(forKey: Key.device) }
        }
    }

    /// Nil: nothing was sent, so the device has the shipping values.
    func sentControls(_ preset: Preset) -> Data? { (storage.object(forKey: Key.sent(preset)) as? String).flatMap { Data(base64Encoded: $0) } }
    func setSentControls(_ bytes: Data, _ preset: Preset) { storage.set(bytes.base64EncodedString(), forKey: Key.sent(preset)) }
}

extension SoundControls {
    /// The five values as the device stores them.
    var deviceBytes: Data { Data([depth, airflow, hum, flutter, drift].map { UInt8($0.rounded()) }) }
}

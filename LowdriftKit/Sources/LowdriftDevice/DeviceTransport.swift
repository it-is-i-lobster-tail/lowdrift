import Foundation

/// Carries messages to one device. Bluetooth in the app; in the tests, the device's
/// own firmware running on a PC, or a stand-in.
@MainActor
public protocol DeviceTransport: AnyObject {
    var onEvent: ((TransportEvent) -> Void)? { get set }
    /// Keeps trying until `disconnect`, also after the link was lost.
    func connect()
    func disconnect()
    func send(_ message: Data)
    /// False if the radio is busy: `.readyForBlocks` comes when it isn't.
    func sendBlock(_ block: Data) -> Bool
    /// The most bytes in one block.
    var longestBlock: Int { get }
}

public enum TransportEvent: Equatable, Sendable {
    case connected
    case disconnected
    case message(Data)
    case readyForBlocks
    case problem(DeviceProblem)
}

/// Something the person has to sort out before the device can be reached.
public enum DeviceProblem: Equatable, Sendable {
    case bluetoothOff, bluetoothNotAllowed, bluetoothUnsupported
    /// The device turned this phone away: pairing was not open.
    case notPaired
    /// The phone remembers a pairing that the device no longer has.
    case pairingForgotten
    case appTooOld

    public var message: String {
        switch self {
        case .bluetoothOff: return "Bluetooth is off. Turn it on in Settings or Control Center."
        case .bluetoothNotAllowed: return "Lowdrift isn't allowed to use Bluetooth. Turn it on in Settings → Apps → Lowdrift."
        case .bluetoothUnsupported: return "This device has no Bluetooth."
        case .notPaired: return "The bedside device didn't accept this iPhone. Hold its knob for three seconds until the lamp breathes blue, then try again."
        case .pairingForgotten: return "The bedside device was reset. In Settings → Bluetooth, forget LowDrift. Then hold its knob for three seconds and try again."
        case .appTooOld: return "The bedside device is newer than this app. Update Lowdrift."
        }
    }
}

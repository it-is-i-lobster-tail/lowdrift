#if canImport(CoreBluetooth)
@preconcurrency import CoreBluetooth
import Foundation
import LowdriftDevice
import Observation

// The only file that uses Bluetooth. Creating a central manager makes iOS ask for
// permission, so nothing here may be created before the person adds a device.

private enum ID {
    static let service = CBUUID(string: "7A1C0001-5D0E-4B7A-9C52-10D21F700001")
    static let messages = CBUUID(string: "7A1C0002-5D0E-4B7A-9C52-10D21F700001")
    static let answers = CBUUID(string: "7A1C0003-5D0E-4B7A-9C52-10D21F700001")
    static let blocks = CBUUID(string: "7A1C0004-5D0E-4B7A-9C52-10D21F700001")
}

@MainActor
private func trouble(_ state: CBManagerState) -> DeviceProblem? {
    switch state {
    case .poweredOff: return .bluetoothOff
    case .unauthorized: return .bluetoothNotAllowed
    case .unsupported: return .bluetoothUnsupported
    default: return nil
    }
}

/// Looks for bedside devices while the Add screen is open.
@MainActor
@Observable
public final class BluetoothFinder: NSObject {
    public struct Found: Identifiable, Equatable, Sendable {
        public let id: UUID
        public let name: String
        /// Stronger is nearer.
        public let signal: Int
    }

    public private(set) var found: [Found] = []
    public private(set) var problem: DeviceProblem?
    @ObservationIgnored private var central: CBCentralManager?

    public func start() {
        found = []
        if let central { scan(central) } else { central = CBCentralManager(delegate: self, queue: .main) }
    }

    public func stop() {
        if central?.state == .poweredOn { central?.stopScan() }
    }

    private func scan(_ central: CBCentralManager) {
        problem = trouble(central.state)
        if central.state == .poweredOn { central.scanForPeripherals(withServices: [ID.service]) }
    }
}

extension BluetoothFinder: CBCentralManagerDelegate {
    public nonisolated func centralManagerDidUpdateState(_ central: CBCentralManager) {
        MainActor.assumeIsolated { scan(central) }
    }

    public nonisolated func centralManager(_ central: CBCentralManager, didDiscover peripheral: CBPeripheral,
                                           advertisementData: [String: Any], rssi RSSI: NSNumber) {
        let device = Found(id: peripheral.identifier, name: peripheral.name ?? "LowDrift", signal: RSSI.intValue)
        MainActor.assumeIsolated {
            if let place = found.firstIndex(where: { $0.id == device.id }) { found[place] = device } else { found.append(device) }
        }
    }
}

/// The link to one bedside device.
@MainActor
public final class BluetoothTransport: NSObject, DeviceTransport {
    public var onEvent: ((TransportEvent) -> Void)?

    private let id: UUID
    private var central: CBCentralManager?
    private var peripheral: CBPeripheral?
    private var messages: CBCharacteristic?
    private var blocks: CBCharacteristic?
    private var isWanted = false
    /// The device answered on this connection, so it knows this phone.
    private var hasAnswered = false
    private var isOpen = false
    private var turnedAway = 0

    public init(id: UUID) { self.id = id }

    public func connect() {
        isWanted = true
        turnedAway = 0
        if let central { begin(central) } else { central = CBCentralManager(delegate: self, queue: .main) }
    }

    public func disconnect() {
        isWanted = false
        guard let central, central.state == .poweredOn else { return }
        central.stopScan()
        if let peripheral { central.cancelPeripheralConnection(peripheral) }
    }

    public var longestBlock: Int {
        min(504, peripheral?.maximumWriteValueLength(for: .withoutResponse) ?? 20)
    }

    public func send(_ message: Data) {
        guard let peripheral, let messages else { return }
        peripheral.writeValue(message, for: messages, type: .withResponse)
    }

    public func sendBlock(_ block: Data) -> Bool {
        guard let peripheral, let blocks, peripheral.canSendWriteWithoutResponse else { return false }
        peripheral.writeValue(block, for: blocks, type: .withoutResponse)
        return true
    }

    private func begin(_ central: CBCentralManager) {
        if let reason = trouble(central.state) {
            onEvent?(.problem(reason))
            return
        }
        guard isWanted, central.state == .poweredOn else { return }
        if let known = peripheral ?? central.retrievePeripherals(withIdentifiers: [id]).first {
            use(known, central)
        } else { // iOS forgot it, for example after its settings were reset
            central.scanForPeripherals(withServices: [ID.service])
        }
    }

    private func use(_ peripheral: CBPeripheral, _ central: CBCentralManager) {
        central.stopScan()
        self.peripheral = peripheral
        peripheral.delegate = self
        // Has no time limit: it connects whenever the device comes into reach.
        if peripheral.state == .connected { connected(peripheral) } else { central.connect(peripheral) }
    }

    private func connected(_ peripheral: CBPeripheral) {
        hasAnswered = false
        messages = nil
        blocks = nil
        peripheral.discoverServices([ID.service])
    }

    private func ended(_ error: Error?) {
        let wasOpen = isOpen
        isOpen = false
        messages = nil
        blocks = nil
        guard isWanted, let central else { return }
        if let error = error as? CBError, error.code == .peerRemovedPairingInformation { return stop(.pairingForgotten) }
        // A phone it doesn't know is let in and then sent away. Once can be chance.
        if wasOpen, !hasAnswered {
            turnedAway += 1
            if turnedAway >= 2 { return stop(.notPaired) }
        }
        if wasOpen { onEvent?(.disconnected) }
        begin(central)
    }

    private func stop(_ problem: DeviceProblem) {
        disconnect()
        onEvent?(.problem(problem))
    }
}

extension BluetoothTransport: CBCentralManagerDelegate {
    public nonisolated func centralManagerDidUpdateState(_ central: CBCentralManager) {
        MainActor.assumeIsolated {
            if central.state != .poweredOn { isOpen = false }
            begin(central)
        }
    }

    public nonisolated func centralManager(_ central: CBCentralManager, didDiscover peripheral: CBPeripheral,
                                           advertisementData: [String: Any], rssi RSSI: NSNumber) {
        MainActor.assumeIsolated {
            if peripheral.identifier == id { use(peripheral, central) }
        }
    }

    public nonisolated func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
        MainActor.assumeIsolated { connected(peripheral) }
    }

    public nonisolated func centralManager(_ central: CBCentralManager, didFailToConnect peripheral: CBPeripheral, error: Error?) {
        MainActor.assumeIsolated {
            _ = Task {
                try? await Task.sleep(for: .seconds(1))
                ended(error)
            }
        }
    }

    public nonisolated func centralManager(_ central: CBCentralManager, didDisconnectPeripheral peripheral: CBPeripheral, error: Error?) {
        MainActor.assumeIsolated { ended(error) }
    }
}

extension BluetoothTransport: CBPeripheralDelegate {
    public nonisolated func peripheral(_ peripheral: CBPeripheral, didDiscoverServices error: Error?) {
        MainActor.assumeIsolated {
            for service in peripheral.services ?? [] where service.uuid == ID.service {
                peripheral.discoverCharacteristics([ID.messages, ID.answers, ID.blocks], for: service)
            }
        }
    }

    public nonisolated func peripheral(_ peripheral: CBPeripheral, didDiscoverCharacteristicsFor service: CBService, error: Error?) {
        MainActor.assumeIsolated {
            for characteristic in service.characteristics ?? [] {
                switch characteristic.uuid {
                case ID.messages: messages = characteristic
                case ID.blocks: blocks = characteristic
                case ID.answers: peripheral.setNotifyValue(true, for: characteristic)
                default: break
                }
            }
        }
    }

    public nonisolated func peripheral(_ peripheral: CBPeripheral, didUpdateNotificationStateFor characteristic: CBCharacteristic, error: Error?) {
        MainActor.assumeIsolated {
            guard error == nil, characteristic.isNotifying, messages != nil, blocks != nil, !isOpen else { return }
            isOpen = true
            // The first message needs encryption, which makes iOS show its pairing question.
            onEvent?(.connected)
        }
    }

    public nonisolated func peripheral(_ peripheral: CBPeripheral, didUpdateValueFor characteristic: CBCharacteristic, error: Error?) {
        MainActor.assumeIsolated {
            guard characteristic.uuid == ID.answers, let value = characteristic.value else { return }
            hasAnswered = true
            turnedAway = 0
            onEvent?(.message(value))
        }
    }

    public nonisolated func peripheral(_ peripheral: CBPeripheral, didWriteValueFor characteristic: CBCharacteristic, error: Error?) {
        MainActor.assumeIsolated {
            guard let error = error as? CBATTError else { return }
            switch error.code {
            case .insufficientAuthentication, .insufficientEncryption, .insufficientAuthorization: stop(.notPaired)
            default: break // the message then goes unanswered, which is noticed
            }
        }
    }

    public nonisolated func peripheralIsReady(toSendWriteWithoutResponse peripheral: CBPeripheral) {
        MainActor.assumeIsolated { onEvent?(.readyForBlocks) }
    }

    public nonisolated func peripheral(_ peripheral: CBPeripheral, didModifyServices invalidatedServices: [CBService]) {
        MainActor.assumeIsolated { connected(peripheral) }
    }
}
#endif

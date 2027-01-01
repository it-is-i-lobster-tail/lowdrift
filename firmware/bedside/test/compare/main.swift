// Writes test renders made by the app's own engine, to compare with render.c.
import Foundation
import LowdriftCore
import LowdriftDSP

let folder = CommandLine.arguments[1]
var file = Data()
func render(_ r: NoiseRenderer, _ seconds: Double) {
    var b = [Float](repeating: 0, count: 1_024)
    for _ in 0..<Int(Float(seconds) * 48_000 / 1_024) {
        b.withUnsafeMutableBufferPointer { _ = r.render(into: $0.baseAddress!, frameCount: 1_024) }
        b.withUnsafeBytes { file.append(contentsOf: $0) }
    }
}
func save(_ name: String) { try! file.write(to: URL(fileURLWithPath: "\(folder)/\(name).f32")); file = Data() }
func set(_ r: NoiseRenderer, _ p: SoundProfile, _ c: [Double]) {
    r.setSound(p, depth: c[0] / 100, airflow: c[1] / 100, hum: c[2] / 100, flutter: c[3] / 100, drift: c[4] / 100)
}
func defaults(_ p: SoundProfile) -> [Double] {
    let c = Preset.allCases.first { $0.soundProfile == p }!.defaultControls
    return [c.depth, c.airflow, c.hum, c.flutter, c.drift]
}
for p in SoundProfile.allCases {
    for (k, c) in [defaults(p), [0, 100, 100, 100, 100], [100, 0, 50, 0, 0], [20, 80, 0, 75, 60]].enumerated() {
        let r = NoiseRenderer(sampleRate: 48_000, seed: 0x10D_21F7)
        set(r, p, c); r.fadeIn(); render(r, 12); save("s\(p.rawValue)_\(k)")
    }
}
let r = NoiseRenderer(sampleRate: 48_000, seed: 0x10D_21F7)
set(r, .basementAC, defaults(.basementAC)); r.fadeIn(); render(r, 3)
set(r, .basementAC, [20, 70, 100, 50, 50]); render(r, 2)
for (p, s) in [(SoundProfile.towerFan, 0.5), (.deskFan, 3), (.bedroomFan, 3)] { set(r, p, defaults(p)); render(r, s) }
save("changes")

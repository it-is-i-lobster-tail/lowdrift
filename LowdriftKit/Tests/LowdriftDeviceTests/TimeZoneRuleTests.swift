import Foundation
@testable import LowdriftDevice
import XCTest

final class TimeZoneRuleTests: XCTestCase {
    private func rule(_ zone: String) -> String {
        TimeZoneRule.text(for: TimeZone(identifier: zone)!, from: Date(timeIntervalSince1970: 1_798_761_600)) // 1 January 2027
    }

    func testKnownRules() {
        XCTAssertEqual(rule("America/New_York"), "STD5DST,M3.2.0,M11.1.0")
        XCTAssertEqual(rule("Europe/Berlin"), "STD-1DST,M3.5.0,M10.5.0/3")
        XCTAssertEqual(rule("Asia/Kolkata"), "STD-5:30")
        XCTAssertEqual(rule("Australia/Sydney"), "STD-10DST,M10.1.0,M4.1.0/3")
        XCTAssertEqual(rule("Australia/Lord_Howe"), "STD-10:30DST-11,M10.1.0,M4.1.0")
    }

    /// The device's C library must read every rule the way iOS means it. Wrong for a
    /// zone would be an alarm an hour off.
    func testEveryZoneForAYear() {
        let old = getenv("TZ").map { String(cString: $0) }
        defer { if let old { setenv("TZ", old, 1) } else { unsetenv("TZ") }; tzset() }
        var wrong: [String] = []
        for start in [1_798_761_600, 1_814_400_000] { // January and July 2027
            for name in TimeZone.knownTimeZoneIdentifiers {
                let zone = TimeZone(identifier: name)!
                let text = TimeZoneRule.text(for: zone, from: Date(timeIntervalSince1970: TimeInterval(start)))
                XCTAssertLessThan(text.utf8.count, 48)
                setenv("TZ", text, 1)
                tzset()
                // One change in a year, for a country that changes its law, fits no rule.
                // Until then the offset must be right; the app corrects it afterwards.
                let real = (0 ... 365 * 24).map { zone.secondsFromGMT(for: Date(timeIntervalSince1970: TimeInterval(start + $0 * 3600))) }
                let changes = real.indices.dropFirst().filter { real[$0] != real[$0 - 1] }
                let end = text.contains(",") || changes.count == 2 ? 365 * 24 : changes.first ?? 365 * 24
                for hour in 0 ..< end {
                    var t = time_t(start + hour * 3600), local = tm()
                    localtime_r(&t, &local)
                    if Int(local.tm_gmtoff) != real[hour] {
                        wrong.append("\(name) \(text) from hour \(hour)")
                        break
                    }
                }
            }
        }
        XCTAssertEqual(wrong, [])
    }
}

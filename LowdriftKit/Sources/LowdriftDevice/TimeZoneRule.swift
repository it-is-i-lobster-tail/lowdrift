import Foundation

/// A time zone as the one-line POSIX rule the device stores, so that it gets
/// daylight saving right without a phone.
public enum TimeZoneRule {
    /// The device has room for 47 letters. The longest rule made here is shorter.
    public static func text(for zone: TimeZone, from now: Date = Date()) -> String {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = zone
        let changes = nextChanges(zone, from: now, days: 365 * 6)
        let plain = "STD" + offset(-zone.secondsFromGMT(for: now))
        // No change in the coming year, or a country that changes at odd times:
        // the offset of today, which the app corrects whenever it connects.
        let soon = changes.filter { $0.at < now.addingTimeInterval(366 * 86400) }
        guard soon.count == 2, soon[0].before != soon[0].after, soon[0].after == soon[1].before, soon[1].after == soon[0].before else { return plain }
        let standard = min(soon[0].before, soon[0].after), summer = max(soon[0].before, soon[0].after)
        let start = changes.filter { $0.after == summer }, end = changes.filter { $0.after == standard }
        guard let from = rule(start, zone), let to = rule(end, zone) else { return plain }
        let name = summer - standard == 3600 ? "DST" : "DST" + offset(-summer)
        return "STD" + offset(-standard) + name + ",\(from),\(to)"
    }

    private struct Change { let at: Date, before: Int, after: Int }

    /// Looks for changes of the offset itself, so countries that count winter as
    /// the special time need no special care.
    private static func nextChanges(_ zone: TimeZone, from now: Date, days: Int) -> [Change] {
        var changes: [Change] = []
        var low = now, before = zone.secondsFromGMT(for: now)
        for _ in 0 ..< days {
            let high = low.addingTimeInterval(86400)
            let after = zone.secondsFromGMT(for: high)
            if after != before {
                var a = low.timeIntervalSince1970.rounded(.down), b = high.timeIntervalSince1970.rounded(.down)
                while b - a > 1 {
                    let middle = ((a + b) / 2).rounded(.down)
                    if zone.secondsFromGMT(for: Date(timeIntervalSince1970: middle)) == before { a = middle } else { b = middle }
                }
                changes.append(Change(at: Date(timeIntervalSince1970: b), before: before, after: after))
                before = after
            }
            low = high
        }
        return changes
    }

    /// "the second Sunday of March at 2" if that fits every coming year,
    /// otherwise the exact date of the next time.
    private static func rule(_ changes: [Change], _ zone: TimeZone) -> String? {
        guard let first = changes.first else { return nil }
        // The clock on the wall just before the change is what POSIX counts in.
        var utc = Calendar(identifier: .gregorian)
        utc.timeZone = TimeZone(secondsFromGMT: 0)!
        let walls = changes.map { $0.at.addingTimeInterval(TimeInterval($0.before)) }
        let all = walls.map { utc.dateComponents([.month, .day, .weekday, .hour, .minute], from: $0) }
        // Midnight at the end of a day: some countries mean "24:00 on Saturday", whose
        // date varies less than that of the Sunday after it.
        for shift in [0, 1] where shift == 0 || all.allSatisfy({ $0.hour == 0 && $0.minute == 0 }) {
            let days = walls.map { $0.addingTimeInterval(TimeInterval(-86400 * shift)) }
            let parts = days.map { utc.dateComponents([.month, .day, .weekday], from: $0) }
            let hour = (all[0].hour ?? 0) + 24 * shift, minute = all[0].minute ?? 0
            guard parts.allSatisfy({ $0.month == parts[0].month && $0.weekday == parts[0].weekday }),
                  all.allSatisfy({ $0.hour == all[0].hour && $0.minute == all[0].minute })
            else { continue }
            let weeks = zip(parts, days).map { part, day -> (Int, Bool) in
                let length = utc.range(of: .day, in: .month, for: day)?.count ?? 31
                return (((part.day ?? 1) - 1) / 7 + 1, (part.day ?? 1) + 7 > length)
            }
            let week: Int
            if weeks.allSatisfy({ $0.1 }) { week = 5 } else if weeks.allSatisfy({ $0.0 == weeks[0].0 }) { week = weeks[0].0 } else { continue }
            return "M\(parts[0].month ?? 1).\(week).\((parts[0].weekday ?? 1) - 1)" + time(hour, minute)
        }
        let wall = utc.dateComponents([.year, .month, .day, .hour, .minute], from: walls[0])
        _ = first
        // Jn counts 1 to 365 and never the 29th of February.
        var common = DateComponents()
        common.year = 2023; common.month = wall.month; common.day = min(wall.day ?? 1, wall.month == 2 ? 28 : 31)
        guard let date = utc.date(from: common), let day = utc.ordinality(of: .day, in: .year, for: date) else { return nil }
        return "J\(day)" + time(wall.hour ?? 0, wall.minute ?? 0)
    }

    private static func time(_ hour: Int, _ minute: Int) -> String {
        if hour == 2, minute == 0 { return "" }
        return minute == 0 ? "/\(hour)" : "/\(hour):" + (minute < 10 ? "0\(minute)" : "\(minute)")
    }

    /// POSIX counts west as positive.
    private static func offset(_ seconds: Int) -> String {
        let size = abs(seconds), minutes = size / 60 % 60
        return (seconds < 0 ? "-" : "") + "\(size / 3600)" + (minutes == 0 ? "" : ":" + (minutes < 10 ? "0\(minutes)" : "\(minutes)"))
    }
}

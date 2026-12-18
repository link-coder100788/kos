import KOSC

/// A length of time, in seconds.
public typealias TimeInterval = Double

/// A moment in time, as seconds since 1970-01-01 00:00 UTC.
///
///     let start = Date()
///     ...
///     print("took \(Date().timeIntervalSince(start)) s")
///     print(Date().formatted("%A %H:%M"))   // "Monday 14:05", local time
public struct Date: Hashable, Comparable, Sendable, CustomStringConvertible {
    public var timeIntervalSince1970: TimeInterval

    /// Now, to the nanosecond: the clock chip's time at boot moved on by the
    /// timer (clock_gettime's CLOCK_REALTIME), so it never jumps. Without a
    /// clock chip, whole seconds from unix_time.
    public init() {
        var ts = timespec()
        if clock_gettime(clockid_t(CLOCK_REALTIME), &ts) == 0 {
            timeIntervalSince1970 = Double(ts.tv_sec) + Double(ts.tv_nsec) / 1_000_000_000
        } else {
            timeIntervalSince1970 = Double(unix_time())
        }
    }

    public init(timeIntervalSince1970 t: TimeInterval) { timeIntervalSince1970 = t }

    public init(timeIntervalSinceNow t: TimeInterval) {
        self.init(timeIntervalSince1970: Date().timeIntervalSince1970 + t)
    }

    public static var now: Date { Date() }

    /// Seconds from `other` to this date (negative if `other` is later).
    public func timeIntervalSince(_ other: Date) -> TimeInterval {
        timeIntervalSince1970 - other.timeIntervalSince1970
    }

    public var timeIntervalSinceNow: TimeInterval { timeIntervalSince(Date()) }

    public func addingTimeInterval(_ t: TimeInterval) -> Date {
        Date(timeIntervalSince1970: timeIntervalSince1970 + t)
    }

    public static func + (d: Date, t: TimeInterval) -> Date { d.addingTimeInterval(t) }
    public static func - (d: Date, t: TimeInterval) -> Date { d.addingTimeInterval(-t) }
    public static func - (a: Date, b: Date) -> TimeInterval { a.timeIntervalSince(b) }
    public static func < (a: Date, b: Date) -> Bool { a.timeIntervalSince1970 < b.timeIntervalSince1970 }

    /// The date's year, month, day, ... in local time (or UTC).
    public func components(utc: Bool = false) -> DateComponents {
        let tm = brokenDown(utc: utc)
        return DateComponents(
            year: Int(tm.tm_year) + 1900, month: Int(tm.tm_mon) + 1, day: Int(tm.tm_mday),
            hour: Int(tm.tm_hour), minute: Int(tm.tm_min), second: Int(tm.tm_sec),
            weekday: Int(tm.tm_wday) + 1)
    }

    /// The date as text, with strftime's conversions (time.h): %Y-%m-%d,
    /// %H:%M:%S, %A (weekday), %B (month) ... in local time (or UTC).
    public func formatted(_ format: String = "%Y-%m-%d %H:%M:%S", utc: Bool = false) -> String {
        var tm = brokenDown(utc: utc)
        var buf = [CChar](repeating: 0, count: 256)
        let n = strftime(&buf, buf.count, format, &tm)
        return n == 0 ? "" : String(cString: buf)
    }

    /// "2026-12-14 09:30:00 +0000", in UTC, like Apple's.
    public var description: String { formatted("%Y-%m-%d %H:%M:%S +0000", utc: true) }

    private func brokenDown(utc: Bool) -> tm {
        var t = time_t(timeIntervalSince1970.rounded(.down))
        var out = tm()
        if utc { gmtime_r(&t, &out) } else { localtime_r(&t, &out) }
        return out
    }
}

/// A date's parts. weekday is 1 (Sunday) to 7 (Saturday), like Apple's.
public struct DateComponents: Hashable, Sendable {
    public var year: Int
    public var month: Int
    public var day: Int
    public var hour: Int
    public var minute: Int
    public var second: Int
    public var weekday: Int
}

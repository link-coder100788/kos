import KOSC

/// About this program: its arguments, id, user and how long KOS has run.
///
///     let args = ProcessInfo.processInfo.arguments
///     if args.count < 2 { print("usage: greet NAME"); exit(1) }
///     print("hello \(args[1]), I'm running as \(ProcessInfo.processInfo.userName)")
public struct ProcessInfo: Sendable {
    public init() {}

    public static var processInfo: ProcessInfo { ProcessInfo() }

    /// The command line, split at spaces. KOS doesn't pass a program its
    /// own name, so arguments[0] is "program"; what was typed after the
    /// name starts at arguments[1].
    public var arguments: [String] {
        var argv = [UnsafeMutablePointer<CChar>?](repeating: nil, count: 64)
        let n = Int(get_argv(&argv, Int32(argv.count)))
        var result = [String]()
        for i in 0..<n {
            if let arg = argv[i] { result.append(String(cString: arg)) }
        }
        return result
    }

    /// This program's id, as `ps` and `kill` show it.
    public var processIdentifier: Int { Int(proc_self()) }

    /// The uid this program acts as (0 is root).
    public var userID: Int { Int(getuid()) }

    /// The account name this program acts as.
    public var userName: String {
        var buf = [CChar](repeating: 0, count: 64)
        guard user_name(Int(getuid()), &buf, buf.count) >= 0 else { return String(userID) }
        return String(cString: buf)
    }

    /// Seconds since KOS started.
    public var systemUptime: TimeInterval { TimeInterval(uptime_ms()) / 1000 }

    /// How much memory this program may still allocate, in bytes.
    public var availableMemory: Int { Int(mem_free()) }
}

/// Waiting.
public enum Thread {
    /// Pauses the program for `seconds`.
    public static func sleep(forTimeInterval seconds: TimeInterval) {
        guard seconds > 0 else { return }
        sleep_ms(UInt64(seconds * 1000))
    }

    /// Lets other programs run before carrying on.
    public static func yield() { KOSC.yield() }
}

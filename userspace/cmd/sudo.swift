import KOSFoundation
import KOSC

func randomID() -> String {
    var bytes = [UInt8](repeating: 0, count: 8)
    _ = random_bytes(&bytes, bytes.count)
    let hex: [Character] = Array("0123456789abcdef")
    return String(bytes.flatMap { [hex[Int($0 >> 4)], hex[Int($0 & 15)]] })
}

func fail(_ message: String) -> Never {
    print(message)
    exit(1)
}

@main
struct Sudo {
    static func main() {
        let info = ProcessInfo.processInfo
        let fm = FileManager.default
        let words = Array(info.arguments.dropFirst())
        guard let command = words.first else { fail("usage: sudo <command> [args...]") }
        let path = command.contains("/") ? command : "/bin/\(command).elf.b64"
        guard fm.fileExists(atPath: path) else { fail("sudo: \(command): no such program") }
        let box = "/sudo/\(info.userName)"
        if !fm.fileExists(atPath: box) {
            do { try fm.createDirectory(atPath: box) } catch { fail("sudo: can't make \(box): \(error)")}
            _ = fs_chmod(box, 0, 0)
        }
        var st = kos_stat_t()
        guard fs_stat(box, &st) == 0, Int(st.owner) == info.userID, st.flags == 0 else {
            fail("sudo: \(box) isn't yours alone; not sending a password there")
        }
        print("[sudo] password for \(info.userName): ", terminator: "")
        var buf = [CChar](repeating: 0, count: 256)
        let n = readln(&buf, buf.count - 1)
        guard n > 0 else { fail("sudo: no password") }
        let password = String(cString: buf)
        let base = "\(box)/\(randomID())"
        let request = [password, fm.currentDirectoryPath, path, words.dropFirst().joined(separator: " ")]
            .joined(separator: "\n")
        guard fm.createFile(atPath: base + ".tmp", contents: Data(request.utf8)) else { fail("sudo: can't write the request") }
        do { try fm.moveItem(atPath: base + ".tmp", toPath: base + ".req") } catch { fail("sudo: \(error)") }
        let start = Date()
        var shown = 0
        while true {
            let done = fm.contents(atPath: base + ".done")
            if let out = fm.contents(atPath: base + ".out"), out.count > shown {
                _ = try? FileHandle.standardOutput.write(contentsOf: out.subdata(in: shown..<out.count))
                shown = out.count
            }
            if let done {
                try? fm.removeItem(atPath: base + ".out")
                try? fm.removeItem(atPath: base + ".done")
                let lines = (String(data: done, encoding: .utf8) ?? "").components(separatedBy: "\n")
                if lines.count > 1, !lines[1].isEmpty { print("sudo: \(lines[1])") }
                exit(Int32(lines[0]) ?? 1)
            }
            if fm.fileExists(atPath: base + ".req"), Date().timeIntervalSince(start) > 5 {
                try? fm.removeItem(atPath: base + ".req")
                fail("sudo: sudod isn't running (as root: su, then bg sudod)")
            }
            sleep_ms(50)
        }
    }
}

// swiftcheck: tries each part of KOSFoundation on the real KOS and prints
// a line per check, then "swiftcheck: N passed, M failed". `make test`
// runs it (test_swift_program_runs); run it yourself with `swiftcheck`.
// Leaves nothing behind: its files go in a scratch folder it removes.

import KOSFoundation

var passed = 0
var failed = 0

func check(_ name: String, _ ok: Bool) {
    if ok { passed += 1 } else { failed += 1 }
    print("\(ok ? "ok  " : "FAIL") \(name)")
}

@main
struct SwiftCheck {
    static func main() {
        let fm = FileManager.default
        let dir = "/swiftcheck-tmp"
        if fm.fileExists(atPath: dir) { try? fm.removeItem(atPath: dir) }

        // Data and String
        var data = Data("hello".utf8)
        data.append(0x21)
        check("Data from text", String(decoding: data, as: UTF8.self) == "hello!")
        check("Data is a collection", data.count == 6 && data.first == UInt8(ascii: "h"))
        check("String(data:)", String(data: Data([0xff]), encoding: .utf8) == nil)
        check("components", "a,,b".components(separatedBy: ",") == ["a", "", "b"])
        check("replacing", "a-b-c".replacingOccurrences(of: "-", with: "+") == "a+b+c")
        check("contains", "kernel".contains("rne") && !"kernel".contains("xyz"))
        check("trimming", "  hi \n".trimmingWhitespace() == "hi")
        var counts: [String: Int] = [:]
        for word in "a b a".components(separatedBy: " ") { counts[word, default: 0] += 1 }
        check("Dictionary", counts["a"] == 2 && counts["b"] == 1)

        // Files and folders
        do {
            try fm.createDirectory(atPath: dir + "/a/b", withIntermediateDirectories: true)
            check("createDirectory", fm.fileExists(atPath: dir + "/a/b"))
            check("createFile", fm.createFile(atPath: dir + "/a/note.txt", contents: Data("milk\n".utf8)))
            check("contents(atPath:)", fm.contents(atPath: dir + "/a/note.txt") == Data("milk\n".utf8))
            let attrs = try fm.attributesOfItem(atPath: dir + "/a/note.txt")
            check("attributes", attrs.kind == .file && attrs.size == 5)
            check("contentsOfDirectory", try fm.contentsOfDirectory(atPath: dir + "/a").sorted() == ["b", "note.txt"])
            try fm.copyItem(atPath: dir + "/a", toPath: dir + "/c")
            check("copyItem", fm.contents(atPath: dir + "/c/note.txt") == Data("milk\n".utf8))
            try fm.moveItem(atPath: dir + "/c", toPath: dir + "/d")
            check("moveItem", fm.fileExists(atPath: dir + "/d/b") && !fm.fileExists(atPath: dir + "/c"))
            check("subpaths", try fm.subpathsOfDirectory(atPath: dir).sorted()
                  == ["a", "a/b", "a/note.txt", "d", "d/b", "d/note.txt"])

            let handle = try FileHandle(path: dir + "/log", flags: O_WRONLY | O_CREAT | O_TRUNC)
            try handle.write("one\n")
            try handle.write("two\n")
            try handle.close()
            check("FileHandle write", fm.contents(atPath: dir + "/log") == Data("one\ntwo\n".utf8))
            if let reader = FileHandle(forReadingAtPath: dir + "/log") {
                let first = try reader.read(upToCount: 4)
                let rest = try reader.readToEnd()
                check("FileHandle read", first == Data("one\n".utf8) && rest == Data("two\n".utf8))
            } else {
                check("FileHandle read", false)
            }

            try fm.removeItem(atPath: dir)
            check("removeItem", !fm.fileExists(atPath: dir))
        } catch {
            check("files: \(error.description)", false)
        }
        do {
            try fm.removeItem(atPath: dir + "/nope")
            check("KOSError", false)
        } catch {
            check("KOSError", error.isNotFound && error.description.hasPrefix(dir + "/nope: "))
        }

        // The program and the time
        let info = ProcessInfo.processInfo
        check("arguments", info.arguments.first == "program")
        check("processIdentifier", info.processIdentifier > 0)
        check("userName", !info.userName.isEmpty)
        let start = Date()
        Thread.sleep(forTimeInterval: 0.05)
        let took = Date().timeIntervalSince(start)
        check("sleep and Date", took >= 0.04 && took < 2)
        check("Date formatted", Date(timeIntervalSince1970: 0).formatted("%Y-%m-%d", utc: true) == "1970-01-01")
        check("DateComponents", Date(timeIntervalSince1970: 86400 * 365).components(utc: true).year == 1971)

        print("swiftcheck: \(passed) passed, \(failed) failed")
        exit(failed == 0 ? 0 : 1)
    }
}

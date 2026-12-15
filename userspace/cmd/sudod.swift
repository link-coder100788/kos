import KOSFoundation
import KOSC

let spool = "/sudo"

struct Job {
    var task: Int
    var base: String
    var owner: Int
}

func handle(box: String, user: String, file: String) -> Job? {
    let fm = FileManager.default
    let req = "\(box)/\(file)"
    let base = String(req.dropLast(4))
    var st = kos_stat_t(), boxSt = kos_stat_t()
    let ok = fs_stat(req, &st) == 0 && fs_stat(box, &boxSt) == 0
    let data = fm.contents(atPath: req)
    try? fm.removeItem(atPath: req)
    let owner = Int(st.owner)
    guard ok, let data, boxSt.owner == st.owner, boxSt.flags == 0, nameOf(owner) == user else {
        if ok { finish(base, owner: owner, status: 1, why: "bad request") }
        return nil
    }
    let lines = (String(data: data, encoding: .utf8) ?? "").components(separatedBy: "\n")
    guard lines.count >= 4 else { finish(base, owner: owner, status: 1, why: "bad request"); return nil }
    let (password, cwd, path, args) = (lines[0], lines[1], lines[2], lines[3])
    guard allowed(user) else {
        finish(base, owner: owner, status: 1, why: "\(user) is not in /.kos/sudoers")
        return nil
    }
    let uid = password.withCString { user_login(user, $0, strlen($0)) }
    guard uid == owner else { finish(base, owner: owner, status: 1, why: "wrong password"); return nil }
    let out = base + ".out"
    _ = fm.createFile(atPath: out)
    _ = fs_chown(out, owner)
    let fd = fd_open(out, FD_WRITE)
    var fds: [Int32] = [-1, Int32(fd), Int32(fd)]
    _ = fs_chdir(cwd)
    let task = spawn_io(path, args, &fds)
    _ = fs_chdir("/")
    _ = fd_close(fd)
    guard task >= 0 else {
        finish(base, owner: owner, status: 1, why: String(cString: last_error()))
        return nil
    }
    return Job(task: task, base: base, owner: owner)
}

func allowed(_ user: String) -> Bool {
    guard let data = FileManager.default.contents(atPath: "/.kos/sudoers"),
        let text = String(data: data, encoding: .utf8) else { return false }
    return text.components(separatedBy: "\n").contains { $0.trimmingWhitespace() == user }
}

func nameOf(_ uid: Int) -> String {
    var buf = [CChar](repeating: 0, count: 64)
    return user_name(uid, &buf, buf.count) >= 0 ? String(cString: buf) : ""
}

func finish(_ base: String, owner: Int, status: Int, why: String = "") {
    let done = base + ".done"
    _ = FileManager.default.createFile(atPath: done, contents: Data("\(status)\n\(why)".utf8))
    _ = fs_chown(done, owner)
}

@main
struct Sudod {
    static func main() {
        let info = ProcessInfo.processInfo
        guard getuid() == 0 else { print("sudod: run it as root (su, then sudod)"); exit(1) }
        let fm = FileManager.default
        if !fm.fileExists(atPath: spool) {
            try? fm.createDirectory(atPath: spool)
            _ = fs_chmod(spool, 1, 1)
        }
        var jobs: [Job] = []
        print("sudod: pid \(info.processIdentifier)")
        while true {
            jobs.removeAll { job in
                guard proc_running(job.task) == 0 else { return false }
                finish(job.base, owner: job.owner, status: Int(proc_wait(job.task)))
                return true
            }
            for user in (try? fm.contentsOfDirectory(atPath: spool)) ?? [] {
                let box = "\(spool)/\(user)"
                for file in (try? fm.contentsOfDirectory(atPath: box)) ?? [] where file.hasSuffix(".req") {
                    if let job = handle(box: box, user: user, file: file) { jobs.append(job) }
                }
            }
            sleep_ms(500)
        }
    }
}

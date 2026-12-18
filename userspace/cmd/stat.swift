import KOSFoundation
import KOSC

func stat(_ path: String) {
    var st = kos_stat_t();
    fs_stat(path, &st)
    print("stat: \(path): ", terminator: "")
    print("  flags: \(st.flags), kind: \(st.kind)", terminator: "")
    var user = [CChar](repeating: 0, count: 64)
    print("  owner: \(user_name(Int(st.owner), &user, 64)), pad: \(st.pad), size: \(st.size)")
}

@main
struct Stat {
    static func main() {
        let info = ProcessInfo.processInfo
        guard info.arguments.count > 0 else { print("stat: usage: stat [file]"); exit(1) }
        info.arguments.forEach(stat)
    }
}

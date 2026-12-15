import KOSC
import KOSFoundation

@main
struct Cmp {
    static func main() {
        let info = ProcessInfo.processInfo
        guard info.arguments.count == 2 else { print("cmp: can only compare two inputs"); exit(1) }
        let a = info.arguments[0]; let b = info.arguments[1]
        if a == b { print("cmp: inputs are the same") } else { print("cmp: inputs are diffrent") }
    }
}

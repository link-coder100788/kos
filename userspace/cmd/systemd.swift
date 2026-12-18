import KOSC
import KOSFoundation

let file = "/.kos/systemd"

func start() {
    print("not implemented")
}

func add_child(_ args: [String]) {
    print("not implemented")
}

func remove_child(_ args: [String]) {
    print("not implemented")
}

func list_children() {
    let fm = FileManager.default
    guard fm.fileExists(atPath: file) else { print("\(file) dosen't exist"); return }
    guard let contents = fm.contents(atPath: file),
        let content = String(data: contents, encoding: .utf8) else { return }
    for line in content.components(separatedBy: "\n") {
        print("\(line)")
    }
}

func usage() {
    print("systemd: usage: systemd <add/remove/list> <program>")
}

@main
struct Systemd {
    static func main() {
        let info = ProcessInfo.processInfo
        let args = info.arguments
        if args.count > 0 {
            switch args[0] {
            case "add":
                add_child(args)
            case "remove":
                remove_child(args)
            case "list":
                list_children()
            default:
                usage()
            }
        } else {
            start()
        }
    }
}

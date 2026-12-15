import KOSC
import KOSFoundation

@main
struct Touch {
    static func main() {
        let info = ProcessInfo.processInfo
        guard info.arguments.count > 0 else { print("touch: must have a file to create"); exit(1) }
        let fm = FileManager.default
        for file in info.arguments {
            if !fm.fileExists(atPath: file) {
                fm.createFile(atPath: file)
            } else {
                print("touch: \(file) already exists")
            }
        }
    }
}

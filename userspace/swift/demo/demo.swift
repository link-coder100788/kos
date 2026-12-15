import KOSFoundation

@main
struct Demo {
    static func main() {
        print("Hello, World")
        print("This is printed from swift!")
        let info = ProcessInfo.processInfo
        print(info.systemUptime)
        print(info.availableMemory)
        print(info.userName)
        let now = Date()
        print(now)
        print("args:")
        for arg in info.arguments {
            print(arg)
        }
    }
}

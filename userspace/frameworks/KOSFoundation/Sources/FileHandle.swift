import KOSC

/// An open file (or the console, or a pipe): reads and writes Data.
///
///     let out = FileHandle.standardOutput
///     try out.write(contentsOf: Data("hi\n".utf8))
///
///     if let notes = FileHandle(forReadingAtPath: "/notes.txt") {
///         let text = String(decoding: try notes.readToEnd(), as: UTF8.self)
///     }
///
/// A handle opened from a path closes itself when it goes away. KOS keeps
/// an open file in memory and writes it back to the disk on its last
/// close, so call close() to know the write worked.
public final class FileHandle {
    /// The C file descriptor (unistd.h), -1 once closed.
    public private(set) var fileDescriptor: Int32
    private let closeOnDealloc: Bool

    /// A handle for `fd`. With closeOnDealloc, it closes `fd` when it goes away.
    public init(fileDescriptor fd: Int32, closeOnDealloc: Bool = false) {
        fileDescriptor = fd
        self.closeOnDealloc = closeOnDealloc
    }

    deinit {
        if closeOnDealloc && fileDescriptor >= 0 { _ = KOSC.close(fileDescriptor) }
    }

    /// The program's input, output and error output: the console, or what
    /// the shell connected them to.
    public static var standardInput: FileHandle { FileHandle(fileDescriptor: STDIN_FILENO) }
    public static var standardOutput: FileHandle { FileHandle(fileDescriptor: STDOUT_FILENO) }
    public static var standardError: FileHandle { FileHandle(fileDescriptor: STDERR_FILENO) }

    /// Opens `path` with open() flags. Throws why it couldn't.
    public convenience init(path: String, flags: Int32) throws(KOSError) {
        let fd = kosc_open(path, flags)
        if fd < 0 { throw KOSError.last(path: path) }
        self.init(fileDescriptor: fd, closeOnDealloc: true)
    }

    /// The file at `path` to read, or nil if it can't be opened.
    public convenience init?(forReadingAtPath path: String) {
        let fd = kosc_open(path, O_RDONLY)
        if fd < 0 { return nil }
        self.init(fileDescriptor: fd, closeOnDealloc: true)
    }

    /// The file at `path` to write, from its start, or nil if it can't be
    /// opened. Like Apple's, it doesn't create the file: see
    /// FileManager.createFile.
    public convenience init?(forWritingAtPath path: String) {
        let fd = kosc_open(path, O_WRONLY)
        if fd < 0 { return nil }
        self.init(fileDescriptor: fd, closeOnDealloc: true)
    }

    /// The file at `path` to read and write, or nil if it can't be opened.
    public convenience init?(forUpdatingAtPath path: String) {
        let fd = kosc_open(path, O_RDWR)
        if fd < 0 { return nil }
        self.init(fileDescriptor: fd, closeOnDealloc: true)
    }

    /// Everything left to read. For the console or a pipe, that's
    /// everything until its end (Ctrl+D at the console).
    public func readToEnd() throws(KOSError) -> Data {
        var data = Data()
        while true {
            let chunk = try read(upToCount: 4096)
            if chunk.isEmpty { return data }
            data.append(contentsOf: chunk)
        }
    }

    /// Up to `count` bytes: fewer near the end, none at the end.
    public func read(upToCount count: Int) throws(KOSError) -> Data {
        var data = Data(count: count)
        let n = data.withUnsafeMutableBytes { KOSC.read(fileDescriptor, $0.baseAddress, count) }
        if n < 0 { throw KOSError.last() }
        data.removeSubrange(n..<count)
        return data
    }

    /// Writes all of `data`.
    public func write(contentsOf data: Data) throws(KOSError) {
        var done = 0
        while done < data.count {
            let n = data.withUnsafeBytes { KOSC.write(fileDescriptor, $0.baseAddress! + done, data.count - done) }
            if n < 0 { throw KOSError.last() }
            done += n
        }
    }

    /// Writes `text`, as UTF-8.
    public func write(_ text: String) throws(KOSError) {
        try write(contentsOf: Data(text.utf8))
    }

    /// Where the next read or write happens, in bytes from the start.
    public func offset() throws(KOSError) -> UInt64 {
        try seek(0, SEEK_CUR)
    }

    /// Moves to `offset` bytes from the start.
    public func seek(toOffset offset: UInt64) throws(KOSError) {
        _ = try seek(Int(offset), SEEK_SET)
    }

    /// Moves to the end, and returns where that is (the file's size).
    @discardableResult
    public func seekToEnd() throws(KOSError) -> UInt64 {
        try seek(0, SEEK_END)
    }

    private func seek(_ offset: Int, _ whence: Int32) throws(KOSError) -> UInt64 {
        let at = lseek(fileDescriptor, off_t(offset), whence)
        if at < 0 { throw KOSError.last() }
        return UInt64(at)
    }

    /// Closes it; a written file goes back to the disk now. Throws if that
    /// failed.
    public func close() throws(KOSError) {
        guard fileDescriptor >= 0 else { return }
        let fd = fileDescriptor
        fileDescriptor = -1
        if KOSC.close(fd) < 0 { throw KOSError.last() }
    }
}

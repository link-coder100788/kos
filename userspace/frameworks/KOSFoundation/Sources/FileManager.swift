import KOSC

/// What a file or folder is: FileManager.attributesOfItem(atPath:).
public struct FileAttributes: Sendable {
    public enum Kind: Sendable { case file, directory, other }

    public var kind: Kind
    /// The size in bytes (0 for a folder).
    public var size: Int
    /// The owner's uid (ProcessInfo's userID is this program's).
    public var ownerID: Int
    /// Unix-style permission bits, e.g. 0o644 (sys/stat.h explains KOS's).
    public var permissions: Int

    public var isDirectory: Bool { kind == .directory }
}

/// Files and folders: whether they exist, what's in a folder, creating,
/// moving, copying and removing them.
///
///     let fm = FileManager.default
///     if !fm.fileExists(atPath: "/notes") {
///         try fm.createDirectory(atPath: "/notes")
///     }
///     fm.createFile(atPath: "/notes/todo.txt", contents: Data("milk\n".utf8))
///     for name in try fm.contentsOfDirectory(atPath: "/notes") { print(name) }
///
/// Relative paths are from the program's current folder.
public struct FileManager: Sendable {
    public init() {}

    public static var `default`: FileManager { FileManager() }

    // ---- looking ----------------------------------------------------------

    /// Whether there's a file or folder at `path`.
    public func fileExists(atPath path: String) -> Bool {
        var st = stat()
        return kosc_stat(path, &st) == 0
    }

    /// Whether there's a file or folder at `path`, and sets isDirectory to
    /// which.
    public func fileExists(atPath path: String, isDirectory: inout Bool) -> Bool {
        var st = stat()
        guard kosc_stat(path, &st) == 0 else { return false }
        isDirectory = st.st_mode & mode_t(S_IFMT) == mode_t(S_IFDIR)
        return true
    }

    /// What's at `path`.
    public func attributesOfItem(atPath path: String) throws(KOSError) -> FileAttributes {
        var st = stat()
        guard kosc_stat(path, &st) == 0 else { throw KOSError.last(path: path) }
        let type = st.st_mode & mode_t(S_IFMT)
        return FileAttributes(
            kind: type == mode_t(S_IFDIR) ? .directory : type == mode_t(S_IFREG) ? .file : .other,
            size: Int(st.st_size),
            ownerID: Int(st.st_uid),
            permissions: Int(st.st_mode & 0o777))
    }

    /// The names (not paths) of what's in the folder at `path`, without
    /// "." and "..".
    public func contentsOfDirectory(atPath path: String) throws(KOSError) -> [String] {
        guard let dir = opendir(path) else { throw KOSError.last(path: path) }
        defer { closedir(dir) }
        var names: [String] = []
        while let entry = readdir(dir) {
            let name = withUnsafeBytes(of: entry.pointee.d_name) { raw in
                String(cString: raw.bindMemory(to: CChar.self).baseAddress!)
            }
            names.append(name)
        }
        return names
    }

    /// Every file and folder inside `path`, at any depth, as paths relative
    /// to it ("a", "a/b.txt", ...).
    public func subpathsOfDirectory(atPath path: String) throws(KOSError) -> [String] {
        var result: [String] = []
        for name in try contentsOfDirectory(atPath: path) {
            result.append(name)
            var isDir = false
            let full = joinPath(path, name)
            if fileExists(atPath: full, isDirectory: &isDir), isDir {
                for sub in try subpathsOfDirectory(atPath: full) {
                    result.append(name + "/" + sub)
                }
            }
        }
        return result
    }

    // ---- reading and writing ----------------------------------------------

    /// The whole file at `path`, or nil if it can't be read.
    public func contents(atPath path: String) -> Data? {
        guard let handle = FileHandle(forReadingAtPath: path) else { return nil }
        return try? handle.readToEnd()
    }

    /// Makes (or replaces) the file at `path` holding `contents`. Returns
    /// whether that worked.
    @discardableResult
    public func createFile(atPath path: String, contents: Data? = nil) -> Bool {
        do {
            let handle = try FileHandle(path: path, flags: O_WRONLY | O_CREAT | O_TRUNC)
            if let contents { try handle.write(contentsOf: contents) }
            try handle.close()
            return true
        } catch {
            return false
        }
    }

    // ---- folders ----------------------------------------------------------

    /// Makes a folder at `path`. withIntermediateDirectories also makes the
    /// folders above it that aren't there yet, and doesn't mind if `path`
    /// already is a folder.
    public func createDirectory(atPath path: String, withIntermediateDirectories: Bool = false) throws(KOSError) {
        if withIntermediateDirectories {
            var isDir = false
            if fileExists(atPath: path, isDirectory: &isDir) {
                if isDir { return }
                throw KOSError(code: EEXIST, path: path)
            }
            let parent = parentPath(path)
            if !parent.isEmpty && parent != path {
                try createDirectory(atPath: parent, withIntermediateDirectories: true)
            }
        }
        if mkdir(path, 0o755) != 0 { throw KOSError.last(path: path) }
    }

    /// The program's current folder.
    public var currentDirectoryPath: String {
        var buf = [CChar](repeating: 0, count: 1024)
        guard getcwd(&buf, buf.count) != nil else { return "/" }
        return String(cString: buf)
    }

    /// Makes `path` the program's current folder. Returns whether it could.
    @discardableResult
    public func changeCurrentDirectoryPath(_ path: String) -> Bool {
        chdir(path) == 0
    }

    // ---- moving, copying, removing ----------------------------------------

    /// Moves (or renames) `src` to `dst`.
    public func moveItem(atPath src: String, toPath dst: String) throws(KOSError) {
        if rename(src, dst) != 0 { throw KOSError.last(path: src) }
    }

    /// Copies the file or folder (with everything in it) at `src` to `dst`,
    /// which mustn't exist yet.
    public func copyItem(atPath src: String, toPath dst: String) throws(KOSError) {
        if fileExists(atPath: dst) { throw KOSError(code: EEXIST, path: dst) }
        if try attributesOfItem(atPath: src).isDirectory {
            try createDirectory(atPath: dst)
            for name in try contentsOfDirectory(atPath: src) {
                try copyItem(atPath: joinPath(src, name), toPath: joinPath(dst, name))
            }
        } else {
            guard let data = contents(atPath: src) else { throw KOSError.last(path: src) }
            let handle = try FileHandle(path: dst, flags: O_WRONLY | O_CREAT | O_TRUNC)
            try handle.write(contentsOf: data)
            try handle.close()
        }
    }

    /// Removes the file, or the folder and everything in it, at `path`.
    public func removeItem(atPath path: String) throws(KOSError) {
        if try attributesOfItem(atPath: path).isDirectory {
            for name in try contentsOfDirectory(atPath: path) {
                try removeItem(atPath: joinPath(path, name))
            }
            if rmdir(path) != 0 { throw KOSError.last(path: path) }
        } else {
            if unlink(path) != 0 { throw KOSError.last(path: path) }
        }
    }
}

/// `dir` + "/" + `name`, without doubling the slash.
private func joinPath(_ dir: String, _ name: String) -> String {
    dir.hasSuffix("/") ? dir + name : dir + "/" + name
}

/// `path` without its last part: "/a/b" -> "/a", "/a" -> "/", "a" -> "".
private func parentPath(_ path: String) -> String {
    var bytes = Array(path.utf8)
    while bytes.count > 1 && bytes.last == UInt8(ascii: "/") { bytes.removeLast() }
    guard let slash = bytes.lastIndex(of: UInt8(ascii: "/")) else { return "" }
    return slash == 0 ? "/" : String(decoding: bytes[..<slash], as: UTF8.self)
}

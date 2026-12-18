import KOSC

/// Why a KOSFoundation call failed: the C library's errno (errno.h), and
/// the path it was about, if any.
///
///     do {
///         try FileManager.default.removeItem(atPath: "/nope")
///     } catch {
///         print(error.description)   // "/nope: no such file"
///     }
public struct KOSError: Error, Equatable, CustomStringConvertible {
    /// An errno value: ENOENT, EACCES, ...
    public var code: Int32
    /// The file or folder the call was about, if there was one.
    public var path: String?

    public init(code: Int32, path: String? = nil) {
        self.code = code
        self.path = path
    }

    /// The error the last failed C call left in errno.
    public static func last(path: String? = nil) -> KOSError {
        // errno is a macro for the calling thread's, which Swift can't see.
        KOSError(code: __errno_location().pointee, path: path)
    }

    /// What went wrong, in words (strerror).
    public var message: String { String(cString: strerror(code)) }

    public var description: String {
        if let path { return "\(path): \(message)" }
        return message
    }

    /// There's no such file or folder.
    public var isNotFound: Bool { code == ENOENT }
    /// This user may not do that.
    public var isPermissionDenied: Bool { code == EACCES || code == EPERM }
    /// Something is already there.
    public var isAlreadyExists: Bool { code == EEXIST }
}

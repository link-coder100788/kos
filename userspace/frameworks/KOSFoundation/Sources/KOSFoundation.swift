// KOSFoundation: the basic Swift API for KOS programs, after Apple's
// Foundation: Data, FileManager, FileHandle, ProcessInfo, Date and String
// helpers, on top of the KOS C library.
//
//     import KOSFoundation
//
//     let files = try FileManager.default.contentsOfDirectory(atPath: "/bin")
//     print(files.count)
//
// Like Apple's Foundation re-exports Darwin, this re-exports the C library
// (KOSC), so a program that imports KOSFoundation can also call exit(),
// strlen(), canvas_open() and the rest directly.
//
// It's built with Embedded Swift, which leaves out reflection, Codable,
// `any Protocol` values and untyped `throws`. So everything here that can
// fail throws one type, KOSError: `throws(KOSError)`.

@_exported import KOSC

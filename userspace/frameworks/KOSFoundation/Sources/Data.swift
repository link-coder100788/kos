/// Bytes in memory: a file's contents, what came over the network, ...
///
///     var data = Data("hello".utf8)
///     data.append(0x21)
///     print(String(decoding: data, as: UTF8.self))   // "hello!"
///
/// It's a collection of UInt8, so the usual collection functions (count,
/// for-in, map, first, append(contentsOf:) ...) work on it.
public struct Data: Hashable, CustomStringConvertible {
    private var inner: [UInt8]

    public init() { inner = [] }

    /// `count` zero bytes.
    public init(count: Int) { inner = [UInt8](repeating: 0, count: count) }

    public init<S: Sequence>(_ bytes: S) where S.Element == UInt8 { inner = Array(bytes) }

    /// A copy of `count` bytes at `bytes`.
    public init(bytes: UnsafeRawPointer, count: Int) {
        inner = Array(UnsafeRawBufferPointer(start: bytes, count: count))
    }

    /// The bytes, for passing to a C function, for the time `body` runs.
    public func withUnsafeBytes<R, E: Error>(_ body: (UnsafeRawBufferPointer) throws(E) -> R) throws(E) -> R {
        // Array's version rethrows an untyped error, which Embedded Swift
        // can't carry, so the error travels out in a Result.
        let result = inner.withUnsafeBytes { buf in Result { () throws(E) -> R in try body(buf) } }
        return try result.get()
    }

    /// The bytes, to change in place (e.g. a C function filling them), for
    /// the time `body` runs.
    public mutating func withUnsafeMutableBytes<R, E: Error>(_ body: (UnsafeMutableRawBufferPointer) throws(E) -> R) throws(E) -> R {
        let result = inner.withUnsafeMutableBytes { buf in Result { () throws(E) -> R in try body(buf) } }
        return try result.get()
    }

    /// The bytes in `range`, as a Data of their own.
    public func subdata(in range: Range<Int>) -> Data { Data(inner[range]) }

    /// "12 bytes", like Apple's.
    public var description: String { "\(inner.count) bytes" }
}

extension Data: RandomAccessCollection, MutableCollection, RangeReplaceableCollection {
    public typealias Index = Int
    public typealias Element = UInt8

    public var startIndex: Int { 0 }
    public var endIndex: Int { inner.count }

    public subscript(position: Int) -> UInt8 {
        get { inner[position] }
        set { inner[position] = newValue }
    }

    public mutating func replaceSubrange<C: Collection>(_ subrange: Range<Int>, with newElements: C) where C.Element == UInt8 {
        inner.replaceSubrange(subrange, with: newElements)
    }

    public mutating func reserveCapacity(_ n: Int) { inner.reserveCapacity(n) }
}

extension Data: ExpressibleByArrayLiteral {
    public init(arrayLiteral elements: UInt8...) { inner = elements }
}

extension String {
    /// Text encodings Data converts with. KOS's text is all UTF-8.
    public enum Encoding: Sendable {
        case utf8
    }

    /// The text in `data`, or nil if it isn't valid in `encoding`.
    /// (String(decoding: data, as: UTF8.self) never fails: it puts U+FFFD
    /// in place of anything invalid.)
    public init?(data: Data, encoding: Encoding) {
        guard let s = String(validating: data, as: UTF8.self) else { return nil }
        self = s
    }

    /// This text's bytes in `encoding`. Never nil for UTF-8.
    public func data(using encoding: Encoding) -> Data? { Data(utf8) }
}

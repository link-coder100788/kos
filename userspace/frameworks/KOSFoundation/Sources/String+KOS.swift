// The String functions programs reach for that Embedded Swift's standard
// library doesn't have, with Apple Foundation's names.

extension StringProtocol {
    /// Whether `other` appears in this text.
    public func contains(_ other: some StringProtocol) -> Bool {
        firstUTF8Offset(of: other) != nil
    }

    /// The text split at each `separator`; empty parts are kept, like
    /// Apple's: "a,,b" -> ["a", "", "b"].
    public func components(separatedBy separator: some StringProtocol) -> [String] {
        let text = Array(utf8), sep = Array(separator.utf8)
        guard !sep.isEmpty else { return [String(self)] }
        var parts: [String] = []
        var start = 0, i = 0
        while i + sep.count <= text.count {
            if text[i..<i + sep.count].elementsEqual(sep) {
                parts.append(String(decoding: text[start..<i], as: UTF8.self))
                i += sep.count
                start = i
            } else {
                i += 1
            }
        }
        parts.append(String(decoding: text[start...], as: UTF8.self))
        return parts
    }

    /// The text with every `target` replaced by `replacement`.
    public func replacingOccurrences(of target: some StringProtocol, with replacement: some StringProtocol) -> String {
        let parts = components(separatedBy: target)
        var out = parts[0]
        for part in parts.dropFirst() { out += String(replacement) + part }
        return out
    }

    /// The text without spaces, tabs and newlines at either end.
    public func trimmingWhitespace() -> String {
        let bytes = Array(utf8)
        func isSpace(_ b: UInt8) -> Bool { b == 0x20 || b == 0x09 || b == 0x0A || b == 0x0D }
        guard let first = bytes.firstIndex(where: { !isSpace($0) }),
              let last = bytes.lastIndex(where: { !isSpace($0) }) else { return "" }
        return String(decoding: bytes[first...last], as: UTF8.self)
    }

    /// Where `other` first starts, in UTF-8 bytes from the start.
    private func firstUTF8Offset(of other: some StringProtocol) -> Int? {
        let text = Array(utf8), needle = Array(other.utf8)
        if needle.isEmpty { return 0 }
        guard needle.count <= text.count else { return nil }
        for i in 0...(text.count - needle.count) where text[i..<i + needle.count].elementsEqual(needle) {
            return i
        }
        return nil
    }
}


import Foundation

/// Extracts the IPv4 addresses from a DNS response.
///
/// The include side of split tunneling is an address set, so a name that matches
/// a preset is useless unless its resolved addresses reach the tunnel. A live
/// measurement made the point: `cdninstagram.com` has no A records at all, while
/// `scontent-vie1-1.cdninstagram.com` answers `31.13.84.52` — resolving the
/// preset's apex domains never yields the address the app actually dials.
///
/// Only what is needed is parsed: the answer section's A records. Names in the
/// answer section are usually compression pointers, so they are skipped rather
/// than followed.
enum DNSAnswerParser {
    /// Returns the A records of a response message, in wire order.
    static func ipv4Addresses(from message: Data) -> [String] {
        guard message.count > 12 else { return [] }

        // Header: QR/opcode/flags, then four 16-bit counts.
        let flags = UInt16(message[2]) << 8 | UInt16(message[3])
        let isResponse = (flags & 0x8000) != 0
        guard isResponse else { return [] }

        let questionCount = Int(UInt16(message[4]) << 8 | UInt16(message[5]))
        let answerCount = Int(UInt16(message[6]) << 8 | UInt16(message[7]))
        guard answerCount > 0 else { return [] }

        var offset = 12

        // Skip the questions: a name, then QTYPE + QCLASS.
        for _ in 0..<questionCount {
            guard let next = skipName(message, from: offset) else { return [] }
            offset = next + 4
            if offset > message.count { return [] }
        }

        var addresses: [String] = []

        for _ in 0..<answerCount {
            guard let afterName = skipName(message, from: offset) else { break }
            // TYPE (2) CLASS (2) TTL (4) RDLENGTH (2)
            guard afterName + 10 <= message.count else { break }

            let type = UInt16(message[afterName]) << 8 | UInt16(message[afterName + 1])
            let rdLength = Int(UInt16(message[afterName + 8]) << 8 | UInt16(message[afterName + 9]))
            let rdataStart = afterName + 10

            guard rdataStart + rdLength <= message.count else { break }

            // TYPE 1 = A, class IN, RDLENGTH 4
            if type == 1, rdLength == 4 {
                let ip = "\(message[rdataStart]).\(message[rdataStart + 1])."
                    + "\(message[rdataStart + 2]).\(message[rdataStart + 3])"
                addresses.append(ip)
            }

            offset = rdataStart + rdLength
        }

        return addresses
    }

    /// Walks a (possibly compressed) name and returns the offset just past it.
    private static func skipName(_ message: Data, from start: Int) -> Int? {
        var offset = start

        while offset < message.count {
            let length = Int(message[offset])

            if length == 0 {
                return offset + 1
            }

            // A compression pointer ends the name in this position; the two
            // bytes are all that belong to it here.
            if length & 0xC0 == 0xC0 {
                return offset + 2
            }

            offset += 1 + length
        }

        return nil
    }
}

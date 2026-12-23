// Contract test for DNSAnswerParser (client/platforms/ios/DNSAnswerParser.swift).
//
// Why it matters: the include side of split tunneling is an address set, and a
// live measurement showed the preset's apex domain has no A records at all
// (`cdninstagram.com` -> nothing) while the host the app dials answers from a
// different address (`scontent-vie1-1.cdninstagram.com` -> 31.13.84.52). So the
// proxy has to read the addresses out of the upstream response.
//
// Run:
//   swiftc -O tests/dns_answer_parser_test.swift \
//     client/platforms/ios/DNSAnswerParser.swift -o /tmp/dns_answer_parser_test && \
//   /tmp/dns_answer_parser_test

import Foundation

@main
struct DNSAnswerParserTest {
    static var failures = 0

    static func check(_ condition: Bool, _ what: String) {
        if !condition {
            print("FAIL: \(what)")
            failures += 1
        }
    }

    /// Builds a response for `name` with the given A records.
    static func buildResponse(name: String, addresses: [String], compressed: Bool) -> Data {
        var bytes: [UInt8] = []

        // Header: id, flags (QR=1, RD=1, RA=1), QDCOUNT=1, ANCOUNT=n, NS=0, AR=0
        bytes += [0x12, 0x34, 0x81, 0x80]
        bytes += [0x00, 0x01]
        bytes += [0x00, UInt8(addresses.count)]
        bytes += [0x00, 0x00, 0x00, 0x00]

        // Question
        for label in name.split(separator: ".") {
            bytes.append(UInt8(label.count))
            bytes += Array(label.utf8)
        }
        bytes.append(0x00)
        bytes += [0x00, 0x01, 0x00, 0x01]   // QTYPE A, QCLASS IN

        // Answers
        for address in addresses {
            if compressed {
                bytes += [0xC0, 0x0C]        // pointer to the question name
            } else {
                for label in name.split(separator: ".") {
                    bytes.append(UInt8(label.count))
                    bytes += Array(label.utf8)
                }
                bytes.append(0x00)
            }
            bytes += [0x00, 0x01, 0x00, 0x01]     // TYPE A, CLASS IN
            bytes += [0x00, 0x00, 0x00, 0x3C]     // TTL 60
            bytes += [0x00, 0x04]                 // RDLENGTH
            let octets = address.split(separator: ".").map { UInt8($0)! }
            bytes += octets
        }

        return Data(bytes)
    }

    static func main() {
        // Compressed answer name (the normal shape on the wire).
        let compressed = buildResponse(name: "scontent-vie1-1.cdninstagram.com",
                                       addresses: ["31.13.84.52"], compressed: true)
        let gotCompressed = DNSAnswerParser.ipv4Addresses(from: compressed)
        check(gotCompressed == ["31.13.84.52"],
              "compressed answer yields the address, got \(gotCompressed)")

        // Several records keep wire order.
        let multi = buildResponse(name: "example.com",
                                  addresses: ["93.184.216.34", "10.0.0.7"], compressed: true)
        let gotMulti = DNSAnswerParser.ipv4Addresses(from: multi)
        check(gotMulti == ["93.184.216.34", "10.0.0.7"],
              "two records in order, got \(gotMulti)")

        // Uncompressed names are handled too.
        let plain = buildResponse(name: "example.com",
                                  addresses: ["1.2.3.4"], compressed: false)
        check(DNSAnswerParser.ipv4Addresses(from: plain) == ["1.2.3.4"],
              "uncompressed answer yields the address")

        // A query (QR=0) is not a response and must yield nothing.
        var query = buildResponse(name: "example.com", addresses: ["1.2.3.4"], compressed: true)
        query[2] = 0x01                        // clear the QR bit
        check(DNSAnswerParser.ipv4Addresses(from: query).isEmpty,
              "query is not parsed as an answer")

        // Truncated and empty input must not crash or invent addresses.
        check(DNSAnswerParser.ipv4Addresses(from: Data()).isEmpty, "empty input")
        check(DNSAnswerParser.ipv4Addresses(from: Data([0x12, 0x34])).isEmpty, "short input")
        let full = buildResponse(name: "example.com", addresses: ["1.2.3.4"], compressed: true)
        check(DNSAnswerParser.ipv4Addresses(from: full.prefix(20)).isEmpty,
              "truncated response yields nothing")

        if failures == 0 {
            print("dns_answer_parser_test: all assertions passed")
        }
        exit(failures == 0 ? 0 : 1)
    }
}

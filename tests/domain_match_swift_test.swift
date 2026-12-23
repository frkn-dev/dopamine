// Contract test for suffix-based domain matching
// (client/platforms/ios/DomainMatch.swift, shared by the DNS proxy).
//
// The regression it exists for: presets list apex domains, but a live iOS run
// captured "pbs.twimg.com" resolving through "pbs.twimg.com.cdn.cloudflare.net",
// so matching must be suffix- and boundary-aware, and must run on the queried
// name rather than the CNAME target.
//
// Run:
//   swiftc -O tests/domain_match_swift_test.swift \
//     client/platforms/ios/DomainMatch.swift -o /tmp/domain_match_swift && \
//   /tmp/domain_match_swift
//
// Exit code 0 = every assertion passed.

import Foundation

@main
struct DomainMatchTest {
    static var failures = 0

    static func checkMatch(_ host: String, _ domain: String, _ expected: Bool) {
        let actual = DomainMatch.matches(host, domain)
        if actual != expected {
            print("FAIL: matches(\"\(host)\", \"\(domain)\") = \(actual), expected \(expected)")
            failures += 1
        }
    }

    static func check(_ condition: Bool, _ what: String) {
        if !condition {
            print("FAIL: \(what)")
            failures += 1
        }
    }

    static func main() {
        // Exact host matches its own entry.
        checkMatch("openai.com", "openai.com", true)

        // Subdomains match the apex entry — the whole point.
        checkMatch("api.openai.com", "openai.com", true)
        checkMatch("auth.openai.com", "openai.com", true)
        checkMatch("chat.openai.com", "openai.com", true)

        // CNAME targets do NOT match; the queried name does.
        checkMatch("pbs.twimg.com.cdn.cloudflare.net", "twimg.com", false)
        checkMatch("pbs.twimg.com", "twimg.com", true)
        checkMatch("dualstack.video.twitter.map.fastly.net", "twitter.com", false)
        checkMatch("video.twimg.com", "twimg.com", true)

        // Label boundary: an infix is not a suffix.
        checkMatch("notopenai.com", "openai.com", false)
        checkMatch("xopenai.com", "openai.com", false)
        checkMatch("netflix.com", "x.com", false)
        checkMatch("notmail.ru", "mail.ru", false)
        checkMatch("mail.ru", "mail.ru", true)
        checkMatch("e.mail.ru", "mail.ru", true)

        // Case and trailing dot normalise away.
        checkMatch("API.OpenAI.COM", "openai.com", true)
        checkMatch("api.openai.com.", "openai.com", true)
        checkMatch("api.openai.com", "OpenAI.com.", true)

        // Empty / malformed input never matches.
        checkMatch("", "openai.com", false)
        checkMatch("openai.com", "", false)
        checkMatch("api openai.com", "openai.com", false)

        // matchesAny / firstMatch agree with matches.
        let presets = ["x.com", "openai.com"]
        check(DomainMatch.matchesAny("api.openai.com", presets),
              "matchesAny finds openai.com for api.openai.com")
        check(!DomainMatch.matchesAny("example.org", presets),
              "matchesAny rejects an unrelated host")
        check(DomainMatch.firstMatch("api.openai.com", presets) == "openai.com",
              "firstMatch returns the entry, not the host")

        if failures == 0 {
            print("domain_match_swift_test: all assertions passed")
        }
        exit(failures == 0 ? 0 : 1)
    }
}

import Foundation

/// Suffix-based domain matching for split-tunneling presets.
///
/// The catalog lists apex domains ("openai.com"), but apps dial subdomains, so
/// matching has to be suffix- and boundary-aware:
///
///     matches("api.openai.com", "openai.com")      -> true
///     matches("notopenai.com",  "openai.com")      -> false   label boundary
///     matches("openai.com.evil.tld", "openai.com") -> false   not a suffix
///
/// Classification must run on the QUERIED name, never on a CNAME target: a live
/// run resolved "pbs.twimg.com" through "pbs.twimg.com.cdn.cloudflare.net", and
/// that canonical name is not a subdomain of the preset's "twimg.com".
enum DomainMatch {
    /// Lower-cases and strips a trailing dot. Returns nil for anything that
    /// cannot be a hostname, so a URL can never be smuggled in as a domain.
    static func normalize(_ host: String) -> String? {
        var out = host.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        while out.hasSuffix(".") {
            out.removeLast()
        }

        guard !out.isEmpty else { return nil }

        for scalar in out.unicodeScalars {
            let isAllowed = CharacterSet.alphanumerics.contains(scalar)
                || scalar == "-" || scalar == "." || scalar == "_"
            if !isAllowed {
                return nil
            }
        }
        return out
    }

    /// True when `host` equals `domain` or is a subdomain of it.
    static func matches(_ host: String, _ domain: String) -> Bool {
        guard let h = normalize(host), let d = normalize(domain) else {
            return false
        }

        if h == d { return true }
        guard h.hasSuffix(d) else { return false }

        // The separator must be the label boundary, otherwise an infix matches.
        let boundaryIndex = h.index(h.endIndex, offsetBy: -(d.count + 1))
        return h[boundaryIndex] == "."
    }

    /// True when any entry matches `host`.
    static func matchesAny(_ host: String, _ domains: [String]) -> Bool {
        for domain in domains where matches(host, domain) {
            return true
        }
        return false
    }

    /// Returns the first matching entry, or nil. Presets need the entry itself
    /// so a decision can be attributed in the log.
    static func firstMatch(_ host: String, _ domains: [String]) -> String? {
        for domain in domains where matches(host, domain) {
            return domain
        }
        return nil
    }
}

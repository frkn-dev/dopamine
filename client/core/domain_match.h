#pragma once

#include <QString>
#include <QStringList>

namespace frkn {

// Domain matching for split-tunneling presets.
//
// The catalog lists apex domains ("openai.com"), but apps dial subdomains and
// CDNs canonicalise to their own hostnames ("pbs.twimg.com.cdn.cloudflare.net"
// was measured live on iOS). Matching therefore has to be suffix-based and
// boundary-aware:
//
//   matches("api.openai.com", "openai.com")     -> true
//   matches("openai.com",     "openai.com")     -> true
//   matches("notopenai.com",  "openai.com")     -> false   (label boundary)
//   matches("openai.com.evil.tld", "openai.com")-> false   (not a suffix)
//
// It must never match a mere infix: a preset for "x.com" must not capture
// "netflix.com", and "mail.ru" must not capture "notmail.ru".
class DomainMatch
{
public:
    /// Lower-cases and strips a trailing dot so "Example.COM." and "example.com"
    /// compare equal. Returns an empty string for input that cannot be a host.
    static QString normalize(const QString &host)
    {
        QString out = host.trimmed().toLower();
        while (out.endsWith(QLatin1Char('.'))) {
            out.chop(1);
        }

        // A hostname must be non-empty, ASCII-ish and free of separators.
        if (out.isEmpty()) {
            return {};
        }
        for (const QChar ch : out) {
            if (!(ch.isLetterOrNumber() || ch == QLatin1Char('-') || ch == QLatin1Char('.')
                  || ch == QLatin1Char('_'))) {
                return {};
            }
        }
        return out;
    }

    /// True when `host` equals `domain` or is a subdomain of it.
    /// Both arguments are normalized internally, so callers may pass raw values.
    static bool matches(const QString &host, const QString &domain)
    {
        const QString h = normalize(host);
        const QString d = normalize(domain);

        if (h.isEmpty() || d.isEmpty()) {
            return false;
        }

        if (h == d) {
            return true;
        }

        // The separator has to be the boundary: "a.openai.com" ends with
        // ".openai.com", while "notopenai.com" does not.
        if (!h.endsWith(d)) {
            return false;
        }

        const int boundary = h.size() - d.size() - 1;
        return boundary >= 0 && h.at(boundary) == QLatin1Char('.');
    }

    /// True when any entry of `domains` matches `host`.
    static bool matchesAny(const QString &host, const QStringList &domains)
    {
        for (const QString &domain : domains) {
            if (matches(host, domain)) {
                return true;
            }
        }
        return false;
    }

    /// Returns the first matching entry, or an empty string when none matches.
    /// Presets need the entry itself to log and to attribute a decision.
    static QString firstMatch(const QString &host, const QStringList &domains)
    {
        for (const QString &domain : domains) {
            if (matches(host, domain)) {
                return domain;
            }
        }
        return {};
    }
};

} // namespace frkn

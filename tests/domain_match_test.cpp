// Contract test for suffix-based domain matching (client/core/domain_match.h).
//
// The regression it exists for: split-tunnel presets list apex domains, but
// apps dial subdomains and CDNs canonicalise to their own hostnames. A live iOS
// run captured "pbs.twimg.com.cdn.cloudflare.net" for a preset that only knows
// "x.com"/"twitter.com", so matching must be suffix- and boundary-aware.
//
// Build & run (macOS, Qt from the repo's toolchain):
//   QT=~/c/6.10.1/6.10.1/macos
//   clang++ -std=c++20 -fPIC tests/domain_match_test.cpp \
//     -I client/core -I $QT/lib/QtCore.framework/Headers \
//     -F $QT/lib -framework QtCore -Wl,-rpath,$QT/lib \
//     -o /tmp/domain_match_test && /tmp/domain_match_test
//
// Exit code 0 = every assertion passed.

#include <QString>
#include <QStringList>

#include <cstdio>

#include "domain_match.h"

static int failures = 0;

static void check(bool condition, const char *what)
{
    if (!condition) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

static void checkMatch(const char *host, const char *domain, bool expected)
{
    const bool actual = frkn::DomainMatch::matches(QString::fromUtf8(host),
                                                  QString::fromUtf8(domain));
    if (actual != expected) {
        std::printf("FAIL: matches(\"%s\", \"%s\") = %s, expected %s\n",
                    host, domain, actual ? "true" : "false",
                    expected ? "true" : "false");
        ++failures;
    }
}

int main()
{
    // Exact host matches its own entry.
    checkMatch("openai.com", "openai.com", true);

    // Subdomains match the apex entry — this is the whole point.
    checkMatch("api.openai.com", "openai.com", true);
    checkMatch("auth.openai.com", "openai.com", true);
    checkMatch("chat.openai.com", "openai.com", true);

    // Deep CDN canonical names do NOT match the apex entry: the CNAME target is
    // a different domain, "pbs.twimg.com.cdn.cloudflare.net" is not a suffix of
    // "twimg.com". Classification must therefore run on the QUERIED name
    // ("pbs.twimg.com", which does match), never on the CNAME target.
    checkMatch("pbs.twimg.com.cdn.cloudflare.net", "twimg.com", false);
    checkMatch("pbs.twimg.com", "twimg.com", true);
    checkMatch("dualstack.video.twitter.map.fastly.net", "twitter.com", false);
    checkMatch("video.twimg.com", "twimg.com", true);

    // Label boundary: an infix is not a suffix.
    checkMatch("notopenai.com", "openai.com", false);
    checkMatch("xopenai.com", "openai.com", false);

    // A longer suffix is not a subdomain of a shorter unrelated entry.
    checkMatch("openai.com.evil.tld", "openai.com", false);
    checkMatch("netflix.com", "x.com", false);
    checkMatch("notmail.ru", "mail.ru", false);
    checkMatch("mail.ru", "mail.ru", true);
    checkMatch("e.mail.ru", "mail.ru", true);

    // Case and trailing dot normalise away.
    checkMatch("API.OpenAI.COM", "openai.com", true);
    checkMatch("api.openai.com.", "openai.com", true);
    checkMatch("api.openai.com", "OpenAI.com.", true);

    // Empty / malformed input never matches.
    checkMatch("", "openai.com", false);
    checkMatch("openai.com", "", false);
    checkMatch("api openai.com", "openai.com", false);

    // matchesAny / firstMatch agree with matches.
    const QStringList presets{ "x.com", "openai.com" };
    check(frkn::DomainMatch::matchesAny("api.openai.com", presets),
          "matchesAny finds openai.com for api.openai.com");
    check(!frkn::DomainMatch::matchesAny("example.org", presets),
          "matchesAny rejects an unrelated host");
    check(frkn::DomainMatch::firstMatch("api.openai.com", presets)
              == QStringLiteral("openai.com"),
          "firstMatch returns the entry, not the host");

    // normalize rejects separators so a URL cannot be smuggled in as a host.
    check(frkn::DomainMatch::normalize("https://openai.com").isEmpty(),
          "normalize rejects a URL");

    if (failures == 0) {
        std::printf("domain_match_test: all assertions passed\n");
    }
    return failures == 0 ? 0 : 1;
}

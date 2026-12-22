// Contract test for the IPv4 -> CIDR collapsing used by the split-tunneling
// preset resolver (client/core/cidr_collapse.h).
//
// The regression it exists for: VpnConnection::appendSplitTunnelingConfig()
// resolved each preset domain and kept only ONE address per hostname (a `break`
// inside the address loop). youtube.com answers with a whole run of addresses
// (142.251.150.4 .. 142.251.157.4), so seven of eight went through the tunnel
// while one bypassed it — the site opened or failed depending on which address
// the resolver happened to return first.
//
// Build & run (macOS, Qt from the repo's toolchain):
//   QT=~/c/6.10.1/6.10.1/macos
//   clang++ -std=c++20 -fPIC tests/cidr_collapse_test.cpp \
//     -I client/core -I $QT/lib/QtCore.framework/Headers \
//     -F $QT/lib -framework QtCore -Wl,-rpath,$QT/lib \
//     -o /tmp/cidr_collapse_test && /tmp/cidr_collapse_test
//
// Exit code 0 = every assertion passed.

#include <QString>
#include <QStringList>

#include <cstdio>

#include "cidr_collapse.h"

namespace
{
    int g_failures = 0;

    void check(bool condition, const char *what)
    {
        if (!condition) {
            std::printf("FAIL: %s\n", what);
            ++g_failures;
        }
    }

    void checkList(const QStringList &actual, const QStringList &expected, const char *what)
    {
        if (actual != expected) {
            std::printf("FAIL: %s\n  expected: %s\n  actual:   %s\n", what,
                        qPrintable(expected.join(", ")), qPrintable(actual.join(", ")));
            ++g_failures;
        }
    }

    quint32 ip(const char *text)
    {
        const QStringList parts = QString::fromLatin1(text).split('.');
        return (parts.at(0).toUInt() << 24) | (parts.at(1).toUInt() << 16)
                | (parts.at(2).toUInt() << 8) | parts.at(3).toUInt();
    }
}

int main()
{
    // A single address stays a single /32.
    checkList(CidrCollapse::collapseToStrings({ ip("142.251.150.4") }),
              { "142.251.150.4/32" }, "single address -> /32");

    // The youtube.com shape: 142.251.150.4 .. 142.251.154.4, one address per /24.
    // These are NOT contiguous, so nothing may be collapsed away — but every one
    // of them has to survive, which is exactly what the old `break` broke.
    const QStringList youtube = CidrCollapse::collapseToStrings({
        ip("142.251.150.4"), ip("142.251.151.4"), ip("142.251.152.4"),
        ip("142.251.153.4"), ip("142.251.154.4"), ip("142.251.155.4"),
        ip("142.251.156.4"), ip("142.251.157.4"),
    });
    check(youtube.size() == 8, "all eight youtube addresses survive");
    check(youtube.contains("142.251.155.4/32"), "the eighth address is present");

    // A genuinely contiguous run collapses to one block: .144.6 .. .144.13 -> /29.
    checkList(CidrCollapse::collapseToStrings({
                  ip("142.251.144.6"), ip("142.251.144.7"), ip("142.251.144.8"),
                  ip("142.251.144.9"), ip("142.251.144.10"), ip("142.251.144.11"),
                  ip("142.251.144.12"), ip("142.251.144.13"),
              }),
              { "142.251.144.6/31", "142.251.144.8/30", "142.251.144.12/31" },
              "contiguous run collapses into aligned blocks");

    // A whole aligned /24 becomes exactly one route.
    QVector<quint32> full24;
    for (quint32 i = 0; i < 256; ++i) {
        full24.append(ip("192.178.40.0") + i);
    }
    checkList(CidrCollapse::collapseToStrings(full24), { "192.178.40.0/24" },
              "a full /24 collapses to one route");

    // Duplicates never produce extra routes.
    checkList(CidrCollapse::collapseToStrings({
                  ip("172.217.19.4"), ip("172.217.19.4"), ip("172.217.19.4") }),
              { "172.217.19.4/32" }, "duplicates collapse to one route");

    // Addresses already covered by a preset CIDR are dropped, not duplicated.
    QVector<CidrCollapse::Block> existing;
    existing.append(CidrCollapse::Block{ ip("142.251.144.0"), 21 }); // 144.0 - 151.255
    checkList(CidrCollapse::collapseToStrings({
                  ip("142.251.150.4"), ip("142.251.145.1"), ip("172.217.19.4") },
                  existing),
              { "172.217.19.4/32" }, "addresses inside an existing CIDR are dropped");

    // The whole collapse must stay correct at the very edges of the space.
    checkList(CidrCollapse::collapseToStrings({ ip("0.0.0.0"), ip("255.255.255.255") }),
              { "0.0.0.0/32", "255.255.255.255/32" }, "space edges do not overflow");

    // No input, no routes.
    check(CidrCollapse::collapseToStrings({}).isEmpty(), "empty input -> empty output");

    if (g_failures == 0) {
        std::printf("ALL PASS\n");
        return 0;
    }
    std::printf("%d FAILURE(S)\n", g_failures);
    return 1;
}

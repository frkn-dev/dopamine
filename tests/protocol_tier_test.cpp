// Contract test for the auto-select protocol tiers
// (client/ui/controllers/protocol_tier.h).
//
// Standalone QtCore-only program, same pattern as the other tests in this
// directory: it compiles the very header the app calls from
// ConnectionController::tierForRow(), so the ordering the test pins is the
// ordering the app runs.
//
// The regression it exists for: AmneziaWG Mobile used to have its own tier 0,
// above everything. Mobile is the same protocol on a different entry port, so a
// slow mobile endpoint always beat a fast plain AWG one. Mobile now shares the
// AWG tier and the two compete on measured RTT.
//
// Build & run (macOS, Qt from the repo's toolchain):
//   QT=~/c/6.10.1/6.10.1/macos
//   clang++ -std=c++20 -fPIC tests/protocol_tier_test.cpp \
//     -I client/ui/controllers -I $QT/lib/QtCore.framework/Headers \
//     -F $QT/lib -framework QtCore -Wl,-rpath,$QT/lib \
//     -o /tmp/protocol_tier_test && /tmp/protocol_tier_test
//
// Exit code 0 = every assertion passed.

#include <QString>
#include <QStringList>

#include <cstdio>

#include "protocol_tier.h"

namespace
{
int failures = 0;

void checkTier(const char *what, const QString &protocol, bool vlessCdn, int expected)
{
    const int got = protocol_tier::tierOf(protocol, vlessCdn);
    if (got != expected) {
        std::printf("not ok %s: got %d, expected %d\n", what, got, expected);
        ++failures;
    } else {
        std::printf("ok   %s = %d\n", what, got);
    }
}

void check(bool what, const char *label)
{
    if (!what) {
        std::printf("not ok %s\n", label);
        ++failures;
    } else {
        std::printf("ok   %s\n", label);
    }
}
} // namespace

int main()
{
    // (a) The order the product asks for: AWG first, then Hysteria2, WireGuard,
    //     a CDN-fronted VLESS, a direct VLESS, everything else last.
    checkTier("awg", "awg", false, protocol_tier::kAwg);
    checkTier("hysteria2", "hysteria2", false, protocol_tier::kHysteria2);
    checkTier("wireguard", "wireguard", false, protocol_tier::kWireGuard);
    checkTier("vless via CDN", "vless", true, protocol_tier::kVlessCdn);
    checkTier("vless direct", "vless", false, protocol_tier::kVless);
    checkTier("unknown protocol", "mtproto", false, protocol_tier::kOther);

    // (b) The regression: mobile has no tier of its own. The canonical tag for a
    //     mobile row is "awg" (frkn::canonicalServiceProtocol maps awg-mobile /
    //     AmneziaWgMobile to it) — and the raw spelling must land on the same
    //     tier too, never above it and never down in "everything else".
    checkTier("canonical mobile tag", "awg", false, protocol_tier::kAwg);
    checkTier("raw awg-mobile tag", "awg-mobile", false, protocol_tier::kAwg);
    checkTier("raw AmneziaWgMobile tag", "AmneziaWgMobile", false, protocol_tier::kAwg);
    check(protocol_tier::tierOf("awg-mobile") == protocol_tier::tierOf("awg"),
          "mobile and plain AWG share one tier");
    check(protocol_tier::kAwg < protocol_tier::kHysteria2, "awg outranks hysteria2");
    check(protocol_tier::kHysteria2 < protocol_tier::kWireGuard, "hysteria2 outranks wireguard");
    check(protocol_tier::kWireGuard < protocol_tier::kVlessCdn, "wireguard outranks vless-cdn");
    check(protocol_tier::kVlessCdn < protocol_tier::kVless, "vless-cdn outranks vless");
    check(protocol_tier::kVless < protocol_tier::kOther, "vless outranks everything else");

    // (c) Nothing can be cheaper than the AWG tier: if this ever fails, some
    //     protocol got promoted above AmneziaWG again.
    const QStringList all { "awg", "hysteria2", "wireguard", "vless", "mtproto" };
    for (const QString &protocol : all) {
        const int tier = protocol_tier::tierOf(protocol, false);
        if (protocol != QLatin1String("awg")) {
            check(tier > protocol_tier::kAwg,
                  qPrintable(QStringLiteral("%1 is below awg").arg(protocol)));
        }
    }

    // (d) The helper the controller uses for the "best tier present" rule.
    check(protocol_tier::outranks(protocol_tier::kAwg, protocol_tier::kHysteria2),
          "outranks(awg, hysteria2)");
    check(!protocol_tier::outranks(protocol_tier::kHysteria2, protocol_tier::kAwg),
          "!outranks(hysteria2, awg)");
    check(!protocol_tier::outranks(protocol_tier::kAwg, protocol_tier::kAwg),
          "!outranks(awg, awg)");

    std::printf("\n%s (%d failure%s)\n", failures == 0 ? "PASS" : "not ok", failures,
                failures == 1 ? "" : "s");
    return failures == 0 ? 0 : 1;
}

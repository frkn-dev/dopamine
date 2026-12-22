// Contract test for the direction-aware preset policy
// (client/core/split_preset_policy.h).
//
// The regression it exists for: "RU services" was pinned to the direct side in
// VpnConnection::appendSplitTunnelingConfig(). Checking it under the "only
// selected go through the VPN" direction therefore produced an EMPTY include
// set, and a second guard silently rewrote the direction to a full tunnel — the
// user asked for "VPN only for these services" and got "everything through the
// VPN", which is what they reported.
//
// Build & run (macOS, Qt from the repo's toolchain):
//   QT=~/c/6.10.1/6.10.1/macos
//   clang++ -std=c++20 -fPIC tests/split_preset_policy_test.cpp \
//     -I client/core -I $QT/lib/QtCore.framework/Headers \
//     -F $QT/lib -framework QtCore -Wl,-rpath,$QT/lib \
//     -o /tmp/split_preset_policy_test && /tmp/split_preset_policy_test
//
// Exit code 0 = every assertion passed.

#include <QString>

#include <cstdio>

#include "split_preset_policy.h"

namespace
{
    using namespace SplitPresetPolicy;

    int g_failures = 0;

    void check(bool condition, const char *what)
    {
        if (!condition) {
            std::printf("FAIL: %s\n", what);
            ++g_failures;
        }
    }

    void checkSide(const QString &presetId, int direction, Side expected, const char *what)
    {
        const Side actual = sideFor(presetId, direction);
        if (actual != expected) {
            std::printf("FAIL: %s (got %d, expected %d)\n", what,
                        static_cast<int>(actual), static_cast<int>(expected));
            ++g_failures;
        }
    }
}

int main()
{
    // The reported case: "RU services" + "only selected go through the VPN".
    // It must land on the INCLUDE side, not vanish.
    checkSide("builtin-ru-direct", OnlySelected, Side::Include,
              "RU services goes through the VPN in OnlySelected");

    // The opposite intent: keep RU services out of the tunnel.
    checkSide("builtin-ru-direct", AllExceptSelected, Side::Exclude,
              "RU services bypasses the VPN in AllExcept");

    // Banking behaves like any other selection.
    checkSide("builtin-ru-banking", OnlySelected, Side::Include,
              "banking goes through the VPN in OnlySelected");
    checkSide("builtin-ru-banking", AllExceptSelected, Side::Exclude,
              "banking bypasses the VPN in AllExcept");

    // "Blocked in RU" must never be pushed to the direct side: the whole point
    // of the preset is that those hosts do not answer from a Russian address.
    checkSide("builtin-ru-vpn", AllExceptSelected, Side::None,
              "blocked-in-RU stays inside the tunnel in AllExcept");
    checkSide("builtin-ru-vpn", OnlySelected, Side::Include,
              "blocked-in-RU goes through the VPN in OnlySelected");

    // Ordinary catalog presets (youtube, chatgpt, ...) follow the direction.
    checkSide("youtube", OnlySelected, Side::Include, "youtube follows OnlySelected");
    checkSide("youtube", AllExceptSelected, Side::Exclude, "youtube follows AllExcept");

    // AllSites splits nothing, so every preset is inert.
    checkSide("builtin-ru-direct", AllSites, Side::None, "presets are inert in AllSites");
    checkSide("youtube", AllSites, Side::None, "catalog presets are inert in AllSites");

    // A direction with nothing selected must not be reported as usable —
    // otherwise the tunnel comes up carrying no traffic at all.
    check(!hasUsableSelection(OnlySelected, false, 0),
          "OnlySelected with nothing selected is not usable");
    check(hasUsableSelection(OnlySelected, false, 1),
          "OnlySelected with a checked preset is usable");
    check(hasUsableSelection(OnlySelected, true, 0),
          "OnlySelected with a manual site is usable");
    check(hasUsableSelection(AllExceptSelected, false, 1),
          "AllExcept with a checked preset is usable");
    check(!hasUsableSelection(AllExceptSelected, false, 0),
          "AllExcept with nothing selected is not usable");

    if (g_failures == 0) {
        std::printf("ALL PASS\n");
        return 0;
    }
    std::printf("%d FAILURE(S)\n", g_failures);
    return 1;
}

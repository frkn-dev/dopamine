#pragma once

// Protocol priority of the auto-select picker, as a pure function.
//
// Auto-select walks protocol tiers before it looks at latency: a fast VLESS row
// must never outrank a healthy AmneziaWG one (a CDN/REALITY TCP probe answers
// fast even on a node that proxies nothing). The tiers used to put
// AmneziaWG **Mobile** in a class of its own above everything else; that is
// gone — mobile is the same protocol on a different entry port and competes
// with plain AWG on the measured RTT.
//
// Kept out of ConnectionController on purpose: the controller needs a whole
// ServersModel to answer `tierForRow()`, while the ordering rule itself is a
// table. The app calls this from the controller, and
// tests/protocol_tier_test.cpp compiles the same header — so the test pins the
// rule the app runs, not a copy of it.
//
// Header-only and QtCore-only.

#include <QString>
#include <QtGlobal>

namespace protocol_tier
{
/// Tier numbers are compared for ordering only; the gaps leave room for a future
/// protocol without renumbering the ones users already feel.
inline constexpr int kAwg = 1;
inline constexpr int kHysteria2 = 2;
inline constexpr int kWireGuard = 3;
inline constexpr int kVlessCdn = 4;
inline constexpr int kVless = 5;
inline constexpr int kOther = 6;

/// `protocol` is the CANONICAL tag (`awg`, `hysteria2`, `wireguard`, `vless`) —
/// `amneziawgmobile`/`awg-mobile` are mapped to `awg` by
/// `frkn::canonicalServiceProtocol` before this point, which is exactly why
/// mobile has no tier of its own any more.
/// `vlessCdn` splits VLESS: xhttp-over-plain-TLS (a CDN in front) goes before a
/// direct VLESS row.
inline int tierOf(const QString &protocol, bool vlessCdn = false)
{
    // The mobile tag is canonicalised HERE as well, not only by the caller: a
    // row that still carries the raw backend spelling must never fall through to
    // "everything else", and it must never get a tier of its own again.
    if (protocol == QLatin1String("awg")
            || protocol.compare(QLatin1String("awg-mobile"), Qt::CaseInsensitive) == 0
            || protocol.compare(QLatin1String("amneziawgmobile"), Qt::CaseInsensitive) == 0) {
        return kAwg;
    }
    if (protocol == QLatin1String("hysteria2")) {
        return kHysteria2;
    }
    if (protocol == QLatin1String("wireguard")) {
        return kWireGuard;
    }
    if (protocol == QLatin1String("vless")) {
        return vlessCdn ? kVlessCdn : kVless;
    }
    return kOther;
}

/// True when `a` outranks `b` (lower tier number wins).
inline bool outranks(int tierA, int tierB)
{
    return tierA < tierB;
}
} // namespace protocol_tier

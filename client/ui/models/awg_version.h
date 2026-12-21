#pragma once

// "Which AmneziaWG does this card run?" — the version pill on a v2 peer card.
//
// The api sends the node's obfuscation profile with the card (`nodes[].obfuscation`,
// the same object `/v1/locations` hands out). Which keys are present is the only
// thing that says how new the kernel module on the node is — nothing on the wire
// carries a version string:
//
//   jc/jmin/jmax, s1..s4, h1..h4, i1..i5   -> AmneziaWG 2.0 baseline
//   + header_protection_key, content_padding_addition,
//     rekey_after_time, rekey_timeout, reject_after_time,
//     keepalive_timeout, max_handshake_attempts
//                                          -> AmneziaWG 3.0
//   + random_trailers / disable_cookies    -> AmneziaWG 3.1
//
// (See fcore/src/config/amnezia_wg.rs: the 3.1 flags and 3.0 additions are the
// documented split, and the node emits each group only when the module has it.)
//
// Rules that matter for the badge:
//   * a profile with no obfuscation at all is not an AWG card (a wireguard or
//     hysteria2 pool) — returns an empty string, the pill stays hidden;
//   * 3.1 wins over 3.0 and 3.0 over 2.0: a node running 3.1 also carries the
//     3.0 keys, so the newest group present is the answer;
//   * empty strings count as absent (`"i1": ""` is what the api serializes for
//     an unset descriptor), and `false` counts as absent for the boolean flags.
//
// Header-only and QtCore-only on purpose: it is compiled into the app and into
// the standalone test (tests/awg_version_test.cpp), so the test pins the code
// the app runs rather than a copy of it.

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>

namespace awg_version
{
inline constexpr char obfuscationKey[] = "obfuscation";

/// Device flags introduced by AmneziaWG 3.1.
inline const QStringList &flags31()
{
    static const QStringList keys { QStringLiteral("random_trailers"),
                                    QStringLiteral("disable_cookies") };
    return keys;
}

/// Additions introduced by AmneziaWG 3.0 (ranges/timings, header protection).
inline const QStringList &keys30()
{
    static const QStringList keys { QStringLiteral("header_protection_key"),
                                    QStringLiteral("content_padding_addition"),
                                    QStringLiteral("rekey_after_time"),
                                    QStringLiteral("rekey_timeout"),
                                    QStringLiteral("reject_after_time"),
                                    QStringLiteral("keepalive_timeout"),
                                    QStringLiteral("max_handshake_attempts") };
    return keys;
}

/// The api sends the 3.1 flags as JSON booleans; the INI spelling of the same
/// switch is "on"/"off". Both forms mean the flag is on.
inline bool isOn(const QJsonValue &value)
{
    if (value.isBool()) {
        return value.toBool();
    }
    const QString text = value.toString().trimmed().toLower();
    return text == QLatin1String("on") || text == QLatin1String("true")
            || text == QLatin1String("1");
}

/// A descriptor counts as set when it is non-empty text.
inline bool isSet(const QJsonValue &value)
{
    if (value.isString()) {
        return !value.toString().trimmed().isEmpty();
    }
    return value.isDouble() || value.isBool();
}

/// "3.1" / "3.0" / "2.0" for an obfuscation profile, empty when the node has none.
inline QString ofObfuscation(const QJsonObject &obfuscation)
{
    if (obfuscation.isEmpty()) {
        return QString();
    }
    for (const QString &key : flags31()) {
        if (obfuscation.contains(key) && isOn(obfuscation.value(key))) {
            return QStringLiteral("3.1");
        }
    }
    for (const QString &key : keys30()) {
        if (obfuscation.contains(key) && isSet(obfuscation.value(key))) {
            return QStringLiteral("3.0");
        }
    }
    return QStringLiteral("2.0");
}

/// Version of one card node (`nodes[].obfuscation`).
inline QString ofNode(const QJsonObject &node)
{
    return ofObfuscation(node.value(QLatin1String(obfuscationKey)).toObject());
}

/// Version of a card: the first node that carries a profile. A pool's nodes must
/// agree on the profile (the api rejects a mismatch with pool_inbounds_conflict),
/// so reading the first set one is the card's version.
inline QString ofNodes(const QJsonArray &nodes)
{
    for (const auto &value : nodes) {
        const QString version = ofNode(value.toObject());
        if (!version.isEmpty()) {
            return version;
        }
    }
    return QString();
}
} // namespace awg_version

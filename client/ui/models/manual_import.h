#pragma once

// "Is this row something the user added by hand?" — the question the v2
// subscription cleanup has to answer before it drops a row.
//
// A row the user imported (a WireGuard/AmneziaWG .conf or a VLESS link) marks
// its protocol config with `isThirdPartyConfig`; a row that came from a
// subscription never carries that flag. The cleanup in servers_model.cpp drops
// every row without `peerCardId`, which is exactly what a manual import lacks:
// without this predicate a personal server disappeared one tick after it was
// added whenever the account had a v2 subscription.
//
// The protocol object is NOT stored under the container name. Both importers
// write the container name under `container` and, next to it, the protocol
// under its SHORT key:
//
//   { "container": "amnezia-wireguard", "wireguard": {...} }   (from a .conf)
//   { "container": "amnezia-xray",      "xray":      {...} }   (from a link)
//
// so looking the config up as `container[container["container"]]` always missed
// and every import was still dropped. The candidates below are the spellings
// the producers actually use: the bare name (peer rows store both) and the
// `amnezia-` prefix stripped (what the importers write).
//
// Header-only and QtCore-only on purpose: it is compiled into the app and into
// the standalone test (tests/manual_import_test.cpp), so the test pins the code
// the app runs rather than a copy of it.

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace manual_import
{
inline constexpr char containersKey[] = "containers";
inline constexpr char containerKey[] = "container";
inline constexpr char isThirdPartyConfigKey[] = "isThirdPartyConfig";
inline constexpr char amneziaPrefix[] = "amnezia-";

/// The keys a row's protocol config may live under, given the container name
/// that row declares. The declared name itself is first: peer rows from the
/// api store the config under both the short alias and the full container name.
inline QStringList protocolKeys(const QString &containerName)
{
    QStringList keys { containerName };
    if (containerName.startsWith(QLatin1String(amneziaPrefix))) {
        keys.append(containerName.mid(int(sizeof(amneziaPrefix)) - 1));
    }
    return keys;
}

inline bool isManualImport(const QJsonObject &row)
{
    for (const auto &value : row.value(QLatin1String(containersKey)).toArray()) {
        const QJsonObject container = value.toObject();
        const QString name = container.value(QLatin1String(containerKey)).toString();
        if (name.isEmpty()) {
            continue;
        }
        for (const QString &key : protocolKeys(name)) {
            if (key.isEmpty()) {
                continue;
            }
            if (container.value(key).toObject().value(QLatin1String(isThirdPartyConfigKey)).toBool()) {
                return true;
            }
        }
    }
    return false;
}

inline constexpr char peerCardIdKey[] = "peerCardId";

/// The decision behind ServersModel::dropLegacyRows: given the rows the model
/// holds, which of them survive.
///
/// A row is kept when it is a v2 card (it carries `peerCardId`, i.e. the api
/// serves it) or a manual import (a .conf / link the user added). Anything
/// else is a legacy v1 subscription row, and those are always removed: the
/// client works on the v2 grant plane only, so a v1 row has nowhere to
/// connect to any more and must not sit in the list next to the cards.
///
/// `dropped` receives the number of rows that did not survive, so the caller can
/// log and skip the model reset when nothing changed.
inline QJsonArray rowsSurvivingV2(const QJsonArray &rows, int *dropped = nullptr,
                                  bool *hadPeerCards = nullptr, bool *hadLegacy = nullptr)
{
    bool peerCards = false;
    bool legacy = false;
    for (const auto &row : rows) {
        const QJsonObject rowObject = row.toObject();
        if (!rowObject.value(QLatin1String(peerCardIdKey)).toString().isEmpty()) {
            peerCards = true;
        } else if (!isManualImport(rowObject)) {
            legacy = true;
        }
        if (peerCards && legacy) {
            break;
        }
    }

    if (hadPeerCards) {
        *hadPeerCards = peerCards;
    }
    if (hadLegacy) {
        *hadLegacy = legacy;
    }
    if (dropped) {
        *dropped = 0;
    }
    if (!legacy) {
        return rows;
    }

    QJsonArray kept;
    for (const auto &row : rows) {
        const QJsonObject rowObject = row.toObject();
        if (!rowObject.value(QLatin1String(peerCardIdKey)).toString().isEmpty()
                || isManualImport(rowObject)) {
            kept.append(row);
        }
    }
    if (dropped) {
        *dropped = rows.size() - kept.size();
    }
    return kept;
}
} // namespace manual_import

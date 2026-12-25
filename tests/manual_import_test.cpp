// Contract test for "is this row a manual import?" (client/ui/models/manual_import.h).
//
// The client has no unit-test harness of its own, so this is a standalone
// QtCore-only program: it compiles the very header the app uses and pins the
// shapes the two importers actually write, plus the shape a subscription row
// uses, because the cleanup in servers_model.cpp deletes every row this
// predicate says no to.
//
// The regression it exists for: 4.8.14.234 tried to keep a manual import but
// looked the protocol config up as `container[container["container"]]` — the
// key does not exist, the flag was never seen, and the imported server was
// dropped one tick after it was added. A test that only used the full container
// name as the protocol key would have passed and changed nothing.
//
// Build & run (macOS, Qt from the repo's toolchain):
//   QT=~/c/6.10.1/6.10.1/macos
//   clang++ -std=c++20 -fPIC tests/manual_import_test.cpp \
//     -I client/ui/models -I $QT/lib/QtCore.framework/Headers \
//     -F $QT/lib -framework QtCore -Wl,-rpath,$QT/lib \
//     -o /tmp/manual_import_test && /tmp/manual_import_test
//
// The file lives outside `client/` on purpose: `client/CMakeLists.txt` globs
// every `*.cpp` under that tree into the app target, and a second `main()`
// would break the build.
//
// Exit code 0 = every assertion passed.

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <cstdio>

#include "manual_import.h"

namespace
{
int failures = 0;

void check(const char *what, bool got, bool expected)
{
    if (got != expected) {
        std::printf("not ok %s: got %s, expected %s\n", what, got ? "true" : "false",
                    expected ? "true" : "false");
        ++failures;
    } else {
        std::printf("ok   %s = %s\n", what, got ? "true" : "false");
    }
}

/// One row the way it is stored: `row` with a single-container array built from
/// the container name and a protocol object placed under `protocolKey`.
QJsonObject makeRow(const QString &containerName, const QString &protocolKey,
                    const QJsonObject &protocol)
{
    QJsonObject container;
    container["container"] = containerName;
    if (!protocolKey.isEmpty()) {
        container[protocolKey] = protocol;
    }
    QJsonObject row;
    row["containers"] = QJsonArray { container };
    row["defaultContainer"] = containerName;
    return row;
}

QJsonObject thirdPartyFlag()
{
    QJsonObject proto;
    proto["isThirdPartyConfig"] = true;
    proto["last_config"] = "[Interface]\nPrivateKey = ...\n";
    return proto;
}
} // namespace

int main()
{
    // (a) What importController.cpp:676-677 writes for a .conf: the container
    //     name under `container`, the protocol under the SHORT key. This is the
    //     case 4.8.14.234 failed on.
    check("wireguard .conf (amnezia-wireguard + wireguard key)",
          manual_import::isManualImport(makeRow("amnezia-wireguard", "wireguard", thirdPartyFlag())),
          true);

    // (b) The same for AWG, whose importer writes protocolName = "awg".
    check("awg .conf (amnezia-awg + awg key)",
          manual_import::isManualImport(makeRow("amnezia-awg", "awg", thirdPartyFlag())), true);

    // (c) "и прочих": importController.cpp:713-717 writes amnezia-xray/amnezia-ssxray
    //     with the short protocol key too, so a VLESS link has the same bug.
    check("xray link (amnezia-xray + xray key)",
          manual_import::isManualImport(makeRow("amnezia-xray", "xray", thirdPartyFlag())), true);
    check("ssxray link (amnezia-ssxray + ssxray key)",
          manual_import::isManualImport(makeRow("amnezia-ssxray", "ssxray", thirdPartyFlag())), true);

    // (d) Rows written by peersImportController.cpp:625-628 store the config
    //     under BOTH spellings. They carry `peerCardId` and so never reach the
    //     cleanup, but the predicate must still read them correctly rather than
    //     reporting "not an import" by luck.
    {
        QJsonObject container;
        container["container"] = "amnezia-awg";
        container["awg"] = thirdPartyFlag();
        container["amnezia-awg"] = thirdPartyFlag();
        QJsonObject row;
        row["containers"] = QJsonArray { container };
        check("peer row (both spellings)",
              manual_import::isManualImport(row), true);
    }

    // (e) A subscription row without the flag must stay a legacy row: if this
    //     ever returns true, dropLegacyRowsIfV2Present stops removing real v1
    //     rows and a stale v1 subscription lives next to the v2 cards forever.
    check("subscription row (no flag)",
          manual_import::isManualImport(makeRow("amnezia-awg", "awg", QJsonObject {})), false);

    // (f) A flag set to false is not a flag.
    {
        QJsonObject proto;
        proto["isThirdPartyConfig"] = false;
        check("flag present but false",
              manual_import::isManualImport(makeRow("amnezia-awg", "awg", proto)), false);
    }

    // (g) An empty / malformed row must not crash and must not look like an
    //     import — the cleanup runs on every model reload.
    check("empty row", manual_import::isManualImport(QJsonObject {}), false);
    {
        QJsonObject row;
        row["containers"] = QJsonArray { QJsonObject {}, QString("junk") };
        check("containers with junk entries", manual_import::isManualImport(row), false);
    }

    // (h) The declared name is probed first, so a row that stores the config
    //     under the full container name (an older client) keeps working.
    check("legacy row storing config under the full container name",
          manual_import::isManualImport(makeRow("amnezia-wireguard", "amnezia-wireguard", thirdPartyFlag())),
          true);

    // (i) Row with several protocols: one of them being a manual import is
    //     enough to keep the row (the user may have edited a subscription row).
    {
        QJsonObject a;
        a["container"] = "amnezia-xray";
        a["xray"] = QJsonObject {};
        QJsonObject b;
        b["container"] = "amnezia-wireguard";
        b["wireguard"] = thirdPartyFlag();
        QJsonObject row;
        row["containers"] = QJsonArray { a, b };
        check("multi-container row, one manual", manual_import::isManualImport(row), true);
    }


    // (j) The cleanup itself, not just the predicate: a manual import must
    //     SURVIVE next to a v2 card, and a legacy v1 row must still be dropped.
    //     This is the actual regression — servers_model.cpp deleted the import
    //     one tick after it was added.
    {
        QJsonObject v2Card = makeRow("amnezia-awg", "awg", QJsonObject {});
        v2Card["peerCardId"] = "card-abc";
        const QJsonObject manual = makeRow("amnezia-wireguard", "wireguard", thirdPartyFlag());

        QJsonArray rows { v2Card, manual };
        int dropped = -1;
        const QJsonArray kept = manual_import::rowsSurvivingV2(rows, &dropped);
        check("cleanup keeps import next to a v2 card (count)", kept.size() == 2, true);
        check("cleanup dropped nothing", dropped == 0, true);
        check("cleanup kept the import itself",
              manual_import::isManualImport(kept.at(1).toObject()), true);
    }

    // (k) A real legacy v1 row (no peerCardId, no flag) is removed next to a
    //     v2 card — the behaviour the cleanup exists for.
    {
        QJsonObject v2Card = makeRow("amnezia-awg", "awg", QJsonObject {});
        v2Card["peerCardId"] = "card-abc";
        QJsonObject legacy;
        legacy["description"] = "old v1 subscription";
        legacy["containers"] = QJsonArray { [] {
            QJsonObject c;
            c["container"] = "amnezia-awg";
            c["awg"] = QJsonObject {};
            return c;
        }() };
        QJsonArray rows { v2Card, legacy };
        int dropped = -1;
        const QJsonArray kept = manual_import::rowsSurvivingV2(rows, &dropped);
        check("cleanup drops the legacy v1 row", dropped == 1, true);
        check("cleanup kept only the v2 card", kept.size() == 1, true);
    }

    // (l) A legacy v1 row is dropped even WITHOUT a v2 card: the client works
    //     on the v2 grant plane only, so a v1 subscription row (which used to be
    //     kept alive as a v1 fallback) leaves the list on the next load.
    {
        QJsonObject legacy;
        legacy["containers"] = QJsonArray { [] {
            QJsonObject c;
            c["container"] = "amnezia-awg";
            c["awg"] = QJsonObject {};
            return c;
        }() };
        QJsonArray rows { legacy };
        int dropped = -1;
        const QJsonArray kept = manual_import::rowsSurvivingV2(rows, &dropped);
        check("legacy v1 row dropped without any v2 card", dropped == 1, true);
        check("nothing left after the drop", kept.isEmpty(), true);
    }

    // (m) A manual import alone stays: the cleanup must not touch user-added
    //     configs even when the subscription plane is empty.
    {
        const QJsonObject manual = makeRow("amnezia-wireguard", "wireguard", thirdPartyFlag());
        QJsonArray rows { manual };
        int dropped = -1;
        const QJsonArray kept = manual_import::rowsSurvivingV2(rows, &dropped);
        check("manual import alone survives the cleanup", dropped == 0 && kept.size() == 1, true);
    }

    std::printf("\n%s (%d failure%s)\n", failures == 0 ? "PASS" : "not ok", failures,
                failures == 1 ? "" : "s");
    return failures == 0 ? 0 : 1;
}

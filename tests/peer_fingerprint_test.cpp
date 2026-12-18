// Contract test for the peer-card payload fingerprint
// (client/core/peerConfigBuilder.cpp, payloadFingerprint).
//
// Why this test exists: the api sends NO `payload` for a peer card
// (`PeerProto::Amnezia` in ffcore/src/bin/api/http/handlers/peers.rs sets
// `payload = None`; the dial parameters travel as separate node fields). The
// fingerprint used to hash only `nodes[].payload`, so it was empty for every
// peer card and a re-rolled obfuscation profile never invalidated the cached
// tunnel — the client kept dialling parameters that no longer existed and the
// handshake failed.
//
// The test pins four promises:
//   (1) an obfuscation change moves the fingerprint (the regression this file
//       was written for);
//   (2) a server key, mtu, dns or keepalive change moves it too;
//   (3) a card whose dial parameters are identical fingerprints the same, so a
//       refresh does not rebuild a perfectly good tunnel;
//   (4) an endpoint move does NOT move it — failover re-points the tunnel
//       (PeersImportController::retargetPeerConfig), it does not invalidate it.
//
// Build & run (macOS, Qt from the repo's toolchain):
//   QT=~/c/6.10.1/6.10.1/macos
//   clang++ -std=c++20 -fPIC tests/peer_fingerprint_test.cpp \
//     -I client -I client/core -I client/core/controllers -I $QT/lib/QtCore.framework/Headers \
//     -F $QT/lib -framework QtCore -Wl,-rpath,$QT/lib \
//     -o /tmp/peer_fingerprint_test && /tmp/peer_fingerprint_test
//
// The file lives outside `client/` on purpose: `client/CMakeLists.txt` globs
// every `*.cpp` under that tree into the app target, and a second `main()`
// would break the build.
//
// Exit code 0 = every assertion passed.

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>

// The real header, so the test cannot drift from the structs it exercises.
#include "core/peerConfigBuilder.h"

#include <cstdio>

// The functions under test are file-local to peerConfigBuilder.cpp's namespace
// `frkn::peers`. Declaring them here keeps the test free of a private header,
// and the linker resolves them against the object file the app already builds.


namespace
{
int g_failures = 0;

void check(const bool ok, const char *what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) {
        ++g_failures;
    }
}

// One peer node as `/v1/locations` serializes it: no `payload`, the dial
// parameters as separate fields.
QJsonObject peerNode()
{
    QJsonObject obfuscation;
    obfuscation.insert(QStringLiteral("jc"), 5);
    obfuscation.insert(QStringLiteral("jmin"), 69);
    obfuscation.insert(QStringLiteral("jmax"), 136);
    obfuscation.insert(QStringLiteral("s1"), 48);
    obfuscation.insert(QStringLiteral("s2"), 47);
    obfuscation.insert(QStringLiteral("h1"), QStringLiteral("100000-200000"));
    obfuscation.insert(QStringLiteral("i1"), QStringLiteral("<r 128>"));

    QJsonObject node;
    node.insert(QStringLiteral("endpoint"), QStringLiteral("177.177.20.172:443"));
    node.insert(QStringLiteral("server_public_key"), QStringLiteral("MRZbMCyDFWUyA+V5qZ5/AbuH8fwdtnzoFA7Qm7g9VGw="));
    node.insert(QStringLiteral("mtu"), 1380);
    node.insert(QStringLiteral("dns"), QJsonArray { QStringLiteral("1.1.1.1"), QStringLiteral("1.0.0.1") });
    node.insert(QStringLiteral("keepalive"), 25);
    node.insert(QStringLiteral("obfuscation"), obfuscation);
    return node;
}

QString fingerprintOf(const QJsonObject &node)
{
    return frkn::peers::payloadFingerprint(QJsonArray { node });
}
} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);

    const QJsonObject base = peerNode();
    const QString baseHash = fingerprintOf(base);

    // (0) A peer node has no payload, and must still fingerprint to something:
    // an empty hash is exactly the bug — nothing can be compared against it.
    check(!baseHash.isEmpty(), "a peer node without payload still fingerprints");

    // (1) The regression: a re-rolled obfuscation profile must move the hash.
    {
        QJsonObject node = base;
        QJsonObject obfuscation = node.value(QStringLiteral("obfuscation")).toObject();
        obfuscation.insert(QStringLiteral("i1"), QStringLiteral("<b 0x16030100e6>"));
        node.insert(QStringLiteral("obfuscation"), obfuscation);
        check(fingerprintOf(node) != baseHash, "changing i1 moves the fingerprint");
    }
    {
        QJsonObject node = base;
        QJsonObject obfuscation = node.value(QStringLiteral("obfuscation")).toObject();
        obfuscation.insert(QStringLiteral("jc"), 3);
        node.insert(QStringLiteral("obfuscation"), obfuscation);
        check(fingerprintOf(node) != baseHash, "changing jc moves the fingerprint");
    }
    {
        QJsonObject node = base;
        QJsonObject obfuscation = node.value(QStringLiteral("obfuscation")).toObject();
        obfuscation.insert(QStringLiteral("h2"), QStringLiteral("300000-400000"));
        node.insert(QStringLiteral("obfuscation"), obfuscation);
        check(fingerprintOf(node) != baseHash, "changing h2 moves the fingerprint");
    }
    {
        QJsonObject node = base;
        QJsonObject obfuscation = node.value(QStringLiteral("obfuscation")).toObject();
        obfuscation.insert(QStringLiteral("s4"), 12);
        node.insert(QStringLiteral("obfuscation"), obfuscation);
        check(fingerprintOf(node) != baseHash, "changing s4 moves the fingerprint");
    }

    // (2) The rest of the dial material.
    {
        QJsonObject node = base;
        node.insert(QStringLiteral("server_public_key"), QStringLiteral("RtMMChW0BkbqS8JYEBTHEfDlOit5GazfnKIduaNiNlo="));
        check(fingerprintOf(node) != baseHash, "changing the server key moves the fingerprint");
    }
    {
        QJsonObject node = base;
        node.insert(QStringLiteral("mtu"), 1280);
        check(fingerprintOf(node) != baseHash, "changing mtu moves the fingerprint");
    }
    {
        QJsonObject node = base;
        node.insert(QStringLiteral("dns"), QJsonArray { QStringLiteral("8.8.8.8") });
        check(fingerprintOf(node) != baseHash, "changing dns moves the fingerprint");
    }
    {
        QJsonObject node = base;
        node.insert(QStringLiteral("keepalive"), 15);
        check(fingerprintOf(node) != baseHash, "changing keepalive moves the fingerprint");
    }

    // (3) Identical parameters fingerprint identically, whatever order the api
    // serialized the keys in (QJsonObject sorts them).
    {
        QJsonObject node;
        const QJsonObject original = peerNode();
        const QStringList keys = original.keys();
        for (auto it = keys.crbegin(); it != keys.crend(); ++it) {
            node.insert(*it, original.value(*it));
        }
        check(fingerprintOf(node) == baseHash, "the same parameters in another key order hash the same");
    }

    // (4) An endpoint that moved is a failover, not a stale tunnel: the address
    // is deliberately outside the fingerprint.
    {
        QJsonObject node = base;
        node.insert(QStringLiteral("endpoint"), QStringLiteral("177.177.20.173:443"));
        check(fingerprintOf(node) == baseHash, "an endpoint move does NOT move the fingerprint");
    }

    // (5) A client_config card keeps the old behaviour: its payload is what the
    // config is built from, and it is hashed as before.
    {
        QJsonObject payload;
        payload.insert(QStringLiteral("auth"), QStringLiteral("7e92be2a-848a-47cd-9429-80e504acebde"));
        payload.insert(QStringLiteral("server"), QStringLiteral("195.133.80.155"));
        payload.insert(QStringLiteral("port"), 8446);
        QJsonObject node;
        node.insert(QStringLiteral("endpoint"), QStringLiteral("195.133.80.155:8446"));
        node.insert(QStringLiteral("payload"), payload);

        QJsonObject moved = node;
        QJsonObject otherPayload = payload;
        otherPayload.insert(QStringLiteral("auth"), QStringLiteral("00000000-0000-0000-0000-000000000000"));
        moved.insert(QStringLiteral("payload"), otherPayload);

        const QString a = fingerprintOf(node);
        check(!a.isEmpty(), "a client_config node still fingerprints from its payload");
        check(a != fingerprintOf(moved), "changing a client_config payload still moves the fingerprint");
    }

    // ---- the settings card must show the CURRENT profile before a connect ----
    //
    // A peer card has no payload: only the card states its dial parameters, and
    // the peer identity (keys, address, peer id) lives in the cached container.
    // Re-rendering must keep that identity and take every parameter from the
    // fresh card — locally, so no api call and no new peer slot.

    const auto makeCard = [](const QString &i1) {
        frkn::peers::PoolCard card;
        card.cardId = QStringLiteral("super-duper:at2:amnezia_peer");
        card.pool = QStringLiteral("at2");
        card.proto = QStringLiteral("amnezia_peer");
        card.kind = QStringLiteral("peer");

        frkn::peers::PoolNode node;
        node.endpoint = QStringLiteral("177.177.20.174:4444");
        node.serverPublicKey = QStringLiteral("RtMMChW0BkbqS8JYEBTHEfDlOit5GazfnKIduaNiNlo=");
        node.mtu = 1280;
        node.keepalive = 25;
        node.dns = QStringList { QStringLiteral("1.1.1.1"), QStringLiteral("1.0.0.1") };
        QJsonObject obfuscation;
        obfuscation.insert(QStringLiteral("jc"), 5);
        obfuscation.insert(QStringLiteral("jmin"), 69);
        obfuscation.insert(QStringLiteral("jmax"), 136);
        obfuscation.insert(QStringLiteral("s1"), 48);
        obfuscation.insert(QStringLiteral("h1"), QStringLiteral("100000-200000"));
        obfuscation.insert(QStringLiteral("i1"), i1);
        node.obfuscation = obfuscation;
        node.hasObfuscation = true;
        card.nodes.append(node);
        return card;
    };

    // A container as the row stores it, with the identity the api assigned.
    const auto makeContainer = [](const frkn::peers::PoolCard &card) {
        frkn::peers::PoolNode node = card.nodes.first();
        QJsonObject proto = frkn::peers::protoForNode(card, node, QStringLiteral("client-priv-key"),
                                                      QStringLiteral("client-pub-key"),
                                                      QStringLiteral("10.95.0.2"),
                                                      QStringLiteral("be2d555f-cbf9-4233-bbcb-fc1410008a9d"));
        QJsonObject container;
        container.insert(QStringLiteral("container"), QStringLiteral("amnezia-awg"));
        container.insert(QStringLiteral("awg"), proto);
        container.insert(QStringLiteral("amnezia-awg"), proto);
        return container;
    };

    const auto ini = [](const QJsonObject &proto) { return proto.value(QStringLiteral("config")).toString(); };

    // (6) client_config does not regress: it still comes from the payload path,
    // and the rebuilt path refuses a client_config card outright.
    {
        frkn::peers::PoolCard card = makeCard(QStringLiteral("<r 128>"));
        card.kind = QStringLiteral("client_config");
        QJsonObject payload;
        payload.insert(QStringLiteral("server"), QStringLiteral("195.133.80.155"));
        payload.insert(QStringLiteral("port"), 8446);
        payload.insert(QStringLiteral("auth"), QStringLiteral("7e92be2a-848a-47cd-9429-80e504acebde"));
        card.nodes[0].payload = payload;
        check(frkn::peers::rebuiltPeerProto(card, makeContainer(card), QStringList()).isEmpty(),
              "a client_config card is never re-rendered on the peer path");
    }

    // (3) Rebuilding keeps the peer identity and takes I1 from the fresh card.
    {
        const frkn::peers::PoolCard oldCard = makeCard(QStringLiteral("<r 128>"));
        const QJsonObject container = makeContainer(oldCard);
        const frkn::peers::PoolCard freshCard = makeCard(QStringLiteral("<b 0x16030100e6>"));

        const QJsonObject rebuilt = frkn::peers::rebuiltPeerProto(freshCard, container, QStringList());
        check(!rebuilt.isEmpty(), "a peer card with a cached tunnel is re-rendered");
        check(rebuilt.value(QStringLiteral("client_priv_key")).toString() == QStringLiteral("client-priv-key"),
              "the rebuild keeps the client private key");
        check(rebuilt.value(QStringLiteral("client_ip")).toString() == QStringLiteral("10.95.0.2"),
              "the rebuild keeps the assigned address");
        check(rebuilt.value(QStringLiteral("peer_id")).toString()
                      == QStringLiteral("be2d555f-cbf9-4233-bbcb-fc1410008a9d"),
              "the rebuild keeps the peer id");

        // (4) The INI carries the NEW I1, not the cached one.
        const QString text = ini(rebuilt);
        check(text.contains(QStringLiteral("<b 0x16030100e6>")), "the rebuilt INI carries the new I1");
        check(!text.contains(QStringLiteral("<r 128>")), "the rebuilt INI no longer carries the old I1");
        const QJsonObject rebuiltAgain =
                frkn::peers::rebuiltPeerProto(makeCard(QStringLiteral("<r 128>")), container, QStringList());
        check(!rebuilt.value(QStringLiteral("payloadHash")).toString().isEmpty(),
              "the rebuilt config records the fingerprint it was built from");
        check(rebuilt.value(QStringLiteral("payloadHash")).toString()
                      != rebuiltAgain.value(QStringLiteral("payloadHash")).toString(),
              "a different I1 records a different fingerprint");
    }

    // (5) The node is chosen by the cached hostName when the fresh card still
    // serves it; otherwise the first enabled one.
    {
        const frkn::peers::PoolCard oldCard = makeCard(QStringLiteral("<r 128>"));
        const QJsonObject container = makeContainer(oldCard);

        frkn::peers::PoolCard freshCard = makeCard(QStringLiteral("<b 0x16030100e6>"));
        frkn::peers::PoolNode second;
        second.endpoint = QStringLiteral("177.177.20.172:4444");
        second.serverPublicKey = QStringLiteral("MRZbMCyDFWUyA+V5qZ5/AbuH8fwdtnzoFA7Qm7g9VGw=");
        second.mtu = 1380;
        second.keepalive = 25;
        second.obfuscation = freshCard.nodes.first().obfuscation;
        second.hasObfuscation = true;
        freshCard.nodes.prepend(second); // the cached host is now the SECOND node

        const QJsonObject rebuilt = frkn::peers::rebuiltPeerProto(freshCard, container, QStringList());
        check(rebuilt.value(QStringLiteral("hostName")).toString() == QStringLiteral("177.177.20.174"),
              "the rebuild keeps dialling the cached node, not the first one in the card");

        // With the cached node gone, the first enabled node is taken.
        frkn::peers::PoolCard movedCard = makeCard(QStringLiteral("<b 0x16030100e6>"));
        movedCard.nodes[0].endpoint = QStringLiteral("177.177.20.173:4444");
        const QJsonObject moved = frkn::peers::rebuiltPeerProto(movedCard, container, QStringList());
        check(moved.value(QStringLiteral("hostName")).toString() == QStringLiteral("177.177.20.173"),
              "with the cached node gone the first enabled node is used");
    }

    // (7) The peer's age survives a rebuild: the connect path refreshes a
    // week-old tunnel, and stamping "now" on every refresh would hide that.
    {
        const frkn::peers::PoolCard oldCard = makeCard(QStringLiteral("<r 128>"));
        QJsonObject container = makeContainer(oldCard);
        const QString stamped = QStringLiteral("2026-11-01T00:00:00Z");
        QJsonObject proto = container.value(QStringLiteral("amnezia-awg")).toObject();
        proto.insert(QStringLiteral("config_created_at"), stamped);
        container.insert(QStringLiteral("amnezia-awg"), proto);
        container.insert(QStringLiteral("awg"), proto);

        const QJsonObject rebuilt =
                frkn::peers::rebuiltPeerProto(makeCard(QStringLiteral("<b 0x16030100e6>")), container, QStringList());
        check(rebuilt.value(QStringLiteral("config_created_at")).toString() == stamped,
              "the rebuild keeps the peer's provisioning timestamp");
    }

    // (3b) A card with no identity at all cannot be re-rendered: the caller must
    // go through the create path, which mints the peer once.
    {
        const frkn::peers::PoolCard card = makeCard(QStringLiteral("<r 128>"));
        check(frkn::peers::rebuiltPeerProto(card, QJsonObject(), QStringList()).isEmpty(),
              "a card with no cached tunnel is not re-rendered");
    }

    std::printf("\n%s (%d failure%s)\n", g_failures == 0 ? "PASSED" : "FAILED", g_failures,
                g_failures == 1 ? "" : "s");
    return g_failures == 0 ? 0 : 1;
}

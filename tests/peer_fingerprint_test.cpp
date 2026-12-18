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
#include <QJsonObject>
#include <QString>

#include <cstdio>

// The functions under test are file-local to peerConfigBuilder.cpp's namespace
// `frkn::peers`. Declaring them here keeps the test free of a private header,
// and the linker resolves them against the object file the app already builds.
namespace frkn::peers
{
QString payloadFingerprint(const QJsonArray &nodeJson);
}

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

    std::printf("\n%s (%d failure%s)\n", g_failures == 0 ? "PASSED" : "FAILED", g_failures,
                g_failures == 1 ? "" : "s");
    return g_failures == 0 ? 0 : 1;
}

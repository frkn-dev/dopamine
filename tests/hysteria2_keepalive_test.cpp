// Contract test for the hysteria2 QUIC keepalive injected by
// apiUtils::translateLegacyHysteria2Outbound.
//
// Why this test exists: xray's hysteria transport never sets KeepAlivePeriod
// (transport/internet/hysteria/dialer.go keeps the 10s default commented out),
// so quic-go falls back to MaxIdleTimeout = 30s and the SERVER closes an idle
// connection with "accepting stream failed: timeout: no recent network
// activity". On a phone that is "connects, then drops every minute". This test
// pins the fix in the one place every platform goes through.
//
// It asserts:
//   (1) the translated outbound carries finalmask.quicParams with
//       keepAlivePeriod/maxIdleTimeout, so the core actually pings;
//   (2) the obfs UDP mask survives next to quicParams (translate appends to
//       finalmask.udp — a naive finalmask assignment would drop the mask and
//       an obfs-only pool would stop dialling entirely);
//   (3) translation stays idempotent: iOS runs it a second time on what the
//       controller already produced, and a doubled block would be a config
//       error;
//   (4) a non-hysteria2 outbound is returned untouched.
//
// Build & run (macOS):
//   QT=~/c/6.10.1/6.10.1/macos
//   clang++ -std=c++20 -fPIC tests/hysteria2_keepalive_test.cpp \
//     client/core/api/apiUtils.cpp client/core/api/apiServiceTypes.cpp \
//     -I client -I client/core -I client/core/api -I $QT/lib/QtCore.framework/Headers \
//     -F $QT/lib -framework QtCore -Wl,-rpath,$QT/lib \
//     -o /tmp/hysteria2_keepalive_test && /tmp/hysteria2_keepalive_test

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <cstdio>

#include "apiUtils.h"

namespace
{
int g_failed = 0;

void check(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "ok  " : "bad ", what);
    if (!ok) {
        ++g_failed;
    }
}

// The legacy outbound the api hands out for a hysteria2 card
// (ffcore/src/bin/api/http/handlers/peers.rs, hysteria2 payload →
// PeerConfigBuilder::buildClientConfig).
QJsonObject legacyOutbound(bool withObfs)
{
    QJsonObject server;
    server[QStringLiteral("address")] = QStringLiteral("203.0.113.10");
    server[QStringLiteral("port")] = 8443;
    server[QStringLiteral("password")] = QStringLiteral("auth-token");
    server[QStringLiteral("serverName")] = QStringLiteral("prem-0001.beacon.frkn.org");

    QJsonObject settings;
    settings[QStringLiteral("servers")] = QJsonArray { server };
    if (withObfs) {
        QJsonObject obfs;
        obfs[QStringLiteral("type")] = QStringLiteral("salamander");
        obfs[QStringLiteral("salamander")] = QJsonObject {
            { QStringLiteral("password"), QStringLiteral("labpass123456") } };
        settings[QStringLiteral("obfs")] = obfs;
    }

    QJsonObject tls;
    tls[QStringLiteral("serverName")] = QStringLiteral("prem-0001.beacon.frkn.org");
    tls[QStringLiteral("alpn")] = QJsonArray { QStringLiteral("h3") };

    QJsonObject stream;
    stream[QStringLiteral("network")] = QStringLiteral("udp");
    stream[QStringLiteral("security")] = QStringLiteral("tls");
    stream[QStringLiteral("tlsSettings")] = tls;

    QJsonObject outbound;
    outbound[QStringLiteral("protocol")] = QStringLiteral("hysteria2");
    outbound[QStringLiteral("settings")] = settings;
    outbound[QStringLiteral("streamSettings")] = stream;
    return outbound;
}
} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);

    for (const bool withObfs : { false, true }) {
        const QJsonObject translated = apiUtils::translateLegacyHysteria2Outbound(legacyOutbound(withObfs));
        const QJsonObject stream = translated.value(QStringLiteral("streamSettings")).toObject();
        const QJsonObject finalMask = stream.value(QStringLiteral("finalmask")).toObject();
        const QJsonObject quic = finalMask.value(QStringLiteral("quicParams")).toObject();

        check(translated.value(QStringLiteral("protocol")).toString() == QStringLiteral("hysteria"),
              "protocol translated to \"hysteria\"");
        check(quic.value(QStringLiteral("keepAlivePeriod")).toInt() == 10,
              withObfs ? "obfs pool: keepAlivePeriod = 10" : "plain pool: keepAlivePeriod = 10");
        check(quic.value(QStringLiteral("maxIdleTimeout")).toInt() == 60,
              withObfs ? "obfs pool: maxIdleTimeout = 60" : "plain pool: maxIdleTimeout = 60");

        if (withObfs) {
            const QJsonArray udp = finalMask.value(QStringLiteral("udp")).toArray();
            check(udp.size() == 1
                          && udp.at(0).toObject().value(QStringLiteral("type")).toString()
                                  == QStringLiteral("salamander"),
                  "obfs UDP mask survives next to quicParams");
        }

        const QJsonObject again = apiUtils::translateLegacyHysteria2Outbound(translated);
        check(again == translated, withObfs ? "obfs pool: translation is idempotent"
                                            : "plain pool: translation is idempotent");
    }

    QJsonObject other;
    other[QStringLiteral("protocol")] = QStringLiteral("vless");
    check(apiUtils::translateLegacyHysteria2Outbound(other) == other,
          "a non-hysteria2 outbound is untouched");

    if (g_failed == 0) {
        std::printf("\nALL CHECKS PASSED\n");
    } else {
        std::printf("\n%d CHECK(S) BAD\n", g_failed);
    }
    return g_failed == 0 ? 0 : 1;
}

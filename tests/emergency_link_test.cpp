// Standalone acceptance test for the `frkn://e/` link decoder.
//
// The link is minted by env/dev/scripts/frkn-emergency-link.py with the LINK
// PUBLIC key; the app decodes it with the matching LINK PRIVATE key that ships
// as the `:/link_private.pem` resource (overridable through FRKN_LINK_KEY_FILE
// for this harness). The production decoder is compiled here unchanged, so a
// format drift on either side fails here instead of in the field.
//
// Build & run:
//   QT=/Users/2pizza/c/6.10.1/6.10.1/macos
//   clang++ -std=c++20 -fPIC tests/emergency_link_test.cpp \
//     client/core/api/emergencyLink.cpp \
//     client/3rd/QSimpleCrypto/src/sources/QRsa.cpp \
//     -I client -I client/3rd/QSimpleCrypto/src -I client/3rd/QSimpleCrypto/src/include \
//     -I client/3rd-prebuilt/3rd-prebuilt/openssl/macos/include \
//     -I $QT/lib/QtCore.framework/Headers -F $QT/lib -framework QtCore \
//     -L client/3rd-prebuilt/3rd-prebuilt/openssl/macos/lib -lssl -lcrypto \
//     -Wl,-rpath,$QT/lib -o /tmp/emergency_link_test
//   The test pins one exact link: mint it with the same subscription and epoch,
//   python3 env/dev/scripts/frkn-emergency-link.py --url https://api.test-host.xyz/ \
//     --subscription 11111111-2222-3333-4444-555555555555 --days 30 --epoch 7 > /tmp/link
//   FRKN_LINK_KEY_FILE=client/link_private.pem EMERGENCY_LINK="$(cat /tmp/link)" /tmp/emergency_link_test

#include <QCoreApplication>
#include <QString>

#include <cstdio>

#include "core/api/emergencyLink.h"

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);

    int failures = 0;
    const auto check = [&](const char *what, bool ok) {
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
        if (!ok) {
            ++failures;
        }
    };

    const QString good = QString::fromUtf8(qgetenv("EMERGENCY_LINK"));
    if (good.isEmpty()) {
        std::printf("FAIL: EMERGENCY_LINK is not set\n");
        return 2;
    }

    QString error;
    const auto link = frkn::emergency_link::decode(good, &error);
    check("valid link decodes", link.isValid());
    if (!link.isValid()) {
        std::printf("  reason: %s\n", error.toUtf8().constData());
        return 1;
    }
    check("base_url is the minted host", link.url == QLatin1String("https://api.test-host.xyz/"));
    check("subscription id carried",
          link.subscriptionId == QLatin1String("11111111-2222-3333-4444-555555555555"));
    check("epoch carried", link.epoch == 7);
    check("expiry in the future", link.expiresAt > 0 && !link.isExpired());

    // A flipped byte in the ciphertext must fail authentication, not decode to
    // garbage (GCM tag) — a tampered link is how a hostile base_url would arrive.
    QString tampered = good;
    const int pos = tampered.size() - 8;
    tampered[pos] = (tampered.at(pos) == QLatin1Char('A')) ? QLatin1Char('B') : QLatin1Char('A');
    const auto bad = frkn::emergency_link::decode(tampered, &error);
    check("tampered link is rejected", !bad.isValid());

    check("plain uuid is not a link",
          !frkn::emergency_link::looksLikeLink(QStringLiteral("11111111-2222-3333-4444-555555555555")));
    check("link prefix is recognised", frkn::emergency_link::looksLikeLink(good));

    std::printf(failures ? "RESULT: %d failure(s)\n" : "RESULT: ok\n", failures);
    return failures ? 1 : 0;
}

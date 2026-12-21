// Contract test for the AWG version badge (client/ui/models/awg_version.h).
//
// The client has no unit-test harness of its own, so this is a standalone
// QtCore-only program: it compiles the very header the app uses and pins the
// obfuscation profiles the api actually sends (snake_case JSON, taken from
// prod `inbounds.awg_obfuscation`), because the whole classification is "which
// keys are present in that object".
//
// Build & run (macOS, Qt from the repo's toolchain):
//   QT=~/c/6.10.1/6.10.1/macos
//   clang++ -std=c++20 -fPIC tests/awg_version_test.cpp \
//     -I client/ui/models -I $QT/lib/QtCore.framework/Headers \
//     -F $QT/lib -framework QtCore -Wl,-rpath,$QT/lib \
//     -o /tmp/awg_version_test && /tmp/awg_version_test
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

#include <cstdio>

#include "awg_version.h"

namespace
{
int failures = 0;

void checkText(const char *what, const QString &got, const QString &expected)
{
    if (got != expected) {
        std::printf("not ok %s: got \"%s\", expected \"%s\"\n", what, got.toUtf8().constData(),
                    expected.toUtf8().constData());
        ++failures;
    } else {
        std::printf("ok   %s = \"%s\"\n", what, got.toUtf8().constData());
    }
}

QJsonObject parse(const char *json)
{
    return QJsonDocument::fromJson(QByteArray(json)).object();
}

QJsonObject nodeWith(const QJsonObject &obfuscation)
{
    QJsonObject node;
    node["endpoint"] = "1.2.3.4:51820";
    node["obfuscation"] = obfuscation;
    return node;
}
} // namespace

int main()
{
    // (a) A live 3.1 node: the 3.1 flags travel next to every 3.0 key, so 3.1
    //     must win. Shape copied from prod `inbounds.awg_obfuscation`.
    const QJsonObject prod31 = parse(
            R"({"h1":"1","h2":"2","h3":"3","h4":"4","i1":"","i2":"","i3":"","i4":"","i5":"",
                "jc":2,"s1":41,"s2":41,"s3":41,"s4":41,"jmax":67,"jmin":19,
                "rekey_timeout":"6-7","disable_cookies":true,"random_trailers":true,
                "rekey_after_time":"112-145","keepalive_timeout":"8-11",
                "reject_after_time":"176-206",
                "header_protection_key":"cF8q7ZM04+MiHvrNbfeOHOq+aUf1zxBdH1p7TLaRL+I=",
                "max_handshake_attempts":"16-20","content_padding_addition":"8-44"})");
    checkText("live 3.1 profile", awg_version::ofObfuscation(prod31), "3.1");

    // (b) 3.0 only: header protection and timings, no 3.1 flags.
    checkText("3.0 profile (header protection, no 3.1 flags)",
              awg_version::ofObfuscation(parse(
                      R"({"jc":4,"s1":30,"s2":31,"s3":32,"s4":33,"h1":"10","h2":"11",
                          "header_protection_key":"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=",
                          "content_padding_addition":"0-8"})")),
              "3.0");
    checkText("3.0 profile (only rekey_after_time)",
              awg_version::ofObfuscation(parse(R"({"jc":4,"rekey_after_time":"110-130"})")), "3.0");

    // (c) 2.0 baseline: the classic descriptors only.
    checkText("2.0 baseline (prod shape: ranges, i1 set)",
              awg_version::ofObfuscation(parse(
                      R"({"h1":"100000-200000","h2":"300000-400000","h3":"500000-600000",
                          "h4":"700000-800000","i1":"<r 128>","i2":"","i3":"","i4":"","i5":"",
                          "jc":5,"s1":48,"s2":47,"s3":22,"s4":11,"jmax":136,"jmin":69})")),
              "2.0");
    checkText("2.0 baseline (numbers only)",
              awg_version::ofObfuscation(parse(R"({"jc":7,"jmin":57,"jmax":141})")), "2.0");

    // (d) 3.1 flags sent as false are not applied: the profile falls back to the
    //     next group it actually has.
    checkText("3.1 flags false -> 2.0",
              awg_version::ofObfuscation(parse(
                      R"({"jc":7,"random_trailers":false,"disable_cookies":false})")),
              "2.0");
    checkText("3.1 flags false + 3.0 key -> 3.0",
              awg_version::ofObfuscation(parse(
                      R"({"jc":7,"random_trailers":false,"rekey_timeout":"4-6"})")),
              "3.0");
    checkText("one of the two 3.1 flags on -> 3.1",
              awg_version::ofObfuscation(parse(R"({"jc":7,"disable_cookies":true})")), "3.1");

    // (e) The INI spelling of the same switch ("on"/"off") means the same thing.
    checkText("3.1 flag spelled \"on\"",
              awg_version::ofObfuscation(parse(R"({"jc":7,"random_trailers":"on"})")), "3.1");
    checkText("3.1 flag spelled \"off\"",
              awg_version::ofObfuscation(parse(R"({"jc":7,"random_trailers":"off"})")), "2.0");

    // (f) Empty strings are absent, not set: the api serializes unset descriptors
    //     as "" instead of omitting them.
    checkText("empty 3.0 descriptor is absent",
              awg_version::ofObfuscation(parse(R"({"jc":7,"header_protection_key":""})")), "2.0");

    // (g) No profile at all -> empty: the pill stays hidden (a wireguard or
    //     hysteria2 pool, or a node that did not send one).
    checkText("empty obfuscation object",
              awg_version::ofObfuscation(QJsonObject {}), QString());
    checkText("node without obfuscation", awg_version::ofNode(parse(R"({"endpoint":"1.2.3.4:51820"})")),
              QString());

    // (h) ofNodes: the version comes from the card's nodes; the first node that
    //     carries a profile answers, a node without one is skipped.
    QJsonArray bareThen31;
    bareThen31.append(parse(R"({"endpoint":"1.1.1.1:51820"})"));
    bareThen31.append(nodeWith(parse(R"({"jc":7,"random_trailers":true})")));
    checkText("card: first node bare, second 3.1", awg_version::ofNodes(bareThen31), "3.1");

    QJsonArray two20;
    two20.append(nodeWith(parse(R"({"jc":5,"s1":48})")));
    two20.append(nodeWith(parse(R"({"jc":5,"s1":48})")));
    checkText("card: both nodes 2.0", awg_version::ofNodes(two20), "2.0");

    QJsonArray none;
    none.append(parse(R"({"endpoint":"1.1.1.1:51820"})"));
    checkText("card: no node has a profile", awg_version::ofNodes(none), QString());
    checkText("card: empty node list", awg_version::ofNodes(QJsonArray {}), QString());

    std::printf("\n%s (%d failure%s)\n", failures == 0 ? "PASS" : "not ok", failures,
                failures == 1 ? "" : "s");
    return failures == 0 ? 0 : 1;
}

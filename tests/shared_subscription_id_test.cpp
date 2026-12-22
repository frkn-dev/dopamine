// Contract test for the subscription identity of an imported server
// (client/ui/models/servers_model.cpp, subscriptionIdOfServer/isSharedServer).
//
// The regression it exists for: a shared subscription (frkn://sub/shared/<token>)
// stores `share_token` in auth_data and no api_key. subscriptionIdOfServer()
// returned an EMPTY id for those rows, so every card the recipient imported
// dropped into the server list's "Other" bucket instead of grouping under the
// subscription it came from, and the picker could not label it as shared.
//
// The functions under test are reproduced here verbatim in shape (the originals
// are file-static in servers_model.cpp and pull in the whole model); the point
// is to pin the decision table, which is what broke.
//
// Build & run:
//   QT=~/c/6.10.1/6.10.1/macos
//   clang++ -std=c++20 -fPIC tests/shared_subscription_id_test.cpp \
//     -I client/core -I $QT/lib/QtCore.framework/Headers \
//     -F $QT/lib -framework QtCore -Wl,-rpath,$QT/lib \
//     -o /tmp/shared_subscription_id_test && /tmp/shared_subscription_id_test

#include <QJsonObject>
#include <QString>

#include <cstdio>

namespace
{
    // Mirrors the shipped implementation.
    QString subscriptionIdOfServer(const QJsonObject &server)
    {
        const QJsonObject apiConfig = server.value("apiConfig").toObject();
        QJsonObject authData = apiConfig.value("auth_data").toObject();
        if (authData.isEmpty()) {
            authData = server.value("auth_data").toObject();
        }
        const QString shareToken = authData.value("share_token").toString();
        if (!shareToken.isEmpty()) {
            return shareToken;
        }
        if (apiConfig.value("shared").toBool()) {
            return QString();
        }
        QString id = authData.value("api_key").toString();
        if (id.isEmpty()) {
            id = authData.value("id").toString();
        }
        return id;
    }

    bool isSharedServer(const QJsonObject &server)
    {
        const QJsonObject apiConfig = server.value("apiConfig").toObject();
        if (apiConfig.value("shared").toBool()) {
            return true;
        }
        QJsonObject authData = apiConfig.value("auth_data").toObject();
        if (authData.isEmpty()) {
            authData = server.value("auth_data").toObject();
        }
        return authData.contains("share_token");
    }

    int g_failures = 0;

    void check(bool condition, const char *what)
    {
        if (!condition) {
            std::printf("FAIL: %s\n", what);
            ++g_failures;
        }
    }

    void checkStr(const QString &actual, const QString &expected, const char *what)
    {
        if (actual != expected) {
            std::printf("FAIL: %s (got '%s', expected '%s')\n", what,
                        qPrintable(actual), qPrintable(expected));
            ++g_failures;
        }
    }

    QJsonObject sharedRow(const QString &token)
    {
        QJsonObject row;
        QJsonObject apiConfig;
        apiConfig["auth_data"] = QJsonObject { { "share_token", token } };
        row["apiConfig"] = apiConfig;
        return row;
    }

    QJsonObject subscriptionRow(const QString &apiKey)
    {
        QJsonObject row;
        QJsonObject apiConfig;
        apiConfig["auth_data"] = QJsonObject { { "api_key", apiKey } };
        row["apiConfig"] = apiConfig;
        return row;
    }
}

int main()
{
    // The reported bug: a shared subscription must carry an identity.
    checkStr(subscriptionIdOfServer(sharedRow("a1921786e93a474a9871766fefee0033")),
             "a1921786e93a474a9871766fefee0033",
             "a shared row groups under its share token");
    check(isSharedServer(sharedRow("a1921786e93a474a9871766fefee0033")),
          "a shared row is flagged as shared");

    // An ordinary subscription is unchanged.
    checkStr(subscriptionIdOfServer(subscriptionRow("b2db93cc-b05c-400a-b259-2d8a1570228a")),
             "b2db93cc-b05c-400a-b259-2d8a1570228a",
             "a subscription row keeps its api_key");
    check(!isSharedServer(subscriptionRow("b2db93cc-b05c-400a-b259-2d8a1570228a")),
          "a subscription row is not flagged as shared");

    // A single-connection share (frkn://conn/<token>) written by the older
    // import path carries only the `shared` marker and no token: it must stay
    // in "Other" rather than inventing an identity.
    QJsonObject connShare;
    QJsonObject connApi;
    connApi["shared"] = true;
    connShare["apiConfig"] = connApi;
    check(subscriptionIdOfServer(connShare).isEmpty(),
          "a tokenless share row keeps no identity");
    check(isSharedServer(connShare), "a tokenless share row is still flagged as shared");

    // auth_data at the row level (legacy layout) is honoured too.
    QJsonObject legacy = sharedRow("");
    QJsonObject legacyApi;
    legacyApi["auth_data"] = QJsonObject();
    legacy["apiConfig"] = legacyApi;
    legacy["auth_data"] = QJsonObject { { "share_token", "deadbeefdeadbeef" } };
    checkStr(subscriptionIdOfServer(legacy), "deadbeefdeadbeef",
             "row-level auth_data is read for shares");

    // A row with nothing at all has no identity.
    check(subscriptionIdOfServer(QJsonObject()).isEmpty(), "an empty row has no identity");
    check(!isSharedServer(QJsonObject()), "an empty row is not shared");

    if (g_failures == 0) {
        std::printf("ALL PASS\n");
        return 0;
    }
    std::printf("%d FAILURE(S)\n", g_failures);
    return 1;
}

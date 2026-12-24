#include "core/api/apiFallback.h"
#include "core/api/apiDefs.h"
#include "keyActivationController.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QThread>

#include "dopamine_application.h"

namespace
{

    // Key activation goes to the shard flow, not to `/key/activate`. The site
    // gets there through its browser `Origin`, which the api whitelists; the app
    // sends no `Origin`, so `/key/activate` would fall back to the legacy
    // catalogue and the payer would get v1 connections and no grant at all —
    // no cards, no shards. `/v1/activate` states the flow explicitly and answers
    // the same envelope (`response.instance.Key`), so nothing else changes here.

    QJsonObject keyObjectFromResponse(const QByteArray &responseData)
    {
        const QJsonObject body = QJsonDocument::fromJson(responseData).object();
        const QJsonObject response = body.value(QStringLiteral("response")).toObject();
        const QJsonObject instance =
                response.value(QStringLiteral("instance")).toObject().value(QStringLiteral("Key")).toObject();
        if (!instance.isEmpty()) {
            return instance;
        }
        // The shard flow answers flat as well; take it if the envelope is gone.
        return response;
    }
}

KeyActivationController::KeyActivationController(QObject *parent) : QObject(parent)
{
}

void KeyActivationController::validateKey(const QString &code)
{
    // Ensure we run on the Qt main thread (QNetworkAccessManager requires it)
    if (QThread::currentThread() != this->thread()) {
        QMetaObject::invokeMethod(this, [this, code]() { validateKey(code); }, Qt::QueuedConnection);
        return;
    }

    const QString validatePath = QStringLiteral("/key/validate?key=") + QUrl::toPercentEncoding(code);

    apiFallback::run(
        amnApp->networkManager(), validatePath,
        [](const QUrl &url) {
            QNetworkRequest request(url);
            request.setRawHeader("Accept", "application/json");
            // Per host, not per request: this walks gatewayEndpoints(), and a
            // blocked mirror swallows the SYN for the whole timeout.
            request.setTransferTimeout(apiDefs::apiHostTimeoutMsecs);
            return request;
        },
        [](QNetworkAccessManager *nam, const QNetworkRequest &request) { return nam->get(request); },
        [this, code](QNetworkReply *reply) {
        if (!reply) {
            qWarning() << "[KEY] validate failed: every mirror is down";
            emit keyErrorOccurred(tr("Connection failed, try again"));
            return;
        }
        reply->deleteLater();

        const QByteArray responseData = reply->readAll();
        if (reply->error() != QNetworkReply::NoError) {
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            qWarning() << "[KEY] validate failed:" << reply->errorString() << "status:" << status
                       << "response:" << responseData;
            if (status == 400 && responseData.contains("Key is not valid")) {
                emit keyErrorOccurred(tr("Check the key — looks like a typo"));
            } else if (status == 404) {
                emit keyErrorOccurred(tr("This key does not exist"));
            } else {
                emit keyErrorOccurred(tr("Connection failed, try again"));
            }
            return;
        }

        const QJsonObject key = keyObjectFromResponse(responseData);
        const QString subscriptionId = key.value(QStringLiteral("subscription_id")).toString();

        if (key.value(QStringLiteral("activated")).toBool()) {
            // reinstall case: silently import the already linked subscription
            if (!subscriptionId.isEmpty()) {
                emit keyAlreadyLinked(subscriptionId);
            } else {
                emit keyErrorOccurred(tr("Key is already activated"));
            }
            return;
        }

        const QString kind = key.value(QStringLiteral("kind")).toString();

        // Valid but not activated yet: activate it right away. The user bought
        // the key and a second confirmation tap adds nothing but a chance to
        // lose the key. The details still travel with keyValidationPassed so
        // the drawer can render the plan when the api asks for an email (lite
        // keys) — see emailRequired().
        emit keyValidationPassed(code, key.value(QStringLiteral("days")).toInt(),
                                 key.value(QStringLiteral("traffic_gib")).toInt(), kind == QLatin1String("lite"));
        activateKey(code);
    });
}

void KeyActivationController::activateKey(const QString &code, const QString &email)
{
    // Ensure we run on the Qt main thread (QNetworkAccessManager requires it)
    if (QThread::currentThread() != this->thread()) {
        QMetaObject::invokeMethod(this, [this, code, email]() { activateKey(code, email); }, Qt::QueuedConnection);
        return;
    }

    QJsonObject body;
    body[QStringLiteral("code")] = code;
    body[QStringLiteral("subscription_id")] = QJsonValue::Null;
    body[QStringLiteral("email")] = email.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(email);

    const QByteArray activateBody = QJsonDocument(body).toJson();

    apiFallback::run(
        amnApp->networkManager(), QStringLiteral("/v1/activate"),
        [](const QUrl &url) {
            QNetworkRequest request(url);
            request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
            request.setRawHeader("Accept", "application/json");
            // Per host, not per request: this walks gatewayEndpoints(), and a
            // blocked mirror swallows the SYN for the whole timeout.
            request.setTransferTimeout(apiDefs::apiHostTimeoutMsecs);
            return request;
        },
        [activateBody](QNetworkAccessManager *nam, const QNetworkRequest &request) { return nam->post(request, activateBody); },
        [this, code](QNetworkReply *reply) {
        if (!reply) {
            // Every mirror refused: the key was never sent, so it stays unspent
            // and the user can retry once the api is reachable again.
            qWarning() << "[KEY] activate failed: every mirror is down";
            emit keyErrorOccurred(tr("Connection failed, try again"));
            return;
        }
        reply->deleteLater();

        const QByteArray responseData = reply->readAll();
        if (reply->error() != QNetworkReply::NoError) {
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            qWarning() << "[KEY] activate failed:" << reply->errorString() << "status:" << status
                       << "response:" << responseData;
            const bool noAnswer = status == 0 || status >= 500 || reply->error() == QNetworkReply::TimeoutError
                    || reply->error() == QNetworkReply::OperationCanceledError;
            if (status == 503) {
                // The api could not place the subscription on any shard
                // (`plan_not_configured`, `no_live_shard`, `assign_failed`).
                // The key is deliberately left unspent, so retrying later works.
                emit keyErrorOccurred(tr("No servers available right now. The key was not used — please contact support."));
            } else if (status == 400 && responseData.contains("email_required")) {
                emit emailRequired();
            } else if (status == 404) {
                emit keyErrorOccurred(tr("This key does not exist"));
            } else if (noAnswer || (status == 400 && responseData.contains("Key already activated"))) {
                recoverActivation(code);
            } else {
                emit keyErrorOccurred(tr("Connection failed, try again"));
            }
            return;
        }

        const QString subscriptionId = keyObjectFromResponse(responseData).value(QStringLiteral("subscription_id")).toString();
        if (subscriptionId.isEmpty()) {
            qWarning() << "[KEY] no subscription id in activate response:" << responseData;
            emit keyErrorOccurred(tr("Connection failed, try again"));
            return;
        }

        emit keyActivated(subscriptionId);
    });
}

void KeyActivationController::recoverActivation(const QString &code)
{
    const QString validatePath = QStringLiteral("/key/validate?key=") + QUrl::toPercentEncoding(code);
    apiFallback::run(
        amnApp->networkManager(), validatePath,
        [](const QUrl &url) {
            QNetworkRequest request(url);
            request.setRawHeader("Accept", "application/json");
            // Per host, not per request: this walks gatewayEndpoints(), and a
            // blocked mirror swallows the SYN for the whole timeout.
            request.setTransferTimeout(apiDefs::apiHostTimeoutMsecs);
            return request;
        },
        [](QNetworkAccessManager *nam, const QNetworkRequest &request) { return nam->get(request); },
        [this](QNetworkReply *reply) {
        if (!reply) {
            emit keyErrorOccurred(tr("Connection failed, try again"));
            return;
        }
        reply->deleteLater();
        const QJsonObject key = keyObjectFromResponse(reply->readAll());
        const QString subscriptionId = key.value(QStringLiteral("subscription_id")).toString();
        if (reply->error() == QNetworkReply::NoError && key.value(QStringLiteral("activated")).toBool() && !subscriptionId.isEmpty()) {
            qWarning() << "[KEY] activate response lost, subscription already linked";
            emit keyActivated(subscriptionId);
            return;
        }
        emit keyErrorOccurred(tr("Connection failed, try again"));
    });
}

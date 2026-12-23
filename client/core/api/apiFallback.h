#pragma once

#include "core/api/apiDefs.h"

#include <QEventLoop>
#include <QList>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QUrl>

#include <functional>

/// Walking the mirror chain for callers that build their own QNetworkRequest
/// instead of going through GatewayController.
///
/// GatewayController already retries on another endpoint, but a dozen call
/// sites (key activation, /short, /subscription, /sub, /status, the tunnel DNS
/// probe) talk to the api directly. They used to keep a hardcoded host; they now
/// all walk apiDefs::gatewayEndpoints() in order, and only the first host that
/// answers gets used.
///
/// Rules that matter:
///  * a 4xx answer means the server is alive and the request is wrong — retrying
///    on another mirror gives the same 4xx, so it is returned immediately;
///  * a 5xx, a timeout, a refused connection or a failed DNS lookup means the
///    mirror is unusable — the next one is tried;
///  * when every mirror fails the handler is called with nullptr, and the
///    call site reports a failure exactly as it did for a network error.
namespace apiFallback {

using Handler = std::function<void(QNetworkReply *)>;
using RequestFactory = std::function<QNetworkRequest(const QUrl &)>;
using Sender = std::function<QNetworkReply *(QNetworkAccessManager *, const QNetworkRequest &)>;

/// True when the answer means "this mirror is unusable, try the next one".
inline bool shouldTryNext(QNetworkReply *reply)
{
    const QVariant status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
    const int code = status.isValid() ? status.toInt() : 0;

    if (code >= 400 && code < 500) {
        return false;
    }
    if (code >= 500) {
        return true;
    }
    if (code == 0) {
        return true;
    }
    return reply->error() != QNetworkReply::NoError;
}

namespace detail {

inline void run(QNetworkAccessManager *nam, const QString &path, int index,
                const RequestFactory &makeRequest, const Sender &send, const Handler &handler)
{
    const QStringList endpoints = apiDefs::gatewayEndpoints();
    if (index >= endpoints.size()) {
        handler(nullptr);
        return;
    }

    const QString relative = path.startsWith(QLatin1Char('/')) ? path.mid(1) : path;
    const QUrl url(endpoints.at(index) + relative);

    QNetworkRequest request = makeRequest(url);
    QNetworkReply *reply = send(nam, request);

    QObject::connect(reply, &QNetworkReply::finished, reply, [=]() {
        if (shouldTryNext(reply)) {
            reply->deleteLater();
            run(nam, path, index + 1, makeRequest, send, handler);
            return;
        }
        handler(reply);
    });
}

} // namespace detail

/// GET with the default request (no extra headers).
inline void get(QNetworkAccessManager *nam, const QString &path, const Handler &handler)
{
    detail::run(nam, path, 0,
                [](const QUrl &url) { return QNetworkRequest(url); },
                [](QNetworkAccessManager *manager, const QNetworkRequest &request) {
                    return manager->get(request);
                },
                handler);
}

/// POST a body with a content type, using the default request.
inline void post(QNetworkAccessManager *nam, const QString &path, const QByteArray &body,
                 const QByteArray &contentType, const Handler &handler)
{
    detail::run(nam, path, 0,
                [contentType](const QUrl &url) {
                    QNetworkRequest request(url);
                    request.setHeader(QNetworkRequest::ContentTypeHeader, contentType);
                    return request;
                },
                [body](QNetworkAccessManager *manager, const QNetworkRequest &request) {
                    return manager->post(request, body);
                },
                handler);
}

/// Escape hatch for call sites that need their own headers or a custom verb:
/// `makeRequest` receives the url of the current mirror, `send` performs the call.
inline void run(QNetworkAccessManager *nam, const QString &path, const RequestFactory &makeRequest,
                const Sender &send, const Handler &handler)
{
    detail::run(nam, path, 0, makeRequest, send, handler);
}

/// Blocking GET for worker-thread helpers that run their own event loop and need
/// the answer before they can continue. Returns the reply of the mirror that
/// answered, or nullptr when every mirror failed; the caller owns the reply.
inline QNetworkReply *getBlocking(QNetworkAccessManager *nam, const QString &path,
                                 const QList<QPair<QByteArray, QByteArray>> &headers,
                                 int timeoutMs)
{
    QNetworkReply *result = nullptr;
    bool finished = false;
    QEventLoop loop;

    run(nam, path,
        [headers, timeoutMs](const QUrl &url) {
            QNetworkRequest request(url);
            for (const auto &header : headers) {
                request.setRawHeader(header.first, header.second);
            }
            request.setTransferTimeout(timeoutMs);
            return request;
        },
        [](QNetworkAccessManager *manager, const QNetworkRequest &request) {
            return manager->get(request);
        },
        [&result, &finished, &loop](QNetworkReply *reply) {
            result = reply;
            finished = true;
            loop.quit();
        });

    if (!finished) {
        QTimer guard;
        guard.setSingleShot(true);
        QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
        // One attempt per mirror plus a margin, so the guard never cuts a
        // healthy chain short.
        guard.start(timeoutMs * int(apiDefs::gatewayEndpoints().size()) + 2000);
        loop.exec();
    }
    return result;
}

} // namespace apiFallback

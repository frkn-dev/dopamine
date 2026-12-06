#ifndef ERRORSTRINGS_H
#define ERRORSTRINGS_H

#include <QDebug>
#include <QString>

#include "defs.h"

using namespace frkn;

QString errorString(ErrorCode code);

/// The api's own error slug from a failed response body.
///
/// Every api answer is wrapped in `{status, message, response}` and a failure
/// carries the reason in `response.error` (`peers_limit`, `devices_limit`,
/// `subscription_blocked`, ...), falling back to `message`. Callers must branch
/// on this slug rather than on the HTTP code: a 409 alone cannot tell "this
/// device has too many tunnels" from "the subscription ran out of device
/// slots", and those need different words for the user.
QString apiFailureReason(const QString &body);

QDebug operator<<(QDebug debug, const ErrorCode &e);

#endif // ERRORSTRINGS_H

#ifndef EMERGENCYLINK_H
#define EMERGENCYLINK_H

#include <QString>

namespace frkn {

/// One decoded `frkn://e/<payload>` emergency link.
///
/// The payload is a one-way copy of the api envelope: the link is minted on the
/// server with the link *public* key and decrypted here with the link private
/// key, which is the only way an offline link can be both opaque and readable
/// by the app (there is no client-generated session key to wrap, unlike a live
/// api request). The key pair is dedicated to links and is not the AGW/api key.
struct EmergencyLink {
    QString url;      ///< base_url of the api mirror, with a trailing slash
    QString subscriptionId;  ///< subscription to import through that base_url
    qint64 expiresAt = 0;    ///< unix seconds; 0 = no expiry
    qint64 epoch = 0;        ///< mint order, used to drop stale overrides

    bool isValid() const { return !url.isEmpty(); }
    bool isExpired(qint64 now = 0) const;
};

namespace emergency_link {

/// True when `input` is addressed to the emergency-link handler at all.
bool looksLikeLink(const QString &input);

/// Decodes and verifies one link. On failure returns an invalid struct and puts
/// a short human-readable reason into `error`.
EmergencyLink decode(const QString &input, QString *error = nullptr);

} // namespace emergency_link
} // namespace frkn

#endif // EMERGENCYLINK_H

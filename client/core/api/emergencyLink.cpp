#include "emergencyLink.h"

#include <QByteArray>
#include <QDateTime>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <openssl/evp.h>
#include <openssl/rsa.h>

#include "QRsa.h"

namespace {

/// Link envelope layout (all bytes big-endian-free, plain):
///   [0]            format version (1)
///   [1 .. 256]     AES-256 key wrapped with the link public key (RSA-2048)
///   [257 .. 268]   AES-GCM nonce (12)
///   [269 .. end]   ciphertext, last 16 bytes are the GCM tag
constexpr char kLinkPrefix[] = "frkn://e/";
constexpr int kLinkPrefixLen = 9;
constexpr quint8 kFormatVersion = 1;
constexpr int kRsaWrappedKeyLen = 256;  // RSA-2048 modulus
constexpr int kNonceLen = 12;
constexpr int kTagLen = 16;
constexpr int kHeaderLen = 1 + kRsaWrappedKeyLen + kNonceLen;

QByteArray linkPrivateKey()
{
    QFile keyFile(QStringLiteral(":/link_private.pem"));
    if (keyFile.open(QIODevice::ReadOnly)) {
        return keyFile.readAll();
    }

    // Test/support hook: the standalone decoder test and a support build run
    // outside the resource bundle. Never set in a shipped configuration.
    const QByteArray overridePath = qgetenv("FRKN_LINK_KEY_FILE");
    if (!overridePath.isEmpty()) {
        QFile override(overridePath);
        if (override.open(QIODevice::ReadOnly)) {
            return override.readAll();
        }
    }
    return {};
}

/// AES-256-GCM open. `sealed` is ciphertext followed by the 16-byte tag.
bool aesGcmOpen(const QByteArray &key, const QByteArray &nonce, const QByteArray &sealed, QByteArray *out, QString *error)
{
    if (key.size() != 32) {
        *error = QStringLiteral("link key is not 32 bytes");
        return false;
    }
    if (sealed.size() <= kTagLen) {
        *error = QStringLiteral("link payload is too short");
        return false;
    }

    const QByteArray cipherText = sealed.left(sealed.size() - kTagLen);
    const QByteArray tag = sealed.right(kTagLen);

    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) {
        *error = QStringLiteral("cannot allocate cipher context");
        return false;
    }

    bool ok = false;
    QByteArray plain(cipherText.size() + 16, Qt::Uninitialized);
    int len = 0;
    int total = 0;

    do {
        if (EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1) {
            break;
        }
        if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, nonce.size(), nullptr) != 1) {
            break;
        }
        if (EVP_DecryptInit_ex(ctx, nullptr, nullptr, reinterpret_cast<const unsigned char *>(key.constData()),
                               reinterpret_cast<const unsigned char *>(nonce.constData())) != 1) {
            break;
        }
        if (EVP_DecryptUpdate(ctx, reinterpret_cast<unsigned char *>(plain.data()), &len,
                              reinterpret_cast<const unsigned char *>(cipherText.constData()), cipherText.size()) != 1) {
            break;
        }
        total = len;
        if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, kTagLen,
                                const_cast<char *>(tag.constData())) != 1) {
            break;
        }
        if (EVP_DecryptFinal_ex(ctx, reinterpret_cast<unsigned char *>(plain.data()) + total, &len) != 1) {
            *error = QStringLiteral("link authentication failed");
            break;
        }
        total += len;
        plain.truncate(total);
        *out = plain;
        ok = true;
    } while (false);

    EVP_CIPHER_CTX_free(ctx);
    return ok;
}

} // namespace

namespace frkn {

bool EmergencyLink::isExpired(qint64 now) const
{
    if (expiresAt <= 0) {
        return false;
    }
    const qint64 moment = now > 0 ? now : QDateTime::currentSecsSinceEpoch();
    return moment > expiresAt;
}

namespace emergency_link {

bool looksLikeLink(const QString &input)
{
    const QString trimmed = input.trimmed();
    return trimmed.startsWith(QLatin1String(kLinkPrefix));
}

EmergencyLink decode(const QString &input, QString *error)
{
    EmergencyLink result;
    QString localError;
    QString *err = error ? error : &localError;

    const QString trimmed = input.trimmed();
    if (!trimmed.startsWith(QLatin1String(kLinkPrefix))) {
        *err = QStringLiteral("not an emergency link");
        return result;
    }

    QString encoded = trimmed.mid(kLinkPrefixLen);
    encoded.remove(QRegularExpression(QStringLiteral("[\\s\\r\\n]")));
    if (encoded.endsWith(QLatin1Char('/'))) {
        encoded.chop(1);
    }

    QByteArray blob = QByteArray::fromBase64(encoded.toLatin1(), QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    if (blob.isEmpty()) {
        // Senders outside the bot may produce standard base64.
        blob = QByteArray::fromBase64(encoded.toLatin1());
    }
    if (blob.size() < kHeaderLen + kTagLen + 1) {
        *err = QStringLiteral("link payload is truncated");
        return result;
    }

    if (static_cast<quint8>(blob.at(0)) != kFormatVersion) {
        *err = QStringLiteral("unsupported link version");
        return result;
    }

    const QByteArray wrappedKey = blob.mid(1, kRsaWrappedKeyLen);
    const QByteArray nonce = blob.mid(1 + kRsaWrappedKeyLen, kNonceLen);
    const QByteArray sealed = blob.mid(kHeaderLen);

    const QByteArray pem = linkPrivateKey();
    if (pem.isEmpty()) {
        *err = QStringLiteral("link key resource is missing");
        return result;
    }

    QByteArray aesKey;
    {
        QSimpleCrypto::QRsa rsa;
        EVP_PKEY *privateKey = nullptr;
        try {
            privateKey = rsa.getPrivateKeyFromByteArray(pem, "");
        } catch (...) {
            privateKey = nullptr;
        }
        if (!privateKey) {
            *err = QStringLiteral("link private key is unreadable");
            return result;
        }
        try {
            aesKey = rsa.decrypt(wrappedKey, privateKey, RSA_PKCS1_PADDING);
        } catch (...) {
            aesKey.clear();
        }
        EVP_PKEY_free(privateKey);
    }
    if (aesKey.size() != 32) {
        *err = QStringLiteral("link key unwrap failed");
        return result;
    }

    QByteArray plain;
    if (!aesGcmOpen(aesKey, nonce, sealed, &plain, err)) {
        return result;
    }

    const QJsonObject payload = QJsonDocument::fromJson(plain).object();
    if (payload.isEmpty()) {
        *err = QStringLiteral("link payload is not JSON");
        return result;
    }

    result.url = payload.value(QStringLiteral("u")).toString().trimmed();
    result.subscriptionId = payload.value(QStringLiteral("id")).toString().trimmed();
    result.expiresAt = static_cast<qint64>(payload.value(QStringLiteral("exp")).toDouble());
    result.epoch = static_cast<qint64>(payload.value(QStringLiteral("epoch")).toDouble());

    if (result.url.isEmpty()) {
        *err = QStringLiteral("link carries no endpoint");
        result.url.clear();
        return result;
    }
    if (!result.url.startsWith(QLatin1String("https://"))) {
        *err = QStringLiteral("link endpoint is not https");
        result.url.clear();
        return result;
    }
    if (!result.url.endsWith(QLatin1Char('/'))) {
        result.url.append(QLatin1Char('/'));
    }
    if (result.isExpired()) {
        *err = QStringLiteral("link has expired");
        result.url.clear();
        return result;
    }

    return result;
}

} // namespace emergency_link
} // namespace frkn

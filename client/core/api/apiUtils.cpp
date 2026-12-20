#include "apiServiceTypes.h"
#include "apiUtils.h"

#include <QDateTime>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace
{
    const QByteArray AMNEZIA_CONFIG_SIGNATURE = QByteArray::fromHex("000000ff");

    QString escapeUnicode(const QString &input)
    {
        QString output;
        for (QChar c : input) {
            if (c.unicode() < 0x20 || c.unicode() > 0x7E) {
                output += QString("\\u%1").arg(QString::number(c.unicode(), 16).rightJustified(4, '0'));
            } else {
                output += c;
            }
        }
        return output;
    }
}

bool apiUtils::isSubscriptionExpired(const QString &subscriptionEndDate)
{
    QDateTime now = QDateTime::currentDateTimeUtc();
    QDateTime endDate = QDateTime::fromString(subscriptionEndDate, Qt::ISODateWithMs);
    return endDate < now;
}

bool apiUtils::isServerFromApi(const QJsonObject &serverConfigObject)
{
    auto configVersion = serverConfigObject.value(apiDefs::key::configVersion).toInt();
    switch (configVersion) {
    case apiDefs::ConfigSource::Telegram: return true;
    case apiDefs::ConfigSource::AmneziaGateway: return true;
    default: return false;
    }
}

apiDefs::ConfigType apiUtils::getConfigType(const QJsonObject &serverConfigObject)
{
    auto configVersion = serverConfigObject.value(apiDefs::key::configVersion).toInt();

    switch (configVersion) {
    case apiDefs::ConfigSource::Telegram: {
        constexpr QLatin1String freeV2Endpoint(FREE_V2_ENDPOINT);
        constexpr QLatin1String premiumV1Endpoint(PREM_V1_ENDPOINT);

        auto apiEndpoint = serverConfigObject.value(apiDefs::key::apiEndpoint).toString();

        if (apiEndpoint.contains(premiumV1Endpoint)) {
            return apiDefs::ConfigType::AmneziaPremiumV1;
        } else if (apiEndpoint.contains(freeV2Endpoint)) {
            return apiDefs::ConfigType::AmneziaFreeV2;
        }
    };
    case apiDefs::ConfigSource::AmneziaGateway: {
        const QString servicePremium = apiServiceTypes::premiumTier();
        const QString serviceFree = apiServiceTypes::freeTier();
        constexpr QLatin1String serviceExternalPremium("external-premium");

        auto apiConfigObject = serverConfigObject.value(apiDefs::key::apiConfig).toObject();
        auto serviceType = apiServiceTypes::planOrServiceType(apiConfigObject);

        if (serviceType == servicePremium || serviceType == apiServiceTypes::accessPlan()) {
            return apiDefs::ConfigType::AmneziaPremiumV2;
        } else if (serviceType == serviceFree) {
            return apiDefs::ConfigType::AmneziaFreeV3;
        } else if (serviceType == serviceExternalPremium) {
            return apiDefs::ConfigType::ExternalPremium;
        }
    }
    default: {
        return apiDefs::ConfigType::SelfHosted;
    }
    };
}

apiDefs::ConfigSource apiUtils::getConfigSource(const QJsonObject &serverConfigObject)
{
    return static_cast<apiDefs::ConfigSource>(serverConfigObject.value(apiDefs::key::configVersion).toInt());
}

frkn::ErrorCode apiUtils::checkNetworkReplyErrors(const QList<QSslError> &sslErrors, const QString &replyErrorString,
                                                     const QNetworkReply::NetworkError &replyError, const int httpStatusCode,
                                                     const QByteArray &responseBody)
{
    const int httpStatusCodeConflict = 409;
    const int httpStatusCodeNotFound = 404;
    const int httpStatusCodeNotImplemented = 501;

    if (!sslErrors.empty()) {
        qDebug().noquote() << sslErrors;
        return frkn::ErrorCode::ApiConfigSslError;
    } else if (replyError == QNetworkReply::NoError) {
        return frkn::ErrorCode::NoError;
    } else if (replyError == QNetworkReply::NetworkError::OperationCanceledError
               || replyError == QNetworkReply::NetworkError::TimeoutError) {
        qDebug() << replyError;
        return frkn::ErrorCode::ApiConfigTimeoutError;
    } else if (replyError == QNetworkReply::NetworkError::OperationNotImplementedError) {
        qDebug() << replyError;
        return frkn::ErrorCode::ApiUpdateRequestError;
    } else {
        qDebug() << QString::fromUtf8(responseBody);
        qDebug() << replyError;
        qDebug() << replyErrorString;
        qDebug() << httpStatusCode;

        int httpStatusFromBody = -1;
        QString messageFromBody;
        QJsonDocument jsonDoc = QJsonDocument::fromJson(responseBody);
        if (jsonDoc.isObject()) {
            QJsonObject jsonObj = jsonDoc.object();
            httpStatusFromBody = jsonObj.value("http_status").toInt(-1);
            if (httpStatusFromBody < 0) {
                httpStatusFromBody = jsonObj.value("status").toInt(-1);
            }
            messageFromBody = jsonObj.value("message").toString();
        }
        const int effectiveStatus = httpStatusFromBody > 0 ? httpStatusFromBody : httpStatusCode;

        if (effectiveStatus == httpStatusCodeConflict) {
            return frkn::ErrorCode::ApiConfigLimitError;
        } else if (effectiveStatus == httpStatusCodeNotFound || messageFromBody == QLatin1String("node_not_found")) {
            return frkn::ErrorCode::ApiNotFoundError;
        } else if (effectiveStatus == httpStatusCodeNotImplemented) {
            return frkn::ErrorCode::ApiUpdateRequestError;
        }
        return frkn::ErrorCode::ApiConfigDownloadError;
    }

    qDebug() << "something went wrong";
    return frkn::ErrorCode::InternalError;
}

bool apiUtils::isPremiumServer(const QJsonObject &serverConfigObject)
{
    static const QSet<apiDefs::ConfigType> premiumTypes = { apiDefs::ConfigType::AmneziaPremiumV1, apiDefs::ConfigType::AmneziaPremiumV2,
                                                            apiDefs::ConfigType::ExternalPremium };
    return premiumTypes.contains(getConfigType(serverConfigObject));
}

QString apiUtils::getPremiumV1VpnKey(const QJsonObject &serverConfigObject)
{
    if (apiUtils::getConfigType(serverConfigObject) != apiDefs::ConfigType::AmneziaPremiumV1) {
        return {};
    }

    QList<QPair<QString, QVariant>> orderedFields;
    orderedFields.append(qMakePair(apiDefs::key::name, serverConfigObject[apiDefs::key::name].toString()));
    orderedFields.append(qMakePair(apiDefs::key::description, serverConfigObject[apiDefs::key::description].toString()));
    orderedFields.append(qMakePair(apiDefs::key::configVersion, serverConfigObject[apiDefs::key::configVersion].toDouble()));
    orderedFields.append(qMakePair(apiDefs::key::protocol, serverConfigObject[apiDefs::key::protocol].toString()));
    orderedFields.append(qMakePair(apiDefs::key::apiEndpoint, serverConfigObject[apiDefs::key::apiEndpoint].toString()));
    orderedFields.append(qMakePair(apiDefs::key::apiKey, serverConfigObject[apiDefs::key::apiKey].toString()));

    QString vpnKeyStr = "{";
    for (int i = 0; i < orderedFields.size(); ++i) {
        const auto &pair = orderedFields[i];
        if (pair.second.typeId() == QMetaType::Type::QString) {
            vpnKeyStr += "\"" + pair.first + "\": \"" + pair.second.toString() + "\"";
        } else if (pair.second.typeId() == QMetaType::Type::Double || pair.second.typeId() == QMetaType::Type::Int) {
            vpnKeyStr += "\"" + pair.first + "\": " + QString::number(pair.second.toDouble(), 'f', 1);
        }

        if (i < orderedFields.size() - 1) {
            vpnKeyStr += ", ";
        }
    }
    vpnKeyStr += "}";

    QByteArray vpnKeyCompressed = escapeUnicode(vpnKeyStr).toUtf8();
    vpnKeyCompressed = qCompress(vpnKeyCompressed, 6);
    vpnKeyCompressed = vpnKeyCompressed.mid(4);

    QByteArray signedData = AMNEZIA_CONFIG_SIGNATURE + vpnKeyCompressed;

    return QString("vpn://%1").arg(QString(signedData.toBase64(QByteArray::Base64UrlEncoding)));
}

QString apiUtils::getPremiumV2VpnKey(const QJsonObject &serverConfigObject)
{
    if (apiUtils::getConfigType(serverConfigObject) != apiDefs::ConfigType::AmneziaPremiumV2) {
        return {};
    }

    QString vpnKeyText = "";

    auto apiConfig = serverConfigObject.value(apiDefs::key::apiConfig).toObject();
    auto authData = serverConfigObject.value(QLatin1String("auth_data")).toObject();

    const QString name = serverConfigObject.value(apiDefs::key::name).toString();
    const QString description = serverConfigObject.value(apiDefs::key::description).toString();
    const double configVersion = serverConfigObject.value(apiDefs::key::configVersion).toDouble();

    const QString serviceType = apiConfig.value(apiDefs::key::serviceType).toString();
    const QString serviceProtocol = apiConfig.value(QLatin1String("service_protocol")).toString();
    const QString userCountryCode = apiConfig.value(QLatin1String("user_country_code")).toString();

    const QString apiKey = authData.value(apiDefs::key::apiKey).toString();

    QString vpnKeyStr = "{";
    vpnKeyStr += "\"" + QString(apiDefs::key::name) + "\": \"" + name + "\", ";
    vpnKeyStr += "\"" + QString(apiDefs::key::description) + "\": \"" + description + "\", ";
    vpnKeyStr += "\"" + QString(apiDefs::key::configVersion) + "\": " + QString::number(static_cast<int>(configVersion)) + ", ";

    vpnKeyStr += "\"" + QString(apiDefs::key::apiConfig) + "\": {";
    vpnKeyStr += "\"" + QString(apiDefs::key::serviceType) + "\": \"" + serviceType + "\", ";
    vpnKeyStr += "\"service_protocol\": \"" + serviceProtocol + "\", ";
    vpnKeyStr += "\"user_country_code\": \"" + userCountryCode + "\"";
    vpnKeyStr += "}, ";

    vpnKeyStr += "\"auth_data\": {";
    vpnKeyStr += "\"" + QString(apiDefs::key::apiKey) + "\": \"" + apiKey + "\"";
    vpnKeyStr += "}";

    vpnKeyStr += "}";

    QByteArray vpnKeyCompressed = escapeUnicode(vpnKeyStr).toUtf8();
    vpnKeyCompressed = qCompress(vpnKeyCompressed, 6);
    vpnKeyCompressed = vpnKeyCompressed.mid(4);

    QByteArray signedData = AMNEZIA_CONFIG_SIGNATURE + vpnKeyCompressed;
    vpnKeyText = QString("vpn://%1").arg(QString(signedData.toBase64(QByteArray::Base64UrlEncoding)));

    return vpnKeyText;
}

QJsonObject apiUtils::translateLegacyHysteria2Outbound(const QJsonObject &outbound)
{
    if (outbound.value(QStringLiteral("protocol")).toString() != QStringLiteral("hysteria2")) {
        return outbound;
    }

    const QJsonArray servers = outbound.value(QStringLiteral("settings")).toObject()
                                       .value(QStringLiteral("servers")).toArray();
    const QJsonObject server = servers.isEmpty() ? QJsonObject() : servers.at(0).toObject();

    QJsonObject streamSettings = outbound.value(QStringLiteral("streamSettings")).toObject();
    QJsonObject tlsSettings = streamSettings.value(QStringLiteral("tlsSettings")).toObject();
    // hy2 works over HTTP/3 only, while backends may send a generic HTTPS ALPN
    tlsSettings[QStringLiteral("alpn")] = QJsonArray { QStringLiteral("h3") };

    QJsonObject hysteriaSettings;
    hysteriaSettings[QStringLiteral("version")] = 2;
    hysteriaSettings[QStringLiteral("auth")] = server.value(QStringLiteral("password")).toString();

    // hysteria2 obfs (salamander). The config carries it in hysteria2's own
    // nested shape (`obfs: {type: salamander, salamander: {password}}`); the core
    // does not know that block — it applies obfuscation as a UDP final mask.
    // Dropping it here is what would make an obfs-only pool dial plain QUIC and
    // get nothing back, so it is translated instead of ignored.
    const QJsonObject obfs = outbound.value(QStringLiteral("settings")).toObject()
                                     .value(QStringLiteral("obfs")).toObject();
    const QString obfsType = obfs.value(QStringLiteral("type")).toString().trimmed();
    if (!obfsType.isEmpty()) {
        const QString password =
                obfs.value(obfsType).toObject().value(QStringLiteral("password")).toString();
        if (!password.isEmpty()) {
            if (password.size() < 4) {
                // hysteria2 refuses a PSK shorter than 4 bytes; pass it through
                // anyway would only fail at handshake with a misleading error.
                qWarning() << "[H2] obfs password is shorter than 4 bytes, dropping obfs";
            } else {
                QJsonObject mask;
                mask[QStringLiteral("type")] = obfsType;
                mask[QStringLiteral("settings")] =
                        QJsonObject { { QStringLiteral("password"), password } };
                QJsonObject finalMask = streamSettings.value(QStringLiteral("finalmask")).toObject();
                QJsonArray udpMasks = finalMask.value(QStringLiteral("udp")).toArray();
                udpMasks.append(mask);
                finalMask[QStringLiteral("udp")] = udpMasks;
                streamSettings[QStringLiteral("finalmask")] = finalMask;
            }
        }
    }

    streamSettings[QStringLiteral("network")] = QStringLiteral("hysteria");
    streamSettings[QStringLiteral("tlsSettings")] = tlsSettings;
    streamSettings[QStringLiteral("hysteriaSettings")] = hysteriaSettings;
    // QUIC keepalive. The hysteria transport of xray leaves KeepAlivePeriod
    // unset (transport/internet/hysteria/dialer.go keeps the 10s default
    // commented out), and quic-go then falls back to MaxIdleTimeout = 30s: an
    // idle connection is closed by the SERVER ("accepting stream failed:
    // timeout: no recent network activity") and the app has to redial. On a
    // phone that reads as "connects, then drops every minute while I read
    // Telegram". The official hysteria client pings every 10s, which is why it
    // never shows this; we pin the same shape here. Both values are validated
    // by xray (keepAlivePeriod 2..60, maxIdleTimeout 4..120).
    QJsonObject quicParams;
    quicParams[QStringLiteral("keepAlivePeriod")] = 10;
    quicParams[QStringLiteral("maxIdleTimeout")] = 60;
    QJsonObject finalMask = streamSettings.value(QStringLiteral("finalmask")).toObject();
    finalMask[QStringLiteral("quicParams")] = quicParams;
    streamSettings[QStringLiteral("finalmask")] = finalMask;

    QJsonObject settings;
    settings[QStringLiteral("version")] = 2;
    settings[QStringLiteral("address")] = server.value(QStringLiteral("address")).toString();
    settings[QStringLiteral("port")] = server.value(QStringLiteral("port")).toInt();

    QJsonObject translated = outbound;
    translated[QStringLiteral("protocol")] = QStringLiteral("hysteria");
    translated[QStringLiteral("settings")] = settings;
    translated[QStringLiteral("streamSettings")] = streamSettings;
    return translated;
}

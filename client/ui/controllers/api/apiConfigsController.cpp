#include "core/api/apiServiceTypes.h"
#include "apiConfigsController.h"

#include <algorithm>
#include <vector>

#include "dopamine_application.h"
#include "configurators/wireguard_configurator.h"
#include "containers/containers_defs.h"
#include "core/api/apiDefs.h"
#include "core/api/apiFallback.h"
#include "core/api/apiUtils.h"
#include "core/controllers/gatewayController.h"
#include "core/qrCodeUtils.h"
#include "protocols/protocols_defs.h"
#include "ui/controllers/systemController.h"
#include "ui/models/node_endpoints.h"
#include "version.h"
#include <QClipboard>
#include <QDateTime>
#include <QDebug>
#include <QHash>
#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

#include "platforms/ios/ios_controller.h"

#include <zlib.h>

namespace
{
    static QByteArray gzipDecompress(const QByteArray &data)
    {
        if (data.size() < 10)
            return {};

        constexpr int CHUNK = 16384;
        z_stream strm = {};
        strm.zalloc = Z_NULL;
        strm.zfree = Z_NULL;
        strm.opaque = Z_NULL;
        strm.avail_in = static_cast<uInt>(data.size());
        strm.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(data.data()));

        // 15 (max window bits) + 16 (enable gzip decoding)
        int ret = inflateInit2(&strm, 15 + 16);
        if (ret != Z_OK)
            return {};

        QByteArray out;
        char outBuffer[CHUNK];
        do {
            strm.avail_out = CHUNK;
            strm.next_out = reinterpret_cast<Bytef *>(outBuffer);
            ret = inflate(&strm, Z_NO_FLUSH);
            if (ret == Z_NEED_DICT || ret == Z_DATA_ERROR || ret == Z_MEM_ERROR) {
                inflateEnd(&strm);
                return {};
            }
            out.append(outBuffer, CHUNK - strm.avail_out);
        } while (ret != Z_STREAM_END);

        inflateEnd(&strm);
        return out;
    }

    // Extracts the client's own address inside the tunnel ("Tunnel IP") from a
    // protocol config object. The address lives in different places depending on
    // how the config was produced: inside the last_config JSON for gateway
    // payloads, on the protocol object for rewritten/imported configs, or only in
    // the wg-quick INI ("Address = …") for very old ones.
    static QString clientIpFromProtocolConfig(const QJsonObject &protocolConfig)
    {
        if (protocolConfig.isEmpty()) {
            return {};
        }

        const QJsonObject lastConfig =
                QJsonDocument::fromJson(protocolConfig.value(config_key::last_config).toString().toUtf8()).object();

        QString clientIp = lastConfig.value(config_key::client_ip).toString();
        if (!clientIp.isEmpty()) {
            return clientIp;
        }
        clientIp = protocolConfig.value(config_key::client_ip).toString();
        if (!clientIp.isEmpty()) {
            return clientIp;
        }

        QString ini = lastConfig.value(config_key::config).toString();
        if (ini.isEmpty()) {
            ini = protocolConfig.value(config_key::config).toString();
        }
        for (const auto &line : ini.split(QLatin1Char('\n'))) {
            const QString trimmed = line.trimmed();
            if (trimmed.startsWith(QLatin1String("Address"))) {
                const auto parts = trimmed.split(QLatin1String(" = "));
                if (parts.size() >= 2) {
                    return parts.at(1).trimmed();
                }
            }
        }

        return {};
    }

    // Collects the protocol config objects (awg / wireguard / vless / …) held by a
    // server's containers. The protocol object is keyed differently depending on
    // where the config came from: the short alias ("awg", "wireguard") for configs
    // rewritten on import, or the full container name ("amnezia-awg",
    // "amnezia-wireguard") straight from the gateway payload; a server may also
    // hold several containers, and the CDN/flat form keeps the config directly on
    // the container. Walk all of them instead of trusting containers[0] + alias.
    static QList<QJsonObject> protocolConfigCandidates(const QJsonArray &containers)
    {
        QList<QJsonObject> candidates;
        for (const auto &containerValue : containers) {
            const QJsonObject containerObj = containerValue.toObject();
            if (containerObj.isEmpty()) {
                continue;
            }
            for (auto it = containerObj.constBegin(); it != containerObj.constEnd(); ++it) {
                const QJsonObject nested = it.value().toObject();
                if (!nested.isEmpty() && (nested.contains(config_key::last_config) || nested.contains(config_key::config))) {
                    candidates.append(nested);
                }
            }
            candidates.append(containerObj);
        }
        return candidates;
    }

    namespace configKey
    {
        constexpr char awg[] = "awg";
        constexpr char vless[] = "vless";
        constexpr char wireguard[] = "wireguard";

        constexpr char apiEndpoint[] = "api_endpoint";
        constexpr char accessToken[] = "api_key";
        constexpr char publicKey[] = "public_key";
        constexpr char protocol[] = "protocol";

        constexpr char uuid[] = "installation_uuid";
        constexpr char osVersion[] = "os_version";
        constexpr char appVersion[] = "app_version";

        constexpr char userCountryCode[] = "user_country_code";
        constexpr char serverCountryCode[] = "server_country_code";
        constexpr char countryCode[] = "country_code";
        constexpr char services[] = "services";
        constexpr char availableCountries[] = "available_countries";
        constexpr char serviceType[] = "service_type";
        constexpr char serviceInfo[] = "service_info";
        constexpr char serviceProtocol[] = "service_protocol";

        constexpr char productId[] = "product_id";

        constexpr char apiPayload[] = "api_payload";
        constexpr char keyPayload[] = "key_payload";

        constexpr char apiConfig[] = "api_config";
        constexpr char authData[] = "auth_data";

        constexpr char config[] = "config";

        constexpr char subscription[] = "subscription";
        constexpr char endDate[] = "end_date";

        constexpr char isConnectEvent[] = "is_connect_event";
    }


    struct SubscriptionProductInfo
    {
        QString productId;
        int months;
    };

    const QList<SubscriptionProductInfo> subscriptionProducts = { { QStringLiteral("frkn_premium_1_month"), 1 },
                                                                  { QStringLiteral("frkn_premium_3_month"), 3 },
                                                                  { QStringLiteral("frkn_premium_6_month"), 6 },
                                                                  { QStringLiteral("frkn_premium_12_month"), 12 } };

    const int defaultSubscriptionPlanIndex = 2; // frkn_premium_6_month

    struct GatewayRequestData
    {
        QString osVersion;
        QString appVersion;
        QString appLanguage;

        QString installationUuid;

        QString userCountryCode;
        QString serverCountryCode;
        QString serviceType;
        QString serviceProtocol;

        QJsonObject authData;

        QJsonObject toJsonObject() const
        {
            QJsonObject obj;
            if (!osVersion.isEmpty()) {
                obj[configKey::osVersion] = osVersion;
            }
            if (!appVersion.isEmpty()) {
                obj[configKey::appVersion] = appVersion;
            }
            if (!appLanguage.isEmpty()) {
                obj[apiDefs::key::appLanguage] = appLanguage;
            }
            if (!installationUuid.isEmpty()) {
                obj[configKey::uuid] = installationUuid;
            }
            if (!userCountryCode.isEmpty()) {
                obj[configKey::userCountryCode] = userCountryCode;
            }
            if (!serverCountryCode.isEmpty()) {
                obj[configKey::serverCountryCode] = serverCountryCode;
            }
            if (!serviceType.isEmpty()) {
                obj[configKey::serviceType] = serviceType;
            }
            if (!serviceProtocol.isEmpty()) {
                obj[configKey::serviceProtocol] = serviceProtocol;
            }
            obj[configKey::authData] = authData;
            return obj;
        }
    };

    ProtocolData generateProtocolData(const QString &protocol)
    {
        // callers may pass raw backend tags (e.g. AmneziaWgMobile) — normalize for logic
        const QString p = canonicalServiceProtocol(protocol);
        ProtocolData protocolData;
        if (p == configKey::awg || p == configKey::wireguard) {
            auto connData = WireguardConfigurator::genClientKeys();
            protocolData.wireGuardClientPubKey = connData.clientPubKey;
            protocolData.wireGuardClientPrivKey = connData.clientPrivKey;
        } else if (p == configKey::vless) {
            protocolData.xrayUuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
        }

        return protocolData;
    }

    void appendProtocolDataToApiPayload(const QString &protocol, const ProtocolData &protocolData, QJsonObject &apiPayload)
    {
        const QString p = canonicalServiceProtocol(protocol);
        if (p == configKey::awg || p == configKey::wireguard) {
            apiPayload[configKey::publicKey] = protocolData.wireGuardClientPubKey;
        } else if (p == configKey::vless) {
            apiPayload[configKey::publicKey] = protocolData.xrayUuid;
        }
    }

    ErrorCode fillServerConfig(const QString &protocol, const ProtocolData &apiPayloadData, const QByteArray &apiResponseBody,
                               QJsonObject &serverConfig)
    {
        // callers may pass raw backend tags (e.g. AmneziaWgMobile) — normalize for logic
        const QString canonicalProtocol = canonicalServiceProtocol(protocol);
        QString data = QJsonDocument::fromJson(apiResponseBody).object().value(config_key::config).toString();

        data.replace("vpn://", "");

        // The backend may return standard base64 (with +/=) or URL-safe base64 (with -_ and no padding).
        QByteArray ba = QByteArray::fromBase64(data.toUtf8());
        if (ba.isEmpty() || (!ba.startsWith('{') && ba.left(2) != QByteArray("\x1f\x8b", 2))) {
            ba = QByteArray::fromBase64(data.toUtf8(), QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
        }

        if (ba.isEmpty()) {
            qDebug() << "empty vpn key";
            return ErrorCode::ApiConfigEmptyError;
        }

        // The payload may be plain JSON, zlib-compressed (qUncompress) or gzip-compressed.
        QByteArray ba_uncompressed = qUncompress(ba);
        if (ba_uncompressed.isEmpty()) {
            ba_uncompressed = gzipDecompress(ba);
        }
        if (!ba_uncompressed.isEmpty()) {
            ba = ba_uncompressed;
        }

        QString configStr = ba;
        if (canonicalProtocol == configKey::awg) {
            // The server may either return a placeholder (client generates the key) or a real
            // client private key in last_config. Prefer the server-provided key when present,
            // otherwise fall back to the locally generated key we already sent in the request.
            QString effectiveClientPrivKey = apiPayloadData.wireGuardClientPrivKey;
            {
                const auto previewServerConfig = QJsonDocument::fromJson(configStr.toUtf8()).object();
                const auto previewContainers = previewServerConfig.value(config_key::containers).toArray();
                if (!previewContainers.isEmpty()) {
                    const auto previewContainerObject = previewContainers.at(0).toObject();
                    const auto previewContainerType =
                            ContainerProps::containerFromString(previewContainerObject.value(config_key::container).toString());
                    const QString previewContainerName = ContainerProps::containerTypeToString(previewContainerType);
                    const auto previewServerProtocolConfig = previewContainerObject.value(previewContainerName).toObject();
                    const auto previewClientProtocolConfig = QJsonDocument::fromJson(
                            previewServerProtocolConfig.value(config_key::last_config).toString().toUtf8()).object();
                    const QString previewPrivKey = previewClientProtocolConfig.value(config_key::client_priv_key).toString();
                    if (!previewPrivKey.isEmpty() && previewPrivKey != "$WIREGUARD_CLIENT_PRIVATE_KEY") {
                        effectiveClientPrivKey = previewPrivKey;
                        qDebug() << "[API IMPORT] using server-provided AWG private key";
                    }
                }
            }

            configStr.replace("$WIREGUARD_CLIENT_PRIVATE_KEY", effectiveClientPrivKey);
            auto newServerConfig = QJsonDocument::fromJson(configStr.toUtf8()).object();
            auto containers = newServerConfig.value(config_key::containers).toArray();
            if (containers.isEmpty()) {
                qDebug() << "missing containers field";
                return ErrorCode::ApiConfigEmptyError;
            }
            auto containerObject = containers.at(0).toObject();
            auto containerType = ContainerProps::containerFromString(containerObject.value(config_key::container).toString());
            // Use the exact container key from the API payload (e.g. "amnezia-awg"), not the
            // display alias returned by containerTypeToString (which is "awg" for AWG).
            QString containerName = containerObject.value(config_key::container).toString();
            auto serverProtocolConfig = containerObject.value(containerName).toObject();
            auto clientProtocolConfig =
                    QJsonDocument::fromJson(serverProtocolConfig.value(config_key::last_config).toString().toUtf8()).object();

            // Persist the actual private key inside last_config as well, so reconnects can reuse it.
            // The server returns client_private_key as a placeholder or omits it, but the public key
            // it stores is the one we sent in the API request. If we regenerate keys on every connect
            // the server peer changes and traffic stops flowing.
            const QString apiClientPrivKey = clientProtocolConfig.value(config_key::client_priv_key).toString();
            if (apiClientPrivKey == "$WIREGUARD_CLIENT_PRIVATE_KEY" || apiClientPrivKey.isEmpty()) {
                clientProtocolConfig[config_key::client_priv_key] = effectiveClientPrivKey;
                // Always derive the public key from the private key we persist. The payload public
                // key should already match, but if it ever drifts the server would store a key
                // that does not match the private key used for handshakes.
                clientProtocolConfig[config_key::client_pub_key] =
                        WireguardConfigurator::genPublicKeyFromPrivate(effectiveClientPrivKey);
                serverProtocolConfig[config_key::last_config] =
                        QString(QJsonDocument(clientProtocolConfig).toJson(QJsonDocument::Compact));
                qDebug() << "[API IMPORT] persisted AWG client key in last_config";
            }

            // Sync the core keys from last_config into the protocol config object so that
            // both JSON and INI consumers see the same values (especially client_priv_key).
            serverProtocolConfig[config_key::client_priv_key] = clientProtocolConfig.value(config_key::client_priv_key);
            serverProtocolConfig[config_key::client_pub_key] = clientProtocolConfig.value(config_key::client_pub_key);
            serverProtocolConfig[config_key::server_pub_key] = clientProtocolConfig.value(config_key::server_pub_key);
            serverProtocolConfig[config_key::psk_key] = clientProtocolConfig.value(config_key::psk_key);
            serverProtocolConfig[config_key::client_ip] = clientProtocolConfig.value(config_key::client_ip);
            serverProtocolConfig[config_key::mtu] = clientProtocolConfig.value(config_key::mtu);
            serverProtocolConfig[config_key::port] = clientProtocolConfig.value(config_key::port);
            serverProtocolConfig[config_key::hostName] = clientProtocolConfig.value(config_key::hostName);
            serverProtocolConfig[config_key::persistent_keep_alive] =
                    clientProtocolConfig.value(config_key::persistent_keep_alive).toString("25");

            // TODO looks like this block can be removed after v1 configs EOL

            serverProtocolConfig[config_key::junkPacketCount] = clientProtocolConfig.value(config_key::junkPacketCount);
            serverProtocolConfig[config_key::junkPacketMinSize] = clientProtocolConfig.value(config_key::junkPacketMinSize);
            serverProtocolConfig[config_key::junkPacketMaxSize] = clientProtocolConfig.value(config_key::junkPacketMaxSize);
            serverProtocolConfig[config_key::initPacketJunkSize] = clientProtocolConfig.value(config_key::initPacketJunkSize);
            serverProtocolConfig[config_key::responsePacketJunkSize] = clientProtocolConfig.value(config_key::responsePacketJunkSize);
            serverProtocolConfig[config_key::initPacketMagicHeader] = clientProtocolConfig.value(config_key::initPacketMagicHeader);
            serverProtocolConfig[config_key::responsePacketMagicHeader] = clientProtocolConfig.value(config_key::responsePacketMagicHeader);
            serverProtocolConfig[config_key::underloadPacketMagicHeader] = clientProtocolConfig.value(config_key::underloadPacketMagicHeader);
            serverProtocolConfig[config_key::transportPacketMagicHeader] = clientProtocolConfig.value(config_key::transportPacketMagicHeader);

            serverProtocolConfig[config_key::cookieReplyPacketJunkSize] = clientProtocolConfig.value(config_key::cookieReplyPacketJunkSize);
            serverProtocolConfig[config_key::transportPacketJunkSize] = clientProtocolConfig.value(config_key::transportPacketJunkSize);
            serverProtocolConfig[config_key::specialJunk1] = clientProtocolConfig.value(config_key::specialJunk1);
            serverProtocolConfig[config_key::specialJunk2] = clientProtocolConfig.value(config_key::specialJunk2);
            serverProtocolConfig[config_key::specialJunk3] = clientProtocolConfig.value(config_key::specialJunk3);
            serverProtocolConfig[config_key::specialJunk4] = clientProtocolConfig.value(config_key::specialJunk4);
            serverProtocolConfig[config_key::specialJunk5] = clientProtocolConfig.value(config_key::specialJunk5);

            // Ensure a wg-quick/AWG INI is always present in config.config. The iOS extension and the
            // settings screen treat this INI as the single source of truth. If the API payload already
            // contains a valid INI we keep it; otherwise synthesise one from the JSON last_config.
            {
                QString iniConfig = serverProtocolConfig.value(config_key::config).toString();
                const QRegularExpression privateKeyRe("PrivateKey\\s*=\\s*(\\S+)");
                const auto privateKeyMatch = privateKeyRe.match(iniConfig);
                const bool hasValidPrivateKey = privateKeyMatch.hasMatch()
                                                && !privateKeyMatch.captured(1).startsWith("$");
                if (!iniConfig.contains("[Interface]") || !hasValidPrivateKey) {
                    const QString hostName = newServerConfig.value(config_key::hostName).toString();
                    const QString port = clientProtocolConfig.value(config_key::port).toString(protocols::awg::defaultPort);
                    const QString dns1 = newServerConfig.value(config_key::dns1).toString();

                    QStringList lines;
                    lines << "[Interface]";
                    lines << QString("PrivateKey = %1").arg(clientProtocolConfig.value(config_key::client_priv_key).toString());
                    lines << QString("Address = %1").arg(clientProtocolConfig.value(config_key::client_ip).toString());
                    lines << QString("MTU = %1").arg(clientProtocolConfig.value(config_key::mtu).toString(protocols::awg::defaultMtu));
                    if (!dns1.isEmpty()) {
                        lines << QString("DNS = %1").arg(dns1);
                    }
                    lines << QString("Jc = %1").arg(clientProtocolConfig.value(config_key::junkPacketCount).toString());
                    lines << QString("Jmin = %1").arg(clientProtocolConfig.value(config_key::junkPacketMinSize).toString());
                    lines << QString("Jmax = %1").arg(clientProtocolConfig.value(config_key::junkPacketMaxSize).toString());
                    lines << QString("S1 = %1").arg(clientProtocolConfig.value(config_key::initPacketJunkSize).toString());
                    lines << QString("S2 = %1").arg(clientProtocolConfig.value(config_key::responsePacketJunkSize).toString());
                    lines << QString("S3 = %1").arg(clientProtocolConfig.value(config_key::cookieReplyPacketJunkSize).toString());
                    lines << QString("S4 = %1").arg(clientProtocolConfig.value(config_key::transportPacketJunkSize).toString());
                    lines << QString("H1 = %1").arg(clientProtocolConfig.value(config_key::initPacketMagicHeader).toString());
                    lines << QString("H2 = %1").arg(clientProtocolConfig.value(config_key::responsePacketMagicHeader).toString());
                    lines << QString("H3 = %1").arg(clientProtocolConfig.value(config_key::underloadPacketMagicHeader).toString());
                    lines << QString("H4 = %1").arg(clientProtocolConfig.value(config_key::transportPacketMagicHeader).toString());
                    lines << QString("I1 = %1").arg(clientProtocolConfig.value(config_key::specialJunk1).toString());
                    lines << QString("I2 = %1").arg(clientProtocolConfig.value(config_key::specialJunk2).toString());
                    lines << QString("I3 = %1").arg(clientProtocolConfig.value(config_key::specialJunk3).toString());
                    lines << QString("I4 = %1").arg(clientProtocolConfig.value(config_key::specialJunk4).toString());
                    lines << QString("I5 = %1").arg(clientProtocolConfig.value(config_key::specialJunk5).toString());
                    // AWG 3.0 device-level keys: emit only when present
                    for (const auto &key : { config_key::headerProtectionKey, config_key::contentPaddingAddition,
                                             config_key::rekeyAfterTime, config_key::rekeyTimeout,
                                             config_key::rejectAfterTime, config_key::keepaliveTimeout,
                                             config_key::maxHandshakeAttempts }) {
                        const QString value = clientProtocolConfig.value(key).toString();
                        if (!value.isEmpty()) {
                            lines << QString("%1 = %2").arg(key, value);
                        }
                    }
                    lines << "";
                    lines << "[Peer]";
                    lines << QString("PublicKey = %1").arg(clientProtocolConfig.value(config_key::server_pub_key).toString());
                    const QString psk = clientProtocolConfig.value(config_key::psk_key).toString();
                    if (!psk.isEmpty()) {
                        lines << QString("PresharedKey = %1").arg(psk);
                    }
                    lines << QString("Endpoint = %1:%2").arg(hostName, port);
                    // IPv4-only full tunnel: our nodes do not provide IPv6, and
                    // advertising ::/0 blackholes IPv6-preferred apps (YouTube)
                    // on Android — the OS routes 2000::/3 into a v4-only tunnel
                    lines << "AllowedIPs = 0.0.0.0/0";
                    lines << QString("PersistentKeepalive = %1")
                                        .arg(clientProtocolConfig.value(config_key::persistent_keep_alive).toString("25"));

                    serverProtocolConfig[config_key::config] = lines.join("\n");
                    qDebug().noquote() << "[API IMPORT] generated AWG INI config:\n" << serverProtocolConfig.value(config_key::config).toString();
                }

                // Persist the INI inside last_config as well. The VPN configuration builder on iOS
                // reads containerConfig["awg"]["last_config"], parses it as JSON, and then uses the
                // "config" field as the wg-quick/AWG INI source of truth.
                clientProtocolConfig[config_key::config] = serverProtocolConfig.value(config_key::config).toString();
                serverProtocolConfig[config_key::last_config] =
                        QString(QJsonDocument(clientProtocolConfig).toJson(QJsonDocument::Compact));
            }

            //

            containerObject[containerName] = serverProtocolConfig;
            // The iOS connection path looks up the AWG protocol data by the short key "awg",
            // while API configs store the full config under the container key "amnezia-awg".
            // Keep both keys in sync so the VPN configuration builder finds a complete config.
            if (containerType == DockerContainer::Awg || containerType == DockerContainer::Awg2) {
                containerObject[configKey::awg] = serverProtocolConfig;
            }
            containers.replace(0, containerObject);
            newServerConfig[config_key::containers] = containers;
            configStr = QString(QJsonDocument(newServerConfig).toJson());
        }

        QJsonObject newServerConfig = QJsonDocument::fromJson(configStr.toUtf8()).object();
        serverConfig[config_key::dns1] = newServerConfig.value(config_key::dns1);
        serverConfig[config_key::dns2] = newServerConfig.value(config_key::dns2);
        serverConfig[config_key::containers] = newServerConfig.value(config_key::containers);
        serverConfig[config_key::hostName] = newServerConfig.value(config_key::hostName);

        // multi-IP nodes: the response may carry node_ips next to the config blob
        // (top-level, also on share-token fetches) — persist it so connect time can
        // pick a random entry address and fail over between them. Absent = single
        // address, and a previously stored list must not linger
        const QJsonObject apiResponse = QJsonDocument::fromJson(apiResponseBody).object();
        const QJsonArray nodeIps = apiResponse.value(QStringLiteral("node_ips")).toArray();
        if (!nodeIps.isEmpty()) {
            serverConfig[QStringLiteral("node_ips")] = nodeIps;
        } else {
            serverConfig.remove(QStringLiteral("node_ips"));
        }
        // The ONE endpoint shape: a new api sends `endpoints[]` next to (or
        // instead of) the legacy fields. It is stored verbatim and
        // ServersModel::addServer/editServer derives node_ips/node_ports/
        // node_weights from it, so the address picker behaves identically for
        // both sources. Absent = old api, and a stored list must not linger.
        const QJsonArray endpoints = apiResponse.value(QStringLiteral("endpoints")).toArray();
        if (!endpoints.isEmpty()) {
            serverConfig[QStringLiteral("endpoints")] = endpoints;
        } else {
            serverConfig.remove(QStringLiteral("endpoints"));
        }

        if (newServerConfig.value(config_key::configVersion).toInt() == apiDefs::ConfigSource::AmneziaGateway) {
            serverConfig[config_key::configVersion] = newServerConfig.value(config_key::configVersion);
            // Never overwrite the user-visible name/description from the API response.
            // The API config payload contains generic names like "FRKN VLESS"; we keep
            // the names generated during import/reload (reelsoprovod <country> <protocol>).
            if (!serverConfig.contains(config_key::name)) {
                serverConfig[config_key::name] = newServerConfig.value(config_key::name);
            }
            if (!serverConfig.contains(config_key::description)) {
                serverConfig[config_key::description] = newServerConfig.value(config_key::description);
            }
        } else if (!serverConfig.contains(config_key::configVersion)) {
            serverConfig[config_key::configVersion] = apiDefs::ConfigSource::AmneziaGateway;
        }

        auto defaultContainer = newServerConfig.value(config_key::defaultContainer).toString();
        serverConfig[config_key::defaultContainer] = defaultContainer;

        qDebug().noquote() << "[API CONFIG] defaultContainer:" << defaultContainer;
        qDebug().noquote() << "[API CONFIG] containers:" << QJsonDocument(newServerConfig.value(config_key::containers).toArray()).toJson(QJsonDocument::Compact);

        QVariantMap map = serverConfig.value(configKey::apiConfig).toObject().toVariantMap();
        map.insert(newServerConfig.value(configKey::apiConfig).toObject().toVariantMap());
        auto apiConfig = QJsonObject::fromVariantMap(map);

        // Preserve auth_data passed in the outer serverConfig (subscription / import flows)
        // because the decrypted vpn key does not contain it.
        if (serverConfig.contains(configKey::authData)) {
            apiConfig.insert(configKey::authData, serverConfig.value(configKey::authData));
        }

        if (newServerConfig.value(config_key::configVersion).toInt() == apiDefs::ConfigSource::AmneziaGateway) {
            apiConfig.insert(apiDefs::key::supportedProtocols,
                             QJsonDocument::fromJson(apiResponseBody).object().value(apiDefs::key::supportedProtocols).toArray());

            apiConfig.insert(apiDefs::key::serviceInfo,
                             QJsonDocument::fromJson(apiResponseBody).object().value(apiDefs::key::serviceInfo).toObject());
        }

        serverConfig[configKey::apiConfig] = apiConfig;

        return ErrorCode::NoError;
    }

    // Best-effort protocol detection for share imports, where the client does not know
    // the protocol up front: decode the config container (same steps as fillServerConfig)
    // and map its default container to a service protocol tag.
    QString detectProtocolFromApiResponse(const QByteArray &apiResponseBody)
    {
        QString data = QJsonDocument::fromJson(apiResponseBody).object().value(config_key::config).toString();

        data.replace("vpn://", "");

        QByteArray ba = QByteArray::fromBase64(data.toUtf8());
        if (ba.isEmpty() || (!ba.startsWith('{') && ba.left(2) != QByteArray("\x1f\x8b", 2))) {
            ba = QByteArray::fromBase64(data.toUtf8(), QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
        }

        QByteArray baUncompressed = qUncompress(ba);
        if (baUncompressed.isEmpty()) {
            baUncompressed = gzipDecompress(ba);
        }
        if (!baUncompressed.isEmpty()) {
            ba = baUncompressed;
        }

        const auto container = ContainerProps::containerFromString(
                QJsonDocument::fromJson(ba).object().value(config_key::defaultContainer).toString());
        switch (container) {
        case DockerContainer::Awg:
        case DockerContainer::Awg2: return QString(configKey::awg);
        case DockerContainer::WireGuard: return QString(configKey::wireguard);
        case DockerContainer::Xray:
        case DockerContainer::SSXray: return QString(configKey::vless);
        default: return QString();
        }
    }

    // A stored server belongs to an FRKN subscription only when it was imported
    // from the gateway and carries a connection id. Legacy self-hosted and Telegram
    // servers, share imports (shared flag / share_token) and broken records are
    // never treated as subscription-owned, so the multi-subscription refresh leaves
    // them untouched.
    bool isFrknSubscriptionServer(const QJsonObject &server)
    {
        const int configVersion = server.value(config_key::configVersion).toInt();
        if (configVersion != 0 && configVersion != apiDefs::ConfigSource::AmneziaGateway) {
            return false;
        }
        const QJsonObject apiConfig = server.value(configKey::apiConfig).toObject();
        if (apiConfig.value(QStringLiteral("connection_uuid")).toString().isEmpty()) {
            return false;
        }
        if (apiConfig.value(QStringLiteral("shared")).toBool()) {
            return false;
        }
        if (apiConfig.value(configKey::authData).toObject().contains(QStringLiteral("share_token"))) {
            return false;
        }
        if (server.value(configKey::authData).toObject().contains(QStringLiteral("share_token"))) {
            return false;
        }
        return true;
    }

    // Subscription id of a stored server (api_key first, legacy id as fallback).
    QString subscriptionIdForServer(const QJsonObject &server)
    {
        if (!isFrknSubscriptionServer(server)) {
            return QString();
        }
        QJsonObject authData = server.value(configKey::apiConfig).toObject().value(configKey::authData).toObject();
        if (authData.isEmpty()) {
            authData = server.value(configKey::authData).toObject();
        }
        QString id = authData.value(apiDefs::key::apiKey).toString();
        if (id.isEmpty()) {
            id = authData.value(apiDefs::key::id).toString();
        }
        return id;
    }

    // duplicate-label numbering + protocol sort of a fetched feed, pure (returns a
    // new array; the caller decides whether it becomes m_subscriptionConfigs)
    QJsonArray applyDisplayIndexAndSort(const QJsonArray &configs)
    {
        QMap<QString, int> labelCounts;
        for (const auto &config : configs) {
            const QJsonObject displayInfo = config.toObject().value("displayInfo").toObject();
            const QString key = displayInfo.value("connectionLabel").toString() + "|" + displayInfo.value("countryCode").toString()
                    + "|" + displayInfo.value("protocol").toString();
            labelCounts[key]++;
        }

        QJsonArray indexedConfigs;
        QMap<QString, int> labelCurrent;
        for (const auto &config : configs) {
            QJsonObject configObject = config.toObject();
            QJsonObject displayInfo = configObject.value("displayInfo").toObject();
            const QString key = displayInfo.value("connectionLabel").toString() + "|" + displayInfo.value("countryCode").toString()
                    + "|" + displayInfo.value("protocol").toString();
            int displayIndex = 0;
            if (labelCounts[key] > 1) {
                labelCurrent[key]++;
                displayIndex = labelCurrent[key];
            }
            displayInfo["displayIndex"] = displayIndex;

            QString baseName = configObject.value(config_key::name).toString();
            if (displayIndex > 0) {
                baseName += QString(" #%1").arg(displayIndex);
            }
            configObject[config_key::name] = baseName;

            configObject.insert("displayInfo", displayInfo);
            indexedConfigs.append(configObject);
        }

        // Protocol priority for the subscription list: AmneziaWgMobile first (our
        // primary protocol), then AmneziaWG, hysteria2, VLESS, plain WireGuard last —
        // the same order the auto server selection uses. The API returns VLESS
        // services first, which made fresh imports and the fallback default server
        // land on VLESS. Stable sort keeps the relative order (and the duplicate
        // label numbering above) inside each protocol group.
        auto protocolRank = [](const QJsonValue &config) {
            const QString rawProtocol = config.toObject()
                                                .value(configKey::apiConfig)
                                                .toObject()
                                                .value(configKey::serviceProtocol)
                                                .toString();
            // The api serialises the wire tag ("awg-mobile"); older builds used
            // the camel-case one. Both are the mobile variant and rank first.
            if (rawProtocol.compare(QStringLiteral("AmneziaWgMobile"), Qt::CaseInsensitive) == 0
                || rawProtocol.compare(QStringLiteral("awg-mobile"), Qt::CaseInsensitive) == 0) {
                return 0;
            }
            const QString protocol = canonicalServiceProtocol(rawProtocol);
            if (protocol == configKey::awg) {
                return 1;
            }
            if (protocol == QLatin1String("hysteria2")) {
                return 2;
            }
            if (protocol == configKey::vless) {
                return 3;
            }
            if (protocol == configKey::wireguard) {
                return 4;
            }
            return 5;
        };
        std::vector<QJsonValue> sortedConfigs(indexedConfigs.begin(), indexedConfigs.end());
        std::stable_sort(sortedConfigs.begin(), sortedConfigs.end(),
                         [&protocolRank](const QJsonValue &a, const QJsonValue &b) { return protocolRank(a) < protocolRank(b); });

        QJsonArray result;
        for (const auto &config : sortedConfigs) {
            result.append(config);
        }
        return result;
    }
}

ApiConfigsController::ApiConfigsController(const QSharedPointer<ServersModel> &serversModel,
                                           const QSharedPointer<ApiServicesModel> &apiServicesModel,
                                           const std::shared_ptr<Settings> &settings, QObject *parent)
    : QObject(parent), m_serversModel(serversModel), m_apiServicesModel(apiServicesModel), m_settings(settings)
{
}

QString ApiConfigsController::getSubscriptionId() const
{
    return resolveSubscriptionId();
}

QString ApiConfigsController::resolveSubscriptionId() const
{
    if (!m_subscriptionId.isEmpty()) {
        return m_subscriptionId;
    }
    // recover the subscription id from an already imported gateway server
    for (int i = 0; i < m_serversModel->getServersCount(); ++i) {
        const QJsonObject serverConfig = m_serversModel->getServerConfig(i);
        const QJsonObject apiConfig = serverConfig.value(configKey::apiConfig).toObject();
        if (apiConfig.value("connection_uuid").toString().isEmpty()) {
            continue;
        }
        QString subscriptionId = apiConfig.value(configKey::authData).toObject().value(apiDefs::key::apiKey).toString();
        if (subscriptionId.isEmpty()) {
            subscriptionId = serverConfig.value(configKey::authData).toObject().value(apiDefs::key::apiKey).toString();
        }
        if (!subscriptionId.isEmpty()) {
            return subscriptionId;
        }
    }
    // A v2-only install has no v1 gateway row: the peers rows carry the
    // subscription in `peerSubscriptionId`. Without this fallback the startup
    // reload resolved no subscription, so the card refresh that hangs off it
    // never ran and a pool row written by an older build stayed stale.
    for (int i = 0; i < m_serversModel->getServersCount(); ++i) {
        const QString subscriptionId =
                m_serversModel->getServerConfig(i).value(QStringLiteral("peerSubscriptionId")).toString();
        if (!subscriptionId.isEmpty()) {
            return subscriptionId;
        }
    }
    return QString();
}

void ApiConfigsController::setSubscriptionId(const QString &subscriptionId)
{
    if (m_subscriptionId != subscriptionId) {
        m_subscriptionId = subscriptionId;
        emit subscriptionIdChanged();
    }
}

void ApiConfigsController::copySubscriptionIdToClipboard()
{
    auto clipboard = amnApp->getClipboard();
    clipboard->setText(resolveSubscriptionId());
}

void ApiConfigsController::fetchShortCode()
{
    if (!m_shortCode.isEmpty()) {
        m_shortCode.clear();
        emit shortCodeChanged();
    }

    const QString subscriptionId = resolveSubscriptionId();
    if (subscriptionId.isEmpty()) {
        return;
    }

    const QString shortPath = QStringLiteral("/short?subscription_id=") + subscriptionId;

    apiFallback::run(
        amnApp->networkManager(), shortPath,
        [](const QUrl &url) {
            QNetworkRequest request(url);
            request.setRawHeader("Accept", "application/json");
            request.setTransferTimeout(10000);
            return request;
        },
        [](QNetworkAccessManager *nam, const QNetworkRequest &request) { return nam->get(request); },
        [this](QNetworkReply *reply) {
        if (!reply) {
            qWarning() << "[FRKN] short code fetch failed: every mirror is down";
            return;
        }
        reply->deleteLater();

        if (reply->error() != QNetworkReply::NoError) {
            qWarning() << "[FRKN] short code fetch failed:" << reply->errorString();
            return;
        }

        const QJsonObject body = QJsonDocument::fromJson(reply->readAll()).object();
        QString code = body.value(QStringLiteral("code")).toString();
        if (code.isEmpty()) {
            code = body.value(QStringLiteral("short_code")).toString();
        }
        if (!code.isEmpty() && code != m_shortCode) {
            m_shortCode = code;
            emit shortCodeChanged();
        }
    });
}

void ApiConfigsController::copyShortCodeToClipboard()
{
    auto clipboard = amnApp->getClipboard();
    clipboard->setText(m_shortCode);
}

void ApiConfigsController::fetchReferralStatus()
{
    const QString subscriptionId = resolveSubscriptionId();
    if (subscriptionId.isEmpty()) {
        if (m_referralCode.isEmpty()) {
            m_referralReason = QStringLiteral("no_subscription");
            emit referralChanged();
        }
        return;
    }

    // The code is the last 12 chars of the id — the same rule the cabinet uses,
    // so a link copied in the app and one copied on the site are identical.
    // Deriving it locally keeps the screen usable with no network.
    const QString code = subscriptionId.right(12);
    // Referral links are opened in a browser: use the zone that survives the
    // frkn.org block (the page there is byte-identical to frkn.org/pay).
    const QString link = QStringLiteral("https://frkn.app/pay?ref=") + code;
    if (code != m_referralCode || link != m_referralLink) {
        m_referralCode = code;
        m_referralLink = link;
        // One QR for a short URL: the series helper exists for multi-frame vpn://
        // keys, which a 40-char link never needs.
        m_referralQrImage = qrCodeUtils::generateQrCodeImageSeries(link.toUtf8()).value(0);
        emit referralChanged();
    }

    m_referralLoading = true;
    emit referralChanged();

    const QString referralPath = QStringLiteral("/v1/referral/status?subscription_id=") + subscriptionId;

    apiFallback::run(
        amnApp->networkManager(), referralPath,
        [](const QUrl &url) {
            QNetworkRequest request(url);
            request.setRawHeader("Accept", "application/json");
            request.setTransferTimeout(10000);
            return request;
        },
        [](QNetworkAccessManager *nam, const QNetworkRequest &request) { return nam->get(request); },
        [this](QNetworkReply *reply) {
        if (!reply) {
            m_referralLoading = false;
            qWarning() << "[FRKN] referral status fetch failed: every mirror is down";
            emit referralChanged();
            return;
        }
        reply->deleteLater();
        m_referralLoading = false;

        if (reply->error() != QNetworkReply::NoError) {
            qWarning() << "[FRKN] referral status fetch failed:" << reply->errorString();
            emit referralChanged();
            return;
        }

        const QJsonObject body = QJsonDocument::fromJson(reply->readAll()).object();
        // The api wraps payloads in `response`; accept both shapes.
        const QJsonObject data = body.value(QStringLiteral("response")).toObject().isEmpty()
                ? body
                : body.value(QStringLiteral("response")).toObject();

        m_referralInvited = data.value(QStringLiteral("invited")).toInt();
        const qint64 grantedBytes = static_cast<qint64>(data.value(QStringLiteral("granted_bytes")).toDouble());
        m_referralGrantedGib = static_cast<int>(grantedBytes / (1024LL * 1024LL * 1024LL));
        // Absent field means the api could not judge: do not block the screen
        // on a guess, only on an explicit "no".
        m_referralEligible = data.value(QStringLiteral("eligible")).toBool(true);
        m_referralReason = data.value(QStringLiteral("reason")).toString();

        emit referralChanged();
    });
}

void ApiConfigsController::copyReferralLink()
{
    auto clipboard = amnApp->getClipboard();
    clipboard->setText(m_referralLink);
}

void ApiConfigsController::copyReferralCode()
{
    auto clipboard = amnApp->getClipboard();
    clipboard->setText(m_referralCode);
}

void ApiConfigsController::shareReferralLink()
{
    if (m_referralLink.isEmpty()) {
        return;
    }

    const QString message = tr("Join me on FRKN — we both get 5 GB of Super Duper: %1").arg(m_referralLink);

#if defined(Q_OS_IOS)
    // iOS has the system share sheet already wired (IosController::shareText).
    // It takes file URLs, so hand it a text file: the sheet then offers
    // WhatsApp/Telegram/Mail with our message prefilled.
    const QString tempPath = QDir::tempPath() + QStringLiteral("/frkn-invite.txt");
    QFile file(tempPath);
    if (file.open(QIODevice::WriteOnly)) {
        file.write(message.toUtf8());
        file.close();
        IosController::Instance()->shareText({ QUrl::fromLocalFile(tempPath).toString() });
        return;
    }
#endif

    // Android has no text-share bridge in this client and the desktop has no
    // share sheet at all: copy instead, which every platform does have.
    copyReferralLink();
    emit referralChanged();
}

void ApiConfigsController::refreshNodeLoad(const int serverIndex)
{
    if (m_nodeLoadInFlight || serverIndex < 0 || !m_serversModel) {
        return;
    }
    // Не чаще раза в минуту: коннект никогда не ждёт этот запрос.
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (m_nodeLoadAtMs != 0 && now - m_nodeLoadAtMs < kNodeLoadTtlMs) {
        return;
    }

    // A v2 peer row is not a v1 config: its auth_data carries the subscription
    // id and nothing else, so `/v1/nodes/load` answers `auth_data.id is required`
    // with a 400 that surfaced as `[LOAD] ... failed: 1100` on every connect.
    if (!m_serversModel->peerCardId(serverIndex).isEmpty()) {
        return;
    }

    const QJsonObject serverConfig = m_serversModel->getServerConfig(serverIndex);
    const QJsonObject apiConfig = serverConfig.value(configKey::apiConfig).toObject();
    QJsonObject authData = apiConfig.value(configKey::authData).toObject();
    if (authData.isEmpty()) {
        authData = serverConfig.value(configKey::authData).toObject();
    }
    if (authData.isEmpty()) {
        return;
    }
    if (!authData.contains(apiDefs::key::apiKey) && authData.contains(apiDefs::key::id)) {
        authData[apiDefs::key::apiKey] = authData.value(apiDefs::key::id);
    }

    // Every address of the pool, not just the row's own node: a v2 card is one
    // row with N entry addresses, and balancing needs all of them. `node_ips`
    // is resolved to its node server-side and echoed back as the key we asked
    // for, so the picker can look a load up by the address it is about to dial.
    QStringList poolIps = NodeEndpoints::ips(serverConfig);
    poolIps.removeDuplicates();
    while (poolIps.size() > 50) { // api caps a request at 50 keys
        poolIps.removeLast();
    }

    const QString nodeId = apiConfig.value(QStringLiteral("node_id")).toString();
    if (nodeId.isEmpty() && poolIps.isEmpty()) {
        return; // ни uuid, ни адресов — спрашивать нечего
    }

    QJsonObject payload;
    payload.insert(configKey::authData, authData);
    if (!nodeId.isEmpty()) {
        payload.insert(QStringLiteral("node_ids"), QJsonArray { nodeId });
    }
    if (!poolIps.isEmpty()) {
        QJsonArray ips;
        for (const QString &ip : poolIps) {
            ips.append(ip);
        }
        payload.insert(QStringLiteral("node_ips"), ips);
    }
    payload.insert(QStringLiteral("app_version"), QString(APP_VERSION));
    payload.insert(QStringLiteral("installation_uuid"), m_settings->getInstallationUuid(false));

    m_nodeLoadInFlight = true;
    executeRequestAsync(QStringLiteral("%1v1/nodes/load"), payload, false,
                        [this](ErrorCode errorCode, const QByteArray &responseBody) {
        m_nodeLoadInFlight = false;
        if (errorCode != ErrorCode::NoError) {
            qDebug() << "[LOAD] node load request failed:" << static_cast<int>(errorCode);
            return; // работаем по весам
        }
        const QJsonObject root = QJsonDocument::fromJson(responseBody).object();
        const QJsonObject load = root.value(QStringLiteral("load")).toObject();
        const QJsonObject peers = root.value(QStringLiteral("peers")).toObject();
        if (load.isEmpty() && peers.isEmpty()) {
            return;
        }
        m_nodeLoad.clear();
        for (auto it = load.constBegin(); it != load.constEnd(); ++it) {
            m_nodeLoad.insert(it.key(), qBound(0.0, it.value().toDouble(), 1.0));
        }
        m_nodePeers.clear();
        for (auto it = peers.constBegin(); it != peers.constEnd(); ++it) {
            m_nodePeers.insert(it.key(), qMax(0.0, it.value().toDouble()));
        }
        m_nodeLoadAtMs = QDateTime::currentMSecsSinceEpoch();
        qDebug().noquote() << "[LOAD] utilisation:" << QString::fromUtf8(
                QJsonDocument(load).toJson(QJsonDocument::Compact))
                           << "peers:" << QString::fromUtf8(
                QJsonDocument(peers).toJson(QJsonDocument::Compact));
    });
}

double ApiConfigsController::nodeLoadFor(const QString &key) const
{
    if (key.isEmpty() || m_nodeLoadAtMs == 0) {
        return -1.0;
    }
    if (QDateTime::currentMSecsSinceEpoch() - m_nodeLoadAtMs > kNodeLoadTtlMs) {
        return -1.0;
    }
    return m_nodeLoad.value(key, -1.0);
}

double ApiConfigsController::nodePeersFor(const QString &key) const
{
    if (key.isEmpty() || m_nodeLoadAtMs == 0) {
        return -1.0;
    }
    if (QDateTime::currentMSecsSinceEpoch() - m_nodeLoadAtMs > kNodeLoadTtlMs) {
        return -1.0;
    }
    return m_nodePeers.value(key, -1.0);
}

bool ApiConfigsController::isConfigValid()
{
    // The client lives on the v2 grant plane: a v2 card builds its tunnel
    // lazily (PeersImportController) and a manual import carries its own config,
    // so the only thing to check here is that a non-card row has a usable
    // config at all. There is no v1 gateway fetch to repair a missing one.
    const int serverIndex = m_serversModel->getDefaultServerIndex();
    const QJsonObject serverConfigObject = m_serversModel->getServerConfig(serverIndex);
    if (m_serversModel->serverHasUsableConfig(serverIndex)) {
        return true;
    }
    qDebug().noquote() << "[IS CONFIG VALID] no usable config on serverIndex:" << serverIndex
                       << "configVersion:" << serverConfigObject.value("config_version").toInt();
    emit errorOccurred(ErrorCode::ApiLocalConfigMissingError);
    return false;
}

QString ApiConfigsController::serverConfigJsonForIndex(const int serverIndex)
{
    auto serverConfig = m_serversModel->getServerConfig(serverIndex);
    return QString(QJsonDocument(serverConfig).toJson(QJsonDocument::Indented));
}

QString ApiConfigsController::serverConfigIniForIndex(const int serverIndex)
{
    auto serverConfig = m_serversModel->getServerConfig(serverIndex);
    auto containers = serverConfig.value(config_key::containers).toArray();
    if (containers.isEmpty()) {
        return "";
    }

    auto containerObj = containers.at(0).toObject();
    auto containerType = ContainerProps::containerFromString(containerObj.value(config_key::container).toString());
    // Use the exact container key from the config (e.g. "amnezia-awg"), not the
    // display alias from containerTypeToString ("awg") — the JSON is keyed by it.
    QString containerName = containerObj.value(config_key::container).toString();
    auto protocolConfig = containerObj.value(containerName).toObject();

    // For AWG/WireGuard the raw wg-quick INI is stored in the 'config' field.
    QString iniConfig = protocolConfig.value(config_key::config).toString();
    const QRegularExpression privateKeyRe("PrivateKey\\s*=\\s*(\\S+)");
    const auto privateKeyMatch = privateKeyRe.match(iniConfig);
    const bool hasValidPrivateKey = privateKeyMatch.hasMatch() && !privateKeyMatch.captured(1).startsWith("$");
    if (!iniConfig.isEmpty() && hasValidPrivateKey) {
        return iniConfig;
    }

    // Fallback: build an INI from the JSON last_config fields so the UI always has something to show.
    auto lastConfig = QJsonDocument::fromJson(protocolConfig.value(config_key::last_config).toString().toUtf8()).object();
    if (lastConfig.isEmpty()) {
        return "";
    }

    QStringList lines;
    lines << "[Interface]";
    lines << QString("PrivateKey = %1").arg(lastConfig.value(config_key::client_priv_key).toString());
    lines << QString("Address = %1").arg(lastConfig.value(config_key::client_ip).toString());
    lines << QString("MTU = %1").arg(lastConfig.value(config_key::mtu).toString());
    lines << QString("DNS = %1").arg(serverConfig.value(config_key::dns1).toString());

    if (containerType == DockerContainer::Awg || containerType == DockerContainer::Awg2) {
        lines << QString("Jc = %1").arg(lastConfig.value(config_key::junkPacketCount).toString());
        lines << QString("Jmin = %1").arg(lastConfig.value(config_key::junkPacketMinSize).toString());
        lines << QString("Jmax = %1").arg(lastConfig.value(config_key::junkPacketMaxSize).toString());
        lines << QString("S1 = %1").arg(lastConfig.value(config_key::initPacketJunkSize).toString());
        lines << QString("S2 = %1").arg(lastConfig.value(config_key::responsePacketJunkSize).toString());
        lines << QString("S3 = %1").arg(lastConfig.value(config_key::cookieReplyPacketJunkSize).toString());
        lines << QString("S4 = %1").arg(lastConfig.value(config_key::transportPacketJunkSize).toString());
        lines << QString("H1 = %1").arg(lastConfig.value(config_key::initPacketMagicHeader).toString());
        lines << QString("H2 = %1").arg(lastConfig.value(config_key::responsePacketMagicHeader).toString());
        lines << QString("H3 = %1").arg(lastConfig.value(config_key::underloadPacketMagicHeader).toString());
        lines << QString("H4 = %1").arg(lastConfig.value(config_key::transportPacketMagicHeader).toString());
        lines << QString("I1 = %1").arg(lastConfig.value(config_key::specialJunk1).toString());
        lines << QString("I2 = %1").arg(lastConfig.value(config_key::specialJunk2).toString());
        lines << QString("I3 = %1").arg(lastConfig.value(config_key::specialJunk3).toString());
        lines << QString("I4 = %1").arg(lastConfig.value(config_key::specialJunk4).toString());
        lines << QString("I5 = %1").arg(lastConfig.value(config_key::specialJunk5).toString());
        // AWG 3.0 device-level keys: emit only when present
        for (const auto &key : { config_key::headerProtectionKey, config_key::contentPaddingAddition,
                                 config_key::rekeyAfterTime, config_key::rekeyTimeout,
                                 config_key::rejectAfterTime, config_key::keepaliveTimeout,
                                 config_key::maxHandshakeAttempts }) {
            const QString value = lastConfig.value(key).toString();
            if (!value.isEmpty()) {
                lines << QString("%1 = %2").arg(key, value);
            }
        }
    }

    lines << "";
    lines << "[Peer]";
    lines << QString("PublicKey = %1").arg(lastConfig.value(config_key::server_pub_key).toString());
    if (!lastConfig.value(config_key::psk_key).toString().isEmpty()) {
        lines << QString("PresharedKey = %1").arg(lastConfig.value(config_key::psk_key).toString());
    }

    QString hostName = serverConfig.value(config_key::hostName).toString();
    if (hostName.isEmpty()) {
        hostName = lastConfig.value(config_key::hostName).toString();
    }
    QString port = protocolConfig.value(config_key::port).toString();
    if (port.isEmpty()) {
        port = lastConfig.value(config_key::port).toString();
    }
    if (port.isEmpty()) {
        port = (containerType == DockerContainer::Awg || containerType == DockerContainer::Awg2)
                ? protocols::awg::defaultPort : protocols::wireguard::defaultPort;
    }
    lines << QString("Endpoint = %1:%2").arg(hostName, port);

    // IPv4-only full tunnel — see fillServerConfig (IPv6 blackhole on Android)
    lines << "AllowedIPs = 0.0.0.0/0";
    lines << QString("PersistentKeepalive = %1").arg(lastConfig.value(config_key::persistent_keep_alive).toString("25"));

    return lines.join("\n");
}

QString ApiConfigsController::getCurrentServerMtu()
{
    auto serverConfig = m_serversModel->getServerConfig(m_serversModel->getProcessedServerIndex());
    const auto containers = serverConfig.value(config_key::containers).toArray();

    for (const QJsonObject &protocolConfig : protocolConfigCandidates(containers)) {
        const QJsonObject lastConfig =
                QJsonDocument::fromJson(protocolConfig.value(config_key::last_config).toString().toUtf8()).object();
        const QString mtu = lastConfig.value(config_key::mtu).toString();
        if (!mtu.isEmpty()) {
            return mtu;
        }
        const QString mtuDirect = protocolConfig.value(config_key::mtu).toString();
        if (!mtuDirect.isEmpty()) {
            return mtuDirect;
        }
    }

    return "";
}

QString ApiConfigsController::getCurrentServerDns()
{
    QString dns1;
    QString dns2;
    if (m_settings->isDnsOverrideEnabled()) {
        dns1 = m_settings->primaryDns();
        dns2 = m_settings->secondaryDns();
    } else {
        const auto serverConfig = m_serversModel->getServerConfig(m_serversModel->getProcessedServerIndex());
        dns1 = serverConfig.value(config_key::dns1).toString();
        dns2 = serverConfig.value(config_key::dns2).toString();
    }
    if (dns1.isEmpty() && dns2.isEmpty()) {
        return "";
    }
    if (dns2.isEmpty()) {
        return dns1;
    }
    if (dns1.isEmpty()) {
        return dns2;
    }
    return QString("%1, %2").arg(dns1, dns2);
}

QString ApiConfigsController::getCurrentServerClientIp()
{
    auto serverConfig = m_serversModel->getServerConfig(m_serversModel->getProcessedServerIndex());
    const auto containers = serverConfig.value(config_key::containers).toArray();

    for (const QJsonObject &protocolConfig : protocolConfigCandidates(containers)) {
        const QString clientIp = clientIpFromProtocolConfig(protocolConfig);
        if (!clientIp.isEmpty()) {
            return clientIp;
        }
    }

    return "";
}

ErrorCode ApiConfigsController::executeRequest(const QString &endpoint, const QJsonObject &apiPayload, QByteArray &responseBody,
                                               bool isTestPurchase)
{
    qDebug().noquote() << "[AGW EXECUTE] endpoint:" << endpoint.arg(m_settings->getGatewayEndpoint(isTestPurchase))
                       << "payload keys:" << apiPayload.keys();
    GatewayController gatewayController(m_settings->getGatewayEndpoint(isTestPurchase), m_settings->isDevGatewayEnv(isTestPurchase),
                                        apiDefs::requestTimeoutMsecs, m_settings->isStrictKillSwitchEnabled(), nullptr,
                                        m_settings->getGatewayEndpointFallback(isTestPurchase));
    return gatewayController.post(endpoint, apiPayload, responseBody);
}

void ApiConfigsController::executeRequestAsync(const QString &endpoint, const QJsonObject &apiPayload, bool isTestPurchase,
                                               const std::function<void(ErrorCode, const QByteArray &)> &callback)
{
    qDebug().noquote() << "[AGW EXECUTE ASYNC] endpoint:" << endpoint.arg(m_settings->getGatewayEndpoint(isTestPurchase))
                       << "payload keys:" << apiPayload.keys();
    auto gatewayController = QSharedPointer<GatewayController>::create(
            m_settings->getGatewayEndpoint(isTestPurchase), m_settings->isDevGatewayEnv(isTestPurchase),
            apiDefs::requestTimeoutMsecs, m_settings->isStrictKillSwitchEnabled(), nullptr,
            m_settings->getGatewayEndpointFallback(isTestPurchase));
    auto future = gatewayController->postAsync(endpoint, apiPayload);
    future.then(this, [gatewayController, callback](QPair<ErrorCode, QByteArray> result) {
        callback(result.first, result.second);
    });
}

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
    m_selectedPlanIndex = defaultSubscriptionPlanIndex;
    for (const auto &product : subscriptionProducts) {
        QVariantMap plan;
        plan[QStringLiteral("productId")] = product.productId;
        plan[QStringLiteral("months")] = product.months;
        plan[QStringLiteral("price")] = QString();
        plan[QStringLiteral("currency")] = QString();
        m_subscriptionPlans.append(plan);
    }

    // A lost Keychain (reinstall, a new device, a differently signed build) makes
    // the encrypted servers list unreadable, and the app used to behave like a
    // fresh install and ask for the subscription id again. The ids themselves
    // live in plain Conf/knownSubscriptions and survive that loss, and the api
    // hands the whole config back for an id — so refetch instead of asking.
    QTimer::singleShot(1500, this, [this]() {
        if (!m_serversModel || !m_settings || m_serversModel->getServersCount() > 0) {
            return;
        }
        const QStringList known = m_settings->knownSubscriptions();
        if (known.isEmpty()) {
            return;
        }
        qWarning() << "[RECOVERY] servers list is unreadable or empty, refetching"
                   << known.size() << "known subscription(s)";
        for (const QString &id : known) {
            reloadSubscriptionConfigs(true, id);
        }
    });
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

QString ApiConfigsController::getSelectedServerCountryCode() const
{
    return m_selectedServerCountryCode;
}

void ApiConfigsController::setSelectedServerCountryCode(const QString &countryCode)
{
    if (m_selectedServerCountryCode != countryCode) {
        m_selectedServerCountryCode = countryCode;
        emit selectedServerCountryCodeChanged();
    }
}

bool ApiConfigsController::getImportAllCountries() const
{
    return m_importAllCountries;
}

QVariantList ApiConfigsController::subscriptionPlans() const
{
    return m_subscriptionPlans;
}

int ApiConfigsController::selectedPlanIndex() const
{
    return m_selectedPlanIndex;
}

void ApiConfigsController::setSelectedPlanIndex(int index)
{
    if (index < 0 || index >= m_subscriptionPlans.size()) {
        return;
    }
    if (m_selectedPlanIndex != index) {
        m_selectedPlanIndex = index;

#if defined(Q_OS_IOS) || defined(MACOS_NE)
        const QVariantMap plan = m_subscriptionPlans.at(index).toMap();
        const QString price = plan.value(QStringLiteral("price")).toString();
        if (!price.isEmpty()) {
            QString formattedPrice = price;
            const QString currency = plan.value(QStringLiteral("currency")).toString();
            if (!currency.isEmpty()) {
                formattedPrice += " " + currency;
            }
            m_apiServicesModel->updateServicePrice(formattedPrice);
        }
#endif

        emit selectedPlanIndexChanged();
    }
}

void ApiConfigsController::setImportAllCountries(bool importAll)
{
    if (m_importAllCountries != importAll) {
        m_importAllCountries = importAll;
        emit importAllCountriesChanged();
    }
}

bool ApiConfigsController::exportVpnKey(const QString &fileName)
{
    if (fileName.isEmpty()) {
        emit errorOccurred(ErrorCode::PermissionsError);
        return false;
    }

    prepareVpnKeyExport();
    if (m_vpnKey.isEmpty()) {
        emit errorOccurred(ErrorCode::ApiConfigEmptyError);
        return false;
    }

    SystemController::saveFile(fileName, m_vpnKey);
    return true;
}

bool ApiConfigsController::exportNativeConfig(const QString &serverCountryCode, const QString &fileName)
{
    if (fileName.isEmpty()) {
        emit errorOccurred(ErrorCode::PermissionsError);
        return false;
    }

    auto serverConfigObject = m_serversModel->getServerConfig(m_serversModel->getProcessedServerIndex());
    auto apiConfigObject = serverConfigObject.value(configKey::apiConfig).toObject();

    GatewayRequestData gatewayRequestData { QSysInfo::productType(),
                                            QString(APP_VERSION),
                                            m_settings->getAppLanguage().name().split("_").first(),
                                            m_settings->getInstallationUuid(true),
                                            apiConfigObject.value(configKey::userCountryCode).toString(),
                                            serverCountryCode,
                                            apiConfigObject.value(configKey::serviceType).toString(),
                                            configKey::awg, // apiConfigObject.value(configKey::serviceProtocol).toString(),
                                            serverConfigObject.value(configKey::authData).toObject() };

    QString protocol = gatewayRequestData.serviceProtocol;
    ProtocolData protocolData = generateProtocolData(protocol);

    QJsonObject apiPayload = gatewayRequestData.toJsonObject();
    appendProtocolDataToApiPayload(gatewayRequestData.serviceProtocol, protocolData, apiPayload);
    bool isTestPurchase = apiConfigObject.value(apiDefs::key::isTestPurchase).toBool(false);
    QByteArray responseBody;
    ErrorCode errorCode = executeRequest(QString("%1v1/native_config"), apiPayload, responseBody, isTestPurchase);
    if (errorCode != ErrorCode::NoError) {
        emit errorOccurred(errorCode);
        return false;
    }

    QJsonObject jsonConfig = QJsonDocument::fromJson(responseBody).object();
    QString nativeConfig = jsonConfig.value(configKey::config).toString();
    nativeConfig.replace("$WIREGUARD_CLIENT_PRIVATE_KEY", protocolData.wireGuardClientPrivKey);

    SystemController::saveFile(fileName, nativeConfig);
    return true;
}

bool ApiConfigsController::revokeNativeConfig(const QString &serverCountryCode)
{
    auto serverConfigObject = m_serversModel->getServerConfig(m_serversModel->getProcessedServerIndex());
    auto apiConfigObject = serverConfigObject.value(configKey::apiConfig).toObject();

    GatewayRequestData gatewayRequestData { QSysInfo::productType(),
                                            QString(APP_VERSION),
                                            m_settings->getAppLanguage().name().split("_").first(),
                                            m_settings->getInstallationUuid(true),
                                            apiConfigObject.value(configKey::userCountryCode).toString(),
                                            serverCountryCode,
                                            apiConfigObject.value(configKey::serviceType).toString(),
                                            configKey::awg, // apiConfigObject.value(configKey::serviceProtocol).toString(),
                                            serverConfigObject.value(configKey::authData).toObject() };

    QJsonObject apiPayload = gatewayRequestData.toJsonObject();
    bool isTestPurchase = apiConfigObject.value(apiDefs::key::isTestPurchase).toBool(false);
    QByteArray responseBody;
    ErrorCode errorCode = executeRequest(QString("%1v1/revoke_native_config"), apiPayload, responseBody, isTestPurchase);
    if (errorCode != ErrorCode::NoError && errorCode != ErrorCode::ApiNotFoundError) {
        emit errorOccurred(errorCode);
        return false;
    }
    return true;
}

void ApiConfigsController::prepareVpnKeyExport()
{
    auto serverConfigObject = m_serversModel->getServerConfig(m_serversModel->getProcessedServerIndex());
    auto apiConfigObject = serverConfigObject.value(configKey::apiConfig).toObject();

    auto vpnKey = apiConfigObject.value(apiDefs::key::vpnKey).toString();
    if (vpnKey.isEmpty()) {
        vpnKey = apiUtils::getPremiumV2VpnKey(serverConfigObject);
        apiConfigObject.insert(apiDefs::key::vpnKey, vpnKey);
        serverConfigObject.insert(configKey::apiConfig, apiConfigObject);
        m_serversModel->editServer(serverConfigObject, m_serversModel->getProcessedServerIndex());
    }

    m_vpnKey = vpnKey;

    vpnKey.replace("vpn://", "");

    m_qrCodes = qrCodeUtils::generateQrCodeImageSeries(vpnKey.toUtf8());

    emit vpnKeyExportReady();
}

void ApiConfigsController::copyVpnKeyToClipboard()
{
    auto clipboard = amnApp->getClipboard();
    clipboard->setText(m_vpnKey);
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

bool ApiConfigsController::fillAvailableServices()
{
    QJsonObject apiPayload;
    apiPayload[configKey::osVersion] = QSysInfo::productType();
    apiPayload[apiDefs::key::appLanguage] = m_settings->getAppLanguage().name().split("_").first();

    QByteArray responseBody;
    ErrorCode errorCode = executeRequest(QString("%1v1/services"), apiPayload, responseBody);
    if (errorCode == ErrorCode::NoError) {
        if (!responseBody.contains("services")) {
            errorCode = ErrorCode::ApiServicesMissingError;
        }
    }

    if (errorCode != ErrorCode::NoError) {
        emit errorOccurred(errorCode);
        return false;
    }

    QJsonObject data = QJsonDocument::fromJson(responseBody).object();

    qDebug().noquote() << "[API SERVICES] response:" << QJsonDocument(data).toJson(QJsonDocument::Indented);

#if defined(Q_OS_IOS) || defined(MACOS_NE)
    QStringList productIds;
    for (const auto &product : subscriptionProducts) {
        productIds << product.productId;
    }

    QEventLoop waitProducts;
    QTimer::singleShot(10000, &waitProducts, &QEventLoop::quit); // 10s hard cap
    QList<QVariantMap> fetchedProducts;

    IosController::Instance()->fetchProducts(productIds,
                                             [&](const QList<QVariantMap> &products,
                                                 const QStringList &invalidIds,
                                                 const QString &errorString) {
                                                 if (!errorString.isEmpty() || products.isEmpty()) {
                                                     qWarning().noquote() << "[IAP] Failed to fetch product prices:" << errorString
                                                                          << "invalid ids:" << invalidIds;
                                                 } else {
                                                     fetchedProducts = products;
                                                 }
                                                 waitProducts.quit();
                                             });
    waitProducts.exec();

    QString defaultPlanPrice;
    QString defaultPlanCurrency;
    for (int i = 0; i < m_subscriptionPlans.size(); ++i) {
        QVariantMap plan = m_subscriptionPlans[i].toMap();
        for (const auto &product : fetchedProducts) {
            if (product.value(QStringLiteral("productId")).toString() == plan.value(QStringLiteral("productId")).toString()) {
                plan[QStringLiteral("price")] = product.value(QStringLiteral("price")).toString();
                plan[QStringLiteral("currency")] = product.value(QStringLiteral("currencyCode")).toString();
                m_subscriptionPlans[i] = plan;
                if (i == defaultSubscriptionPlanIndex) {
                    defaultPlanPrice = plan.value(QStringLiteral("price")).toString();
                    defaultPlanCurrency = plan.value(QStringLiteral("currency")).toString();
                }
                qInfo().noquote() << "[IAP] Fetched product price:" << plan.value(QStringLiteral("productId")).toString()
                                  << plan.value(QStringLiteral("price")).toString() << plan.value(QStringLiteral("currency")).toString();
                break;
            }
        }
    }
    emit subscriptionPlansChanged();

    if (!defaultPlanPrice.isEmpty()) {
        QJsonArray services = data.value("services").toArray();
        for (int i = 0; i < services.size(); ++i) {
            QJsonObject service = services[i].toObject();
            if (apiServiceTypes::isPremium(apiServiceTypes::planOrServiceType(service))) {
                QJsonObject serviceInfo = service.value(configKey::serviceInfo).toObject();
                QString formattedPrice = defaultPlanPrice;
                if (!defaultPlanCurrency.isEmpty()) {
                    formattedPrice += " " + defaultPlanCurrency;
                }
                serviceInfo["price"] = formattedPrice;
                service[configKey::serviceInfo] = serviceInfo;
                services[i] = service;
                data["services"] = services;
                qInfo().noquote() << "[IAP] Updated premium service price in data:" << formattedPrice;
                break;
            }
        }
    }
#endif
    
    m_apiServicesModel->updateModel(data);
    if (m_apiServicesModel->rowCount() > 0) {
        m_apiServicesModel->setServiceIndex(0);
    }
    return true;
}

bool ApiConfigsController::importService()
{
#if defined(Q_OS_IOS) || defined(MACOS_NE)
    bool isIosOrMacOsNe = true;
#else
    bool isIosOrMacOsNe = false;
#endif

    if (apiServiceTypes::isPremium(m_apiServicesModel->getSelectedServiceType())) {
        if (isIosOrMacOsNe) {
            importSerivceFromAppStore();
            return true;
        }
    } else {
        importServiceFromGateway();
        return true;
    }
    return false;
}

bool ApiConfigsController::importSerivceFromAppStore()
{
#if defined(Q_OS_IOS) || defined(MACOS_NE)
    QString selectedProductId = QStringLiteral("frkn_premium_6_month");
    if (m_selectedPlanIndex >= 0 && m_selectedPlanIndex < m_subscriptionPlans.size()) {
        selectedProductId = m_subscriptionPlans[m_selectedPlanIndex].toMap().value(QStringLiteral("productId")).toString();
    }

    bool purchaseOk = false;
    QString originalTransactionId;
    QString storeTransactionId;
    QString storeProductId;
    QString purchaseError;
    QEventLoop waitPurchase;
    IosController::Instance()->purchaseProduct(selectedProductId,
                                               [&](bool success, const QString &txId, const QString &purchasedProductId,
                                                   const QString &originalTxId, const QString &errorString) {
                                                   purchaseOk = success;
                                                   originalTransactionId = originalTxId;
                                                   storeTransactionId = txId;
                                                   storeProductId = purchasedProductId;
                                                   purchaseError = errorString;
                                                   waitPurchase.quit();
                                               });
    waitPurchase.exec();

    if (!purchaseOk || originalTransactionId.isEmpty()) {
        qDebug() << "IAP purchase failed:" << purchaseError;
        emit errorOccurred(ErrorCode::ApiPurchaseError);
        return false;
    }
    qInfo().noquote() << "[IAP] Purchase success. transactionId =" << storeTransactionId
                      << "originalTransactionId =" << originalTransactionId << "productId =" << storeProductId;

    GatewayRequestData gatewayRequestData { QSysInfo::productType(),
                                            QString(APP_VERSION),
                                            m_settings->getAppLanguage().name().split("_").first(),
                                            m_settings->getInstallationUuid(true),
                                            m_apiServicesModel->getCountryCode(),
                                            "",
                                            m_apiServicesModel->getSelectedServiceType(),
                                            m_apiServicesModel->getSelectedServiceProtocol(),
                                            QJsonObject() };

    QJsonObject apiPayload = gatewayRequestData.toJsonObject();
    apiPayload[apiDefs::key::transactionId] = originalTransactionId;
    apiPayload[configKey::productId] = storeProductId.isEmpty() ? selectedProductId : storeProductId;
    auto isTestPurchase = IosController::Instance()->isTestFlight();

    ErrorCode errorCode;
    QByteArray responseBody;
    errorCode = executeRequest(QString("%1v1/subscriptions"), apiPayload, responseBody, isTestPurchase);
    if (errorCode != ErrorCode::NoError) {
        emit errorOccurred(errorCode);
        return false;
    }

    errorCode = importServiceFromBilling(responseBody, isTestPurchase);
    if (errorCode != ErrorCode::NoError) {
        emit errorOccurred(errorCode);
        return false;
    }

    emit installServerFromApiFinished(tr("%1 installed successfully.").arg(m_apiServicesModel->getSelectedServiceName()));
#endif
    return true;
}

bool ApiConfigsController::restoreSerivceFromAppStore()
{
#if defined(Q_OS_IOS) || defined(MACOS_NE)
    if (!fillAvailableServices()) {
        qWarning().noquote() << "[IAP] Unable to fetch services list before restore";
        emit errorOccurred(ErrorCode::ApiServicesMissingError);
        return false;
    }

    if (m_apiServicesModel->rowCount() <= 0) {
        emit errorOccurred(ErrorCode::ApiServicesMissingError);
        return false;
    }

    // Ensure we have a valid premium selection for gateway requests
    bool premiumSelected = false;
    for (int i = 0; i < m_apiServicesModel->rowCount(); ++i) {
        m_apiServicesModel->setServiceIndex(i);
        if (apiServiceTypes::isPremium(m_apiServicesModel->getSelectedServiceType())) {
            premiumSelected = true;
            break;
        }
    }

    if (!premiumSelected) {
        emit errorOccurred(ErrorCode::ApiServicesMissingError);
        return false;
    }

    bool restoreSuccess = false;
    QList<QVariantMap> restoredTransactions;
    QString restoreError;
    QEventLoop waitRestore;

    IosController::Instance()->restorePurchases([&](bool success, const QList<QVariantMap> &transactions, const QString &errorString) {
        restoreSuccess = success;
        restoredTransactions = transactions;
        restoreError = errorString;
        waitRestore.quit();
    });
    waitRestore.exec();

    if (!restoreSuccess) {
        qWarning().noquote() << "[IAP] Restore failed:" << restoreError;
        emit errorOccurred(ErrorCode::ApiPurchaseError);
        return false;
    }

    if (restoredTransactions.isEmpty()) {
        qInfo().noquote() << "[IAP] Restore completed, but no transactions were returned";
        emit errorOccurred(ErrorCode::ApiPurchaseError);
        return false;
    }

    bool hasInstalledConfig = false;
    bool duplicateConfigAlreadyPresent = false;
    int duplicateCount = 0;
    QSet<QString> processedTransactions;
    for (const QVariantMap &transaction : restoredTransactions) {
        const QString originalTransactionId = transaction.value(QStringLiteral("originalTransactionId")).toString();
        const QString transactionId = transaction.value(QStringLiteral("transactionId")).toString();
        const QString productId = transaction.value(QStringLiteral("productId")).toString();

        if (originalTransactionId.isEmpty()) {
            qWarning().noquote() << "[IAP] Skipping restored transaction without originalTransactionId" << transactionId;
            continue;
        }

        if (processedTransactions.contains(originalTransactionId)) {
            duplicateCount++;
            continue;
        }
        processedTransactions.insert(originalTransactionId);

        qInfo().noquote() << "[IAP] Restoring subscription. transactionId =" << transactionId
                          << "originalTransactionId =" << originalTransactionId << "productId =" << productId;

        GatewayRequestData gatewayRequestData { QSysInfo::productType(),
                                                QString(APP_VERSION),
                                                m_settings->getAppLanguage().name().split("_").first(),
                                                m_settings->getInstallationUuid(true),
                                                m_apiServicesModel->getCountryCode(),
                                                "",
                                                m_apiServicesModel->getSelectedServiceType(),
                                                m_apiServicesModel->getSelectedServiceProtocol(),
                                                QJsonObject() };

        QJsonObject apiPayload = gatewayRequestData.toJsonObject();
        apiPayload[apiDefs::key::transactionId] = originalTransactionId;
        if (!productId.isEmpty()) {
            apiPayload[configKey::productId] = productId;
        }
        auto isTestPurchase = IosController::Instance()->isTestFlight();
        QByteArray responseBody;
        ErrorCode errorCode = executeRequest(QString("%1v1/subscriptions"), apiPayload, responseBody, isTestPurchase);
        if (errorCode != ErrorCode::NoError) {
            qWarning().noquote() << "[IAP] Failed to restore transaction" << originalTransactionId
                                 << "errorCode =" << static_cast<int>(errorCode);
            continue;
        }

        ErrorCode installError = importServiceFromBilling(responseBody, isTestPurchase);
        if (errorCode == ErrorCode::ApiConfigAlreadyAdded) {
            duplicateConfigAlreadyPresent = true;
            qInfo().noquote() << "[IAP] Skipping restored transaction" << originalTransactionId
                              << "because subscription config with the same vpn_key already exists";
        } else if (errorCode != ErrorCode::NoError) {
            qWarning().noquote() << "[IAP] Failed to process restored subscription response for transaction" << originalTransactionId;
        } else {
            hasInstalledConfig = true;
        }
    }

    if (!hasInstalledConfig) {
        const ErrorCode restoreError = duplicateConfigAlreadyPresent ? ErrorCode::ApiConfigAlreadyAdded : ErrorCode::ApiPurchaseError;
        emit errorOccurred(restoreError);
        return false;
    }

    emit installServerFromApiFinished(tr("Subscription restored successfully."));
    if (duplicateCount > 0) {
        qInfo().noquote() << "[IAP] Skipped" << duplicateCount
                          << "duplicate restored transactions for original transaction IDs already processed";
    }
#endif
    return true;
}

bool ApiConfigsController::importServiceForCountry(const QString &serverCountryCode, const ProtocolData &protocolData)
{
    const QString subscriptionId = m_subscriptionId.isEmpty() ? m_settings->getInstallationUuid(true) : m_subscriptionId;
    QJsonObject authData;
    authData[apiDefs::key::apiKey] = subscriptionId;
    authData[apiDefs::key::id] = subscriptionId;

    QString userCountryCode = m_apiServicesModel->getCountryCode();

    GatewayRequestData gatewayRequestData { QSysInfo::productType(),
                                            QString(APP_VERSION),
                                            m_settings->getAppLanguage().name().split("_").first(),
                                            m_settings->getInstallationUuid(true),
                                            userCountryCode,
                                            serverCountryCode,
                                            m_apiServicesModel->getSelectedServiceType(),
                                            m_apiServicesModel->getSelectedServiceProtocol(),
                                            authData };

    qDebug() << "[API IMPORT] selected service protocol:" << gatewayRequestData.serviceProtocol
             << "userCountryCode:" << userCountryCode << "serverCountryCode:" << serverCountryCode;

    if (m_serversModel->isServerFromApiAlreadyExists(serverCountryCode, gatewayRequestData.serviceType,
                                                     gatewayRequestData.serviceProtocol, subscriptionId)) {
        qDebug() << "[API IMPORT] server already exists for" << serverCountryCode;
        return true;
    }

    QJsonObject apiPayload = gatewayRequestData.toJsonObject();
    appendProtocolDataToApiPayload(gatewayRequestData.serviceProtocol, protocolData, apiPayload);

    ErrorCode errorCode;
    QByteArray responseBody;

    errorCode = executeRequest(QString("%1v1/config"), apiPayload, responseBody);

    QJsonObject serverConfig;
    if (errorCode == ErrorCode::NoError) {
        errorCode = fillServerConfig(gatewayRequestData.serviceProtocol, protocolData, responseBody, serverConfig);
        if (errorCode != ErrorCode::NoError) {
            qWarning() << "[API IMPORT] failed to fill config for" << serverCountryCode << "error:" << static_cast<int>(errorCode);
            return false;
        }

        // fillServerConfig may have lost auth_data when the decrypted config didn't include it;
        // restore it from the request payload before saving.
        serverConfig.insert(configKey::authData, authData);

        QJsonObject apiConfig = serverConfig.value(configKey::apiConfig).toObject();
        apiConfig.insert(configKey::userCountryCode, serverCountryCode);
        apiConfig.insert(configKey::serviceType, m_apiServicesModel->getSelectedServiceType());
        // Prefer the protocol reported by the gateway for this specific config;
        // the service card protocol ("vless" for the merged premium card) is only a fallback.
        if (apiConfig.value(configKey::serviceProtocol).toString().isEmpty()) {
            apiConfig.insert(configKey::serviceProtocol, m_apiServicesModel->getSelectedServiceProtocol());
        }
        apiConfig.insert(configKey::authData, authData);

        serverConfig.insert(configKey::apiConfig, apiConfig);
        serverConfig.insert(configKey::authData, authData);

        QString hostName = serverConfig.value(config_key::hostName).toString();
        QString protocolName = apiConfig.value(configKey::serviceProtocol).toString(gatewayRequestData.serviceProtocol).toUpper();
        QString name = QString("reelsoprovod %1 %2").arg(serverCountryCode.toUpper(), protocolName);
        QString description = QString("%1 %2").arg(protocolName, hostName);

        serverConfig[config_key::name] = name;
        serverConfig[config_key::description] = description;

        QJsonObject displayInfo;
        displayInfo["countryCode"] = serverCountryCode.toUpper();
        displayInfo["countryName"] = serverCountryCode.toUpper();
        displayInfo["protocol"] = protocolName;
        displayInfo["hostName"] = hostName;
        displayInfo["serviceName"] = m_apiServicesModel->getSelectedServiceName();
        serverConfig["displayInfo"] = displayInfo;

        m_serversModel->addServer(serverConfig);
        return true;
    } else {
        qWarning() << "[API IMPORT] request failed for" << serverCountryCode << "error:" << static_cast<int>(errorCode);
        return false;
    }
}

bool ApiConfigsController::importServiceFromGateway()
{
    ProtocolData protocolData = generateProtocolData(m_apiServicesModel->getSelectedServiceProtocol());

    QString userCountryCode = m_apiServicesModel->getCountryCode();
    QString serverCountryCode = m_selectedServerCountryCode;

    if (m_importAllCountries) {
        auto availableCountries = m_apiServicesModel->getSelectedServiceCountries();
        bool anySuccess = false;
        for (const auto &country : availableCountries) {
            auto countryCode = country.toObject().value(configKey::countryCode).toString();
            if (importServiceForCountry(countryCode, protocolData)) {
                anySuccess = true;
            }
        }

        if (anySuccess) {
            emit installServerFromApiFinished(tr("%1 installed successfully.").arg(m_apiServicesModel->getSelectedServiceName()));
            return true;
        } else {
            emit errorOccurred(ErrorCode::ApiConfigEmptyError);
            return false;
        }
    }

    if (serverCountryCode.isEmpty() && canonicalServiceProtocol(m_apiServicesModel->getSelectedServiceProtocol()) == configKey::awg) {
        auto availableCountries = m_apiServicesModel->getSelectedServiceCountries();
        bool countryAvailable = false;
        for (const auto &country : availableCountries) {
            auto countryCode = country.toObject().value(configKey::countryCode).toString();
            if (countryCode == userCountryCode) {
                countryAvailable = true;
                break;
            }
        }
        if (!countryAvailable && !availableCountries.isEmpty()) {
            serverCountryCode = availableCountries.first().toObject().value(configKey::countryCode).toString();
            qDebug() << "[API IMPORT] awg not available in" << userCountryCode << ", using" << serverCountryCode;
        }
    }

    if (importServiceForCountry(serverCountryCode, protocolData)) {
        emit installServerFromApiFinished(tr("%1 installed successfully.").arg(m_apiServicesModel->getSelectedServiceName()));
        return true;
    } else {
        emit errorOccurred(ErrorCode::ApiConfigEmptyError);
        return false;
    }
}

void ApiConfigsController::prepareGatewayConfigUpdate(const int serverIndex, const QString &newCountryCode,
                                                      const QString &newCountryName, bool reloadServiceConfig, bool silent,
                                                      GatewayConfigUpdate &update)
{
    update.serverIndex = serverIndex;
    update.newCountryName = newCountryName;
    update.reloadServiceConfig = reloadServiceConfig;
    update.silent = silent;

    auto serverConfig = m_serversModel->getServerConfig(serverIndex);
    auto apiConfig = serverConfig.value(configKey::apiConfig).toObject();
    update.serverConfig = serverConfig;
    update.apiConfig = apiConfig;

    qDebug().noquote() << "[UPDATE GATEWAY] serverIndex:" << serverIndex
                       << "configVersion:" << serverConfig.value("config_version").toInt()
                       << "apiConfig keys:" << apiConfig.keys()
                       << "authData keys:" << serverConfig.value(configKey::authData).toObject().keys();

    const bool isConnectEvent = newCountryCode.isEmpty() && newCountryName.isEmpty() && !reloadServiceConfig;
    update.isConnectEvent = isConnectEvent;

    QJsonObject authData = apiConfig.value(configKey::authData).toObject();
    if (authData.isEmpty()) {
        authData = serverConfig.value(configKey::authData).toObject();
    }
    // Shares authenticate by share_token and get backend-issued keys — the client
    // must not generate a keypair nor send public_key (that would register a junk
    // peer on the node on every refresh)
    const bool isShared = authData.contains(QStringLiteral("share_token"));
    // Ensure we always send api_key for the new AGW endpoints.
    if (!authData.contains(apiDefs::key::apiKey) && authData.contains(apiDefs::key::id)) {
        authData[apiDefs::key::apiKey] = authData.value(apiDefs::key::id);
    }
    update.authData = authData;

    GatewayRequestData gatewayRequestData { QSysInfo::productType(),
                                            QString(APP_VERSION),
                                            m_settings->getAppLanguage().name().split("_").first(),
                                            m_settings->getInstallationUuid(true),
                                            apiConfig.value(configKey::userCountryCode).toString(),
                                            newCountryCode,
                                            apiConfig.value(configKey::serviceType).toString(),
                                            apiConfig.value(configKey::serviceProtocol).toString(),
                                            authData };
    update.serviceProtocol = gatewayRequestData.serviceProtocol;

    if (!isShared) {
        update.protocolData = generateProtocolData(gatewayRequestData.serviceProtocol);
    }

    // Re-use the previously generated WireGuard key pair on every reconnect so that
    // the server peer entry (which is keyed by the public key) stays the same.
    // Otherwise each connection gets a brand new key, the server creates a new peer
    // for the same client IP and the handshake is dropped or races with the old one.
    // (n/a for shares: their keys are issued by the backend, nothing to reuse)
    if (!isShared && isConnectEvent && canonicalServiceProtocol(gatewayRequestData.serviceProtocol) == configKey::awg) {
        const auto containers = serverConfig.value(config_key::containers).toArray();
        const QString containerName = ContainerProps::containerTypeToString(DockerContainer::Awg);
        for (const QJsonValue &containerValue : containers) {
            const auto awgProtocolConfig = containerValue.toObject().value(containerName).toObject();
            if (awgProtocolConfig.isEmpty()) {
                continue;
            }
            const auto lastConfig = QJsonDocument::fromJson(awgProtocolConfig.value(config_key::last_config).toString().toUtf8()).object();
            QString savedClientPrivKey = lastConfig.value(config_key::client_priv_key).toString();
            QString savedClientPubKey = lastConfig.value(config_key::client_pub_key).toString();

            // The public key can always be derived from the private key, so a stored
            // private key alone is enough to keep the same server-side peer on reconnect.
            // AGW configs often persist only client_priv_key, which previously blocked reuse
            // and caused a fresh key (and a new server peer for the same client IP) every time.
            if (!savedClientPrivKey.isEmpty()) {
                const QString derivedPubKey = WireguardConfigurator::genPublicKeyFromPrivate(savedClientPrivKey);
                if (savedClientPubKey.isEmpty()) {
                    savedClientPubKey = derivedPubKey;
                } else if (savedClientPubKey != derivedPubKey) {
                    qWarning() << "[API IMPORT] saved AWG public key does not match private key, deriving correct one"
                                << "serverIndex:" << serverIndex;
                    savedClientPubKey = derivedPubKey;
                }
            }

            if (!savedClientPrivKey.isEmpty() && !savedClientPubKey.isEmpty()) {
                update.protocolData.wireGuardClientPrivKey = savedClientPrivKey;
                update.protocolData.wireGuardClientPubKey = savedClientPubKey;
                qDebug() << "[API IMPORT] reusing existing AWG client key for connect event, serverIndex:" << serverIndex;
            } else {
                qDebug() << "[API IMPORT] no saved AWG client key to reuse, generating new one, serverIndex:" << serverIndex;
            }
            break;
        }
    }

    QJsonObject apiPayload = gatewayRequestData.toJsonObject();
    // Pin the exact node on refresh/reconnect: without connection_id the backend picks
    // any node matching (protocol, country) and two same-country servers end up with
    // each other's configs (server card shows one IP, the stored config has another).
    // Not sent on explicit country change — there a different node is the whole point.
    const QString connectionUuid = apiConfig.value(QStringLiteral("connection_uuid")).toString();
    if (!connectionUuid.isEmpty() && newCountryCode.isEmpty()) {
        apiPayload.insert(QStringLiteral("connection_id"), connectionUuid);
    }
    // node_id (gateway v0.6.19+): connection_uuid alone is shared by all nodes of one
    // (env, protocol) group — pin the exact node. Survives refreshes via the apiConfig merge.
    const QString nodeId = apiConfig.value(QStringLiteral("node_id")).toString();
    if (!nodeId.isEmpty() && newCountryCode.isEmpty()) {
        apiPayload.insert(QStringLiteral("node_id"), nodeId);
    }
    if (!isShared) {
        appendProtocolDataToApiPayload(gatewayRequestData.serviceProtocol, update.protocolData, apiPayload);
    }

    if (isConnectEvent) {
        apiPayload.insert(configKey::isConnectEvent, true);
        // Адрес, который реально набрали (у пула он выбран уже после запроса),
        // и support_tag — чтобы ивент склеивался с отчётами этой установки.
        if (!m_connectEventEndpoint.isEmpty()) {
            apiPayload.insert(QStringLiteral("endpoint"), m_connectEventEndpoint);
            if (m_connectEventPort > 0) {
                apiPayload.insert(QStringLiteral("endpoint_port"), m_connectEventPort);
            }
        }
        const QString supportTag = m_settings ? m_settings->getInstallationUuid(false) : QString();
        if (!supportTag.isEmpty()) {
            apiPayload.insert(QStringLiteral("support_tag"), supportTag);
        }
    }

    update.isTestPurchase = apiConfig.value(apiDefs::key::isTestPurchase).toBool(false);
    update.apiPayload = apiPayload;
}

bool ApiConfigsController::finishGatewayConfigUpdate(const GatewayConfigUpdate &update, ErrorCode errorCode,
                                                     const QByteArray &responseBody)
{
    const auto serverConfig = update.serverConfig;
    const auto apiConfig = update.apiConfig;
    const auto serverIndex = update.serverIndex;
    const auto newCountryName = update.newCountryName;
    const auto reloadServiceConfig = update.reloadServiceConfig;
    const auto silent = update.silent;
    const bool hasUsable = m_serversModel->serverHasUsableConfig(serverIndex);
    const bool keepLocalQuietly = hasUsable && !reloadServiceConfig && newCountryName.isEmpty();

    QJsonObject newServerConfig;
    if (errorCode == ErrorCode::NoError) {
        errorCode = fillServerConfig(update.serviceProtocol, update.protocolData, responseBody, newServerConfig);
        if (errorCode != ErrorCode::NoError) {
            if (keepLocalQuietly) {
                qWarning() << "[UPDATE GATEWAY] fillServerConfig failed (" << errorCode
                           << "), keeping the locally stored config";
                return true;
            }
            if (!silent) {
                emit errorOccurred(errorCode);
            }
            return false;
        }

        // Preserve existing apiConfig keys (env, connection_uuid, service_info, ...) —
        // the gateway config payload doesn't carry them, and losing e.g. env removes
        // the server from its environment filter.
        QJsonObject newApiConfig = apiConfig;
        const QJsonObject fetchedApiConfig = newServerConfig.value(configKey::apiConfig).toObject();
        for (auto it = fetchedApiConfig.constBegin(); it != fetchedApiConfig.constEnd(); ++it) {
            newApiConfig.insert(it.key(), it.value());
        }
        const QString configRev = QJsonDocument::fromJson(responseBody).object().value(QStringLiteral("config_rev")).toString();
        if (!configRev.isEmpty()) {
            newApiConfig.insert(QStringLiteral("config_rev"), configRev);
        }
        newApiConfig.insert(configKey::userCountryCode, apiConfig.value(configKey::userCountryCode));
        newApiConfig.insert(configKey::serviceType, apiConfig.value(configKey::serviceType));
        newApiConfig.insert(configKey::serviceProtocol, apiConfig.value(configKey::serviceProtocol));
        newApiConfig.insert(apiDefs::key::vpnKey, apiConfig.value(apiDefs::key::vpnKey));

        newServerConfig.insert(configKey::apiConfig, newApiConfig);
        newServerConfig.insert(configKey::authData, update.authData);
        newApiConfig.insert(configKey::authData, update.authData);
        newServerConfig.insert(configKey::apiConfig, newApiConfig);
        newServerConfig.insert(config_key::crc, serverConfig.value(config_key::crc));

        if (serverConfig.value(config_key::nameOverriddenByUser).toBool()) {
            newServerConfig.insert(config_key::name, serverConfig.value(config_key::name));
            newServerConfig.insert(config_key::nameOverriddenByUser, true);
        } else {
            // Keep the existing generated name (reelsoprovod <country> <protocol>) instead of
            // overwriting it with the generic name returned by the API config endpoint.
            // fillServerConfig already preserves name/description unless they were missing.
            newServerConfig.insert(config_key::name, serverConfig.value(config_key::name));
            newServerConfig.insert(config_key::description, serverConfig.value(config_key::description));
        }

        // Preserve displayInfo so the UI can keep the country/protocol label after reload.
        if (serverConfig.contains("displayInfo")) {
            newServerConfig.insert("displayInfo", serverConfig.value("displayInfo"));
        }

        // Guard against a poisoned gateway response (e.g. backend returning an empty
        // config when the subscription is expired): never overwrite a good local
        // config with one that has no hostname or no containers.
        const auto containers = newServerConfig.value(config_key::containers).toArray();
        if (newServerConfig.value(config_key::hostName).toString().isEmpty() || containers.isEmpty()) {
            qWarning() << "ApiConfigsController::updateServiceFromGateway: refusing to save an empty"
                          "server config received from the gateway (hostName or containers missing),"
                          "keeping the local one";
            if (hasUsable) {
                qWarning() << "[UPDATE GATEWAY] keeping the locally stored config despite the poisoned response";
                return true;
            }
            if (!silent) {
                emit errorOccurred(ErrorCode::ApiConfigDownloadError);
            }
            return false;
        }

        if (newServerConfig == serverConfig) {
            qDebug() << "[UPDATE GATEWAY] config unchanged for server" << serverIndex << ", skipping write";
            if (reloadServiceConfig) {
                emit reloadServerFromApiFinished(tr("API config reloaded"));
            } else if (!newCountryName.isEmpty()) {
                emit changeApiCountryFinished(tr("Successfully changed the country of connection to %1").arg(newCountryName));
            } else if (!silent) {
                emit updateServerFromApiFinished();
            }
            return true;
        }

        m_serversModel->editServer(newServerConfig, serverIndex);
        if (reloadServiceConfig) {
            emit reloadServerFromApiFinished(tr("API config reloaded"));
        } else if (!newCountryName.isEmpty()) {
            emit changeApiCountryFinished(tr("Successfully changed the country of connection to %1").arg(newCountryName));
        } else if (!silent) {
            emit updateServerFromApiFinished();
        }
        return true;
    } else {
        if (keepLocalQuietly) {
            qWarning() << "[UPDATE GATEWAY] config fetch failed (" << errorCode
                       << "), falling back to the locally stored config";
            return true;
        }
        if (!silent) {
            emit errorOccurred(errorCode);
        }
        return false;
    }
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

void ApiConfigsController::notifyConnected(const int serverIndex, const QString &endpoint, const int port)
{
    // serverIndex < 0 — на коннекте индекс мог ещё не устояться; без строки
    // пиннинг ноды невозможен, поэтому просто не шлём
    if (serverIndex < 0 || endpoint.isEmpty()) {
        return;
    }
    // A peer row is provisioned on the v2 plane (`POST /v1/peers`), so there is
    // no `/v1/config` to send it to. The request came back `400 auth_data.id is
    // required`, and `finishGatewayConfigUpdate` raised it as
    // ApiConfigDownloadError — the "Ошибка при получении конфигурации из API"
    // toast on a tunnel that had just come up fine.
    if (m_serversModel && !m_serversModel->peerCardId(serverIndex).isEmpty()) {
        return;
    }
    m_connectEventEndpoint = endpoint;
    m_connectEventPort = port;
    updateServiceFromGatewayAsync(serverIndex, QString(), QString(), false, true, [](bool) {});
    m_connectEventEndpoint.clear();
    m_connectEventPort = 0;
}

bool ApiConfigsController::updateServiceFromGateway(const int serverIndex, const QString &newCountryCode, const QString &newCountryName,
                                                    bool reloadServiceConfig, bool silent)
{
    GatewayConfigUpdate update;
    prepareGatewayConfigUpdate(serverIndex, newCountryCode, newCountryName, reloadServiceConfig, silent, update);

    QByteArray responseBody;
    ErrorCode errorCode = executeRequest(QString("%1v1/config"), update.apiPayload, responseBody, update.isTestPurchase);
    return finishGatewayConfigUpdate(update, errorCode, responseBody);
}

void ApiConfigsController::updateServiceFromGatewayAsync(const int serverIndex, const QString &newCountryCode,
                                                         const QString &newCountryName, bool reloadServiceConfig, bool silent,
                                                         const std::function<void(bool)> &callback)
{
    GatewayConfigUpdate update;
    prepareGatewayConfigUpdate(serverIndex, newCountryCode, newCountryName, reloadServiceConfig, silent, update);

    executeRequestAsync(QString("%1v1/config"), update.apiPayload, update.isTestPurchase,
                        [this, update, callback](ErrorCode errorCode, const QByteArray &responseBody) {
                            callback(finishGatewayConfigUpdate(update, errorCode, responseBody));
                        });
}

bool ApiConfigsController::importSharedConnection(const QString &shareToken)
{
    qDebug() << "[SHARE IMPORT] importing shared connection";

    // Dedup: a repeated import of the same link must not create a duplicate card.
    // Closest existing behavior is the repeated subscription import — a no-op success.
    for (int i = 0; i < m_serversModel->getServersCount(); ++i) {
        const QJsonObject serverConfig = m_serversModel->getServerConfig(i);
        const QJsonObject apiConfig = serverConfig.value(configKey::apiConfig).toObject();
        if (apiConfig.value(configKey::authData).toObject().value(QStringLiteral("share_token")).toString() == shareToken) {
            const QString existingName = serverConfig.value(config_key::name).toString();
            qDebug() << "[SHARE IMPORT] server with this share token already exists:" << existingName;
            emit sharedConnectionImported(tr("%1 installed successfully.").arg(existingName), i);
            return true;
        }
    }

    QJsonObject authData;
    authData[QStringLiteral("share_token")] = shareToken;

    GatewayRequestData gatewayRequestData { QSysInfo::productType(),
                                            QString(APP_VERSION),
                                            m_settings->getAppLanguage().name().split("_").first(),
                                            m_settings->getInstallationUuid(true),
                                            "",
                                            "",
                                            "",
                                            "",
                                            authData };

    // Shares use backend-issued keys: the /v1/config response carries a ready-made
    // WG keypair (real client_priv_key), and a client-sent public_key would just
    // register a junk peer on the node. So we generate and send nothing here.
    ProtocolData protocolData;

    QJsonObject apiPayload = gatewayRequestData.toJsonObject();

    QByteArray responseBody;
    ErrorCode errorCode = executeRequest(QString("%1v1/config"), apiPayload, responseBody);
    if (errorCode != ErrorCode::NoError) {
        qWarning() << "[SHARE IMPORT] config request failed:" << static_cast<int>(errorCode);
        emit errorOccurred(errorCode);
        return false;
    }

    // Display fields are added to the /v1/config response for share_token auth (the
    // recipient has no access to /v1/services): share_label, country_code, country_name,
    // service_protocol.
    const QJsonObject responseObject = QJsonDocument::fromJson(responseBody).object();
    QString serviceProtocol = responseObject.value(configKey::serviceProtocol).toString();
    if (serviceProtocol.isEmpty()) {
        // fallback when the backend does not report the protocol: sniff the container
        // type of the decrypted config payload
        serviceProtocol = detectProtocolFromApiResponse(responseBody);
    }
    if (serviceProtocol.isEmpty()) {
        qWarning() << "[SHARE IMPORT] failed to detect the service protocol";
        emit errorOccurred(ErrorCode::ApiConfigEmptyError);
        return false;
    }

    QJsonObject serverConfig;
    errorCode = fillServerConfig(serviceProtocol, protocolData, responseBody, serverConfig);
    if (errorCode != ErrorCode::NoError) {
        qWarning() << "[SHARE IMPORT] failed to fill config:" << static_cast<int>(errorCode);
        emit errorOccurred(errorCode);
        return false;
    }

    // fillServerConfig may have lost auth_data when the decrypted config didn't include it;
    // restore it from the request payload before saving. The refresh path
    // (updateServiceFromGateway) picks auth_data up from here and re-fetches /v1/config
    // with the same share_token, so a shared server refreshes like any gateway server.
    serverConfig.insert(configKey::authData, authData);

    QJsonObject apiConfig = serverConfig.value(configKey::apiConfig).toObject();
    apiConfig.insert(configKey::authData, authData);
    apiConfig.insert(configKey::serviceProtocol, serviceProtocol);
    apiConfig.insert(configKey::countryCode, responseObject.value(configKey::countryCode));
    apiConfig.insert(QStringLiteral("country_name"), responseObject.value(QStringLiteral("country_name")));
    // marker for the UI: this server came from a share link, not from a subscription
    apiConfig.insert(QStringLiteral("shared"), true);
    serverConfig.insert(configKey::apiConfig, apiConfig);

    const QString shareLabel = responseObject.value(QStringLiteral("share_label")).toString();
    const QString hostName = serverConfig.value(config_key::hostName).toString();
    const QString protocolName = serviceProtocol.toUpper();
    const QString name = shareLabel.isEmpty() ? tr("Shared connection") : shareLabel;

    serverConfig[config_key::name] = name;
    serverConfig[config_key::description] = QString("%1 %2").arg(protocolName, hostName);

    QJsonObject displayInfo;
    displayInfo["countryCode"] = responseObject.value(configKey::countryCode).toString().toUpper();
    displayInfo["countryName"] = responseObject.value(QStringLiteral("country_name")).toString();
    displayInfo["protocol"] = protocolName;
    displayInfo["hostName"] = hostName;
    displayInfo["connectionLabel"] = shareLabel;
    serverConfig["displayInfo"] = displayInfo;

    m_serversModel->addServer(serverConfig);

    // Shared servers carry no env tag: with a concrete env filter active the freshly
    // imported server would be invisible in the list, so reset the filter to "all".
    const QString envFilter = m_settings->serversEnvFilter();
    if (!envFilter.isEmpty() && envFilter != QStringLiteral("all")) {
        m_settings->setServersEnvFilter(QStringLiteral("all"));
    }
    // same for the subscription selector: a share lands in the "Other" bucket
    const QString subscriptionFilter = m_settings->serversSubscriptionFilter();
    if (!subscriptionFilter.isEmpty() && subscriptionFilter != QStringLiteral("all")) {
        m_settings->setServersSubscriptionFilter(QStringLiteral("all"));
    }

    emit sharedConnectionImported(tr("%1 installed successfully.").arg(name), m_serversModel->getServersCount() - 1);
    return true;
}

void ApiConfigsController::shareConnection(int serverIndex, const QString &label)
{
    const auto serverConfig = m_serversModel->getServerConfig(serverIndex);
    const auto apiConfig = serverConfig.value(configKey::apiConfig).toObject();

    const QString connectionUuid = apiConfig.value(QStringLiteral("connection_uuid")).toString();
    const QString nodeId = apiConfig.value(QStringLiteral("node_id")).toString();
    if (connectionUuid.isEmpty() || nodeId.isEmpty()) {
        qWarning() << "[SHARE] server has no connection_uuid/node_id, cannot be shared, serverIndex:" << serverIndex;
        emit errorOccurred(ErrorCode::ApiConfigEmptyError);
        return;
    }

    QJsonObject authData = apiConfig.value(configKey::authData).toObject();
    if (authData.isEmpty()) {
        authData = serverConfig.value(configKey::authData).toObject();
    }
    // Ensure we always send api_key for the new AGW endpoints.
    if (!authData.contains(apiDefs::key::apiKey) && authData.contains(apiDefs::key::id)) {
        authData[apiDefs::key::apiKey] = authData.value(apiDefs::key::id);
    }
    if (!authData.contains(apiDefs::key::apiKey)) {
        qWarning() << "[SHARE] server has no api_key, cannot be shared, serverIndex:" << serverIndex;
        emit errorOccurred(ErrorCode::ApiConfigEmptyError);
        return;
    }

    GatewayRequestData gatewayRequestData { QSysInfo::productType(),
                                            QString(APP_VERSION),
                                            m_settings->getAppLanguage().name().split("_").first(),
                                            m_settings->getInstallationUuid(true),
                                            apiConfig.value(configKey::userCountryCode).toString(),
                                            apiConfig.value(configKey::serverCountryCode).toString(),
                                            apiConfig.value(configKey::serviceType).toString(),
                                            apiConfig.value(configKey::serviceProtocol).toString(),
                                            authData };

    QJsonObject apiPayload = gatewayRequestData.toJsonObject();
    apiPayload[QStringLiteral("connection_uuid")] = connectionUuid;
    apiPayload[QStringLiteral("node_id")] = nodeId;
    apiPayload[QStringLiteral("label")] = label;

    bool isTestPurchase = apiConfig.value(apiDefs::key::isTestPurchase).toBool(false);
    QByteArray responseBody;
    ErrorCode errorCode = executeRequest(QString("%1v1/share"), apiPayload, responseBody, isTestPurchase);
    if (errorCode != ErrorCode::NoError) {
        emit errorOccurred(errorCode);
        return;
    }

    const QJsonObject responseObject = QJsonDocument::fromJson(responseBody).object();
    emit connectionShareCreated(responseObject.value(QStringLiteral("share_url")).toString(),
                                responseObject.value(QStringLiteral("share_token")).toString());
}

void ApiConfigsController::listShares()
{
    const QString subscriptionId = resolveSubscriptionId();
    if (subscriptionId.isEmpty()) {
        qWarning() << "[SHARE] no subscription id, cannot list shares";
        emit errorOccurred(ErrorCode::ApiConfigEmptyError);
        return;
    }

    QJsonObject authData;
    authData[apiDefs::key::apiKey] = subscriptionId;
    authData[apiDefs::key::id] = subscriptionId;

    GatewayRequestData gatewayRequestData { QSysInfo::productType(),
                                            QString(APP_VERSION),
                                            m_settings->getAppLanguage().name().split("_").first(),
                                            m_settings->getInstallationUuid(true),
                                            "",
                                            "",
                                            "",
                                            "",
                                            authData };

    QByteArray responseBody;
    ErrorCode errorCode = executeRequest(QString("%1v1/shares"), gatewayRequestData.toJsonObject(), responseBody);
    if (errorCode != ErrorCode::NoError) {
        emit errorOccurred(errorCode);
        return;
    }

    emit sharesListed(QJsonDocument::fromJson(responseBody).object().value(QStringLiteral("shares")).toArray());
}

void ApiConfigsController::revokeShare(const QString &shareToken)
{
    const QString subscriptionId = resolveSubscriptionId();
    if (subscriptionId.isEmpty()) {
        qWarning() << "[SHARE] no subscription id, cannot revoke a share";
        emit errorOccurred(ErrorCode::ApiConfigEmptyError);
        return;
    }

    QJsonObject authData;
    authData[apiDefs::key::apiKey] = subscriptionId;
    authData[apiDefs::key::id] = subscriptionId;

    GatewayRequestData gatewayRequestData { QSysInfo::productType(),
                                            QString(APP_VERSION),
                                            m_settings->getAppLanguage().name().split("_").first(),
                                            m_settings->getInstallationUuid(true),
                                            "",
                                            "",
                                            "",
                                            "",
                                            authData };

    QJsonObject apiPayload = gatewayRequestData.toJsonObject();
    apiPayload[QStringLiteral("share_token")] = shareToken;

    QByteArray responseBody;
    ErrorCode errorCode = executeRequest(QString("%1v1/share/revoke"), apiPayload, responseBody);
    // per spec, 404 (share_not_found / already revoked) is treated as success
    if (errorCode != ErrorCode::NoError && errorCode != ErrorCode::ApiNotFoundError) {
        emit errorOccurred(errorCode);
        return;
    }

    emit shareRevoked(shareToken);
}

void ApiConfigsController::refreshSubscriptionConfigs()
{
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    if (now - m_settings->lastSubscriptionRefresh() < 3 * 60 * 60) {
        return;
    }
    if (resolveSubscriptionId().isEmpty()) {
        return;
    }
    m_settings->setLastSubscriptionRefresh(now);
    qDebug() << "[SUBSCRIPTION] background reload";
    reloadSubscriptionConfigs(true);
}

void ApiConfigsController::checkCatalogVersion()
{
    if (!m_settings->isAutoServerListUpdateEnabled()) {
        return;
    }
    if (resolveSubscriptionId().isEmpty()) {
        return;
    }

    // plain public GET — the gateway encryption layer is for POST payloads
    QNetworkRequest request(QUrl(m_settings->getGatewayEndpoint() + QStringLiteral("v1/catalog/version")));
    request.setTransferTimeout(apiDefs::requestTimeoutMsecs);
    QNetworkReply *reply = m_networkManager.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            return;
        }
        const QJsonObject root = QJsonDocument::fromJson(reply->readAll()).object();
        const QString version = root.value(QStringLiteral("response")).toObject()
                                        .value(QStringLiteral("version")).toString();
        if (version.isEmpty()) {
            return;
        }
        const QString known = m_settings->lastCatalogVersion();
        if (known.isEmpty()) {
            // first poll after install/update: seed without a reload — the
            // regular import flow already fetched fresh configs
            m_settings->setLastCatalogVersion(version);
            return;
        }
        if (version == known) {
            return;
        }
        qDebug() << "[SUBSCRIPTION] catalog changed, background reload";
        m_pendingCatalogVersion = version;
        reloadSubscriptionConfigs(true);
    });
}

bool ApiConfigsController::updateServiceFromTelegram(const int serverIndex)
{
#ifdef Q_OS_IOS
    IosController::Instance()->requestInetAccess();
    QThread::msleep(10);
#endif

    GatewayController gatewayController(m_settings->getGatewayEndpoint(), m_settings->isDevGatewayEnv(), apiDefs::requestTimeoutMsecs,
                                        m_settings->isStrictKillSwitchEnabled(), nullptr, m_settings->getGatewayEndpointFallback());

    auto serverConfig = m_serversModel->getServerConfig(serverIndex);
    auto installationUuid = m_settings->getInstallationUuid(true);

    QString serviceProtocol = serverConfig.value(configKey::protocol).toString();
    ProtocolData protocolData = generateProtocolData(serviceProtocol);

    QJsonObject apiPayload;
    appendProtocolDataToApiPayload(serviceProtocol, protocolData, apiPayload);
    apiPayload[configKey::uuid] = installationUuid;
    apiPayload[configKey::osVersion] = QSysInfo::productType();
    apiPayload[configKey::appVersion] = QString(APP_VERSION);
    apiPayload[configKey::accessToken] = serverConfig.value(configKey::accessToken).toString();
    apiPayload[configKey::apiEndpoint] = serverConfig.value(configKey::apiEndpoint).toString();

    QByteArray responseBody;
    ErrorCode errorCode = gatewayController.post(QString("%1v1/proxy_config"), apiPayload, responseBody);

    if (errorCode == ErrorCode::NoError) {
        errorCode = fillServerConfig(serviceProtocol, protocolData, responseBody, serverConfig);
        if (errorCode != ErrorCode::NoError) {
            emit errorOccurred(errorCode);
            return false;
        }

        m_serversModel->editServer(serverConfig, serverIndex);
        emit updateServerFromApiFinished();
        return true;
    } else {
        emit errorOccurred(errorCode);
        return false;
    }
}

bool ApiConfigsController::deactivateDevice(const bool isRemoveEvent)
{
    auto serverIndex = m_serversModel->getProcessedServerIndex();
    auto serverConfigObject = m_serversModel->getServerConfig(serverIndex);
    auto apiConfigObject = serverConfigObject.value(configKey::apiConfig).toObject();

    if (!apiUtils::isPremiumServer(serverConfigObject)) {
        return true;
    }

    GatewayRequestData gatewayRequestData { QSysInfo::productType(),
                                            QString(APP_VERSION),
                                            m_settings->getAppLanguage().name().split("_").first(),
                                            m_settings->getInstallationUuid(true),
                                            apiConfigObject.value(configKey::userCountryCode).toString(),
                                            apiConfigObject.value(configKey::serverCountryCode).toString(),
                                            apiConfigObject.value(configKey::serviceType).toString(),
                                            "",
                                            serverConfigObject.value(configKey::authData).toObject() };

    QJsonObject apiPayload = gatewayRequestData.toJsonObject();
    bool isTestPurchase = apiConfigObject.value(apiDefs::key::isTestPurchase).toBool(false);
    QByteArray responseBody;
    ErrorCode errorCode = executeRequest(QString("%1v1/revoke_config"), apiPayload, responseBody, isTestPurchase);

    if (errorCode != ErrorCode::NoError && errorCode != ErrorCode::ApiNotFoundError) {
        emit errorOccurred(errorCode);
        return false;
    }

    serverConfigObject.remove(config_key::containers);
    m_serversModel->editServer(serverConfigObject, serverIndex);

    return true;
}

bool ApiConfigsController::deactivateExternalDevice(const QString &uuid, const QString &serverCountryCode)
{
    auto serverIndex = m_serversModel->getProcessedServerIndex();
    auto serverConfigObject = m_serversModel->getServerConfig(serverIndex);
    auto apiConfigObject = serverConfigObject.value(configKey::apiConfig).toObject();

    if (!apiUtils::isPremiumServer(serverConfigObject)) {
        return true;
    }

    GatewayRequestData gatewayRequestData { QSysInfo::productType(),
                                            QString(APP_VERSION),
                                            m_settings->getAppLanguage().name().split("_").first(),
                                            uuid,
                                            apiConfigObject.value(configKey::userCountryCode).toString(),
                                            serverCountryCode,
                                            apiConfigObject.value(configKey::serviceType).toString(),
                                            "",
                                            serverConfigObject.value(configKey::authData).toObject() };

    QJsonObject apiPayload = gatewayRequestData.toJsonObject();
    bool isTestPurchase = apiConfigObject.value(apiDefs::key::isTestPurchase).toBool(false);
    QByteArray responseBody;
    ErrorCode errorCode = executeRequest(QString("%1v1/revoke_config"), apiPayload, responseBody, isTestPurchase);
    if (errorCode != ErrorCode::NoError && errorCode != ErrorCode::ApiNotFoundError) {
        emit errorOccurred(errorCode);
        return false;
    }

    if (uuid == m_settings->getInstallationUuid(true)) {
        serverConfigObject.remove(config_key::containers);
        m_serversModel->editServer(serverConfigObject, serverIndex);
    }

    return true;
}

bool ApiConfigsController::isConfigValid()
{
    int serverIndex = m_serversModel->getDefaultServerIndex();
    QJsonObject serverConfigObject = m_serversModel->getServerConfig(serverIndex);
    auto configSource = apiUtils::getConfigSource(serverConfigObject);

    qDebug().noquote() << "[IS CONFIG VALID] serverIndex:" << serverIndex
                       << "configSource:" << static_cast<int>(configSource)
                       << "configVersion:" << serverConfigObject.value("config_version").toInt()
                       << "hasInstalledContainers:" << m_serversModel->data(serverIndex, ServersModel::Roles::HasInstalledContainers).toBool()
                       << "hasUsableConfig:" << m_serversModel->serverHasUsableConfig(serverIndex)
                       << "apiConfig keys:" << serverConfigObject.value(configKey::apiConfig).toObject().keys()
                       << "authData keys:" << serverConfigObject.value(configKey::authData).toObject().keys();

    if (configSource == apiDefs::ConfigSource::Telegram
        && !m_serversModel->data(serverIndex, ServersModel::Roles::HasInstalledContainers).toBool()) {
        m_serversModel->removeApiConfig(serverIndex);
        return updateServiceFromTelegram(serverIndex);
    }

    if (configSource == apiDefs::ConfigSource::AmneziaGateway) {
        if (m_serversModel->serverHasUsableConfig(serverIndex)) {
            return true;
        }
        qDebug() << "[IS CONFIG VALID] no local gateway config — skip fetch, ask the user to reload";
        emit errorOccurred(ErrorCode::ApiLocalConfigMissingError);
        return false;
    }

    if (configSource && m_serversModel->isApiKeyExpired(serverIndex)) {
        qDebug() << "[IS CONFIG VALID] updating by expires_at event";
        m_serversModel->removeApiConfig(serverIndex);
        return updateServiceFromTelegram(serverIndex);
    }
    return true;
}

void ApiConfigsController::setCurrentProtocol(const QString &protocolName)
{
    auto serverIndex = m_serversModel->getProcessedServerIndex();
    auto serverConfigObject = m_serversModel->getServerConfig(serverIndex);
    auto apiConfigObject = serverConfigObject.value(configKey::apiConfig).toObject();

    apiConfigObject[configKey::serviceProtocol] = protocolName;

    serverConfigObject.insert(configKey::apiConfig, apiConfigObject);

    m_serversModel->editServer(serverConfigObject, serverIndex);
}

bool ApiConfigsController::isVlessProtocol()
{
    auto serverIndex = m_serversModel->getProcessedServerIndex();
    auto serverConfigObject = m_serversModel->getServerConfig(serverIndex);
    auto apiConfigObject = serverConfigObject.value(configKey::apiConfig).toObject();

    if (apiConfigObject[configKey::serviceProtocol].toString() == "vless") {
        return true;
    }
    return false;
}

bool ApiConfigsController::isAwgProtocol()
{
    auto serverIndex = m_serversModel->getProcessedServerIndex();
    auto serverConfigObject = m_serversModel->getServerConfig(serverIndex);
    auto apiConfigObject = serverConfigObject.value(configKey::apiConfig).toObject();

    return canonicalServiceProtocol(apiConfigObject[configKey::serviceProtocol].toString()) == "awg";
}

QString ApiConfigsController::getCurrentServerConfigJson()
{
    return serverConfigJsonForIndex(m_serversModel->getProcessedServerIndex());
}

QString ApiConfigsController::serverConfigJsonForIndex(const int serverIndex)
{
    auto serverConfig = m_serversModel->getServerConfig(serverIndex);
    return QString(QJsonDocument(serverConfig).toJson(QJsonDocument::Indented));
}

QString ApiConfigsController::getCurrentServerConfigIni()
{
    return serverConfigIniForIndex(m_serversModel->getProcessedServerIndex());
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

QString ApiConfigsController::getCurrentServerTunnelParams()
{
    auto serverConfig = m_serversModel->getServerConfig(m_serversModel->getProcessedServerIndex());
    auto apiConfig = serverConfig.value(configKey::apiConfig).toObject();
    auto containers = serverConfig.value(config_key::containers).toArray();

    QJsonObject result;
    result["name"] = serverConfig.value(config_key::name);
    result["hostName"] = serverConfig.value(config_key::hostName);
    result["defaultContainer"] = serverConfig.value(config_key::defaultContainer);
    result["serviceProtocol"] = apiConfig.value(configKey::serviceProtocol);
    result["userCountryCode"] = apiConfig.value(configKey::userCountryCode);
    result["serverCountryCode"] = apiConfig.value(configKey::serverCountryCode);
    result["dns1"] = serverConfig.value(config_key::dns1);
    result["dns2"] = serverConfig.value(config_key::dns2);

    if (!containers.isEmpty()) {
        auto containerObj = containers.at(0).toObject();
        auto containerType = ContainerProps::containerFromString(containerObj.value(config_key::container).toString());
        QString containerName = ContainerProps::containerTypeToString(containerType);
        auto protocolConfig = containerObj.value(containerName).toObject();
        auto lastConfig = QJsonDocument::fromJson(protocolConfig.value(config_key::last_config).toString().toUtf8()).object();

        result["mtu"] = lastConfig.value(config_key::mtu);
        result["client_ip"] = lastConfig.value(config_key::client_ip);

        QJsonObject keys;
        keys["client_priv_key"] = lastConfig.value(config_key::client_priv_key);
        keys["client_pub_key"] = lastConfig.value(config_key::client_pub_key);
        keys["server_pub_key"] = lastConfig.value(config_key::server_pub_key);
        keys["psk_key"] = lastConfig.value(config_key::psk_key);
        result["keys"] = keys;

        QJsonObject awgParams;
        awgParams["Jc"] = lastConfig.value(config_key::junkPacketCount);
        awgParams["Jmin"] = lastConfig.value(config_key::junkPacketMinSize);
        awgParams["Jmax"] = lastConfig.value(config_key::junkPacketMaxSize);
        awgParams["S1"] = lastConfig.value(config_key::initPacketJunkSize);
        awgParams["S2"] = lastConfig.value(config_key::responsePacketJunkSize);
        awgParams["S3"] = lastConfig.value(config_key::cookieReplyPacketJunkSize);
        awgParams["S4"] = lastConfig.value(config_key::transportPacketJunkSize);
        awgParams["H1"] = lastConfig.value(config_key::initPacketMagicHeader);
        awgParams["H2"] = lastConfig.value(config_key::responsePacketMagicHeader);
        awgParams["H3"] = lastConfig.value(config_key::underloadPacketMagicHeader);
        awgParams["H4"] = lastConfig.value(config_key::transportPacketMagicHeader);
        awgParams["HeaderProtectionKey"] = lastConfig.value(config_key::headerProtectionKey);
        awgParams["ContentPaddingAddition"] = lastConfig.value(config_key::contentPaddingAddition);
        awgParams["RekeyAfterTime"] = lastConfig.value(config_key::rekeyAfterTime);
        awgParams["RekeyTimeout"] = lastConfig.value(config_key::rekeyTimeout);
        awgParams["RejectAfterTime"] = lastConfig.value(config_key::rejectAfterTime);
        awgParams["KeepaliveTimeout"] = lastConfig.value(config_key::keepaliveTimeout);
        awgParams["MaxHandshakeAttempts"] = lastConfig.value(config_key::maxHandshakeAttempts);
        result["awgParams"] = awgParams;

        if (containerType == DockerContainer::Awg || containerType == DockerContainer::Awg2) {
            QString port = protocolConfig.value(config_key::port).toString();
            if (port.isEmpty()) {
                port = lastConfig.value(config_key::port).toString();
            }
            if (port.isEmpty()) {
                // The raw wg-quick INI is the authoritative source for the endpoint/port.
                const QString iniConfig = protocolConfig.value(config_key::config).toString();
                const QRegularExpression endpointRe("Endpoint\\s*=\\s*([^\\s:]+):(\\d+)");
                const auto match = endpointRe.match(iniConfig);
                if (match.hasMatch()) {
                    port = match.captured(2);
                }
            }
            if (port.isEmpty()) {
                port = protocols::awg::defaultPort;
            }
            result["endpoint"] = QString("%1:%2").arg(serverConfig.value(config_key::hostName).toString(), port);
        }
    }

    return QString(QJsonDocument(result).toJson(QJsonDocument::Indented));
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

void ApiConfigsController::fetchSubscriptionConfigs(const QString &subscriptionId, bool shared)
{
    if (QThread::currentThread() != this->thread()) {
        QMetaObject::invokeMethod(this, [this, subscriptionId, shared]() { fetchSubscriptionConfigs(subscriptionId, shared); }, Qt::QueuedConnection);
        return;
    }

    fetchSubscriptionConfigsAsync(subscriptionId, [this](bool success) { emit fetchSubscriptionConfigsFinished(success); }, true, shared);
}

void ApiConfigsController::fetchSubscriptionConfigsAsync(const QString &subscriptionId, const std::function<void(bool)> &callback,
                                                          bool reportErrors, bool shared)
{
    m_subscriptionConfigs = QJsonArray();
    m_subscriptionConfigFailures.clear();
    emit subscriptionConfigsChanged();

    fetchSubscriptionFeed(subscriptionId, [this, callback](bool success, const QJsonArray &configs, const QStringList &failures) {
        m_subscriptionConfigs = configs;
        m_subscriptionConfigFailures = failures;
        finalizeSubscriptionConfigs();
        qDebug() << "[SUBSCRIPTION] fetch done, success:" << success << "configs:" << m_subscriptionConfigs.size()
                 << "failed:" << m_subscriptionConfigFailures.size();
        callback(success);
    }, reportErrors, shared);
}

void ApiConfigsController::fetchSubscriptionFeed(const QString &subscriptionId,
                                                 const std::function<void(bool, const QJsonArray &, const QStringList &)> &callback,
                                                 bool reportErrors, bool shared)
{
    qDebug() << "[SUBSCRIPTION] fetching configs for" << subscriptionId;

    // per-fetch buffers: never mix result state of different subscriptions, so a
    // failure of one can neither corrupt nor block the others
    auto outFailures = QSharedPointer<QStringList>::create();

    // A shared subscription authenticates by its share token; the backend then
    // scopes /v1/services to the shared region and returns one entry per server.
    QJsonObject authData;
    if (shared) {
        authData[QStringLiteral("share_token")] = subscriptionId;
    } else {
        authData[apiDefs::key::apiKey] = subscriptionId;
        authData[apiDefs::key::id] = subscriptionId;
    }

    QJsonObject servicesPayload;
    servicesPayload[configKey::osVersion] = QSysInfo::productType();
    servicesPayload[apiDefs::key::appLanguage] = m_settings->getAppLanguage().name().split("_").first();
    servicesPayload[configKey::authData] = authData;

    auto gatewayController = QSharedPointer<GatewayController>::create(m_settings->getGatewayEndpoint(), false,
                                                                       apiDefs::requestTimeoutMsecs, false, nullptr,
                                                                       m_settings->getGatewayEndpointFallback());
    auto servicesFuture = gatewayController->postAsync(QString("%1v1/services"), servicesPayload);
    servicesFuture.then(this, [this, gatewayController, authData, subscriptionId, outFailures, callback, reportErrors, shared](QPair<ErrorCode, QByteArray> servicesResult) {
        const auto [errorCode, servicesResponse] = servicesResult;
        if (errorCode != ErrorCode::NoError) {
            qWarning() << "[SUBSCRIPTION] failed to fetch services:" << static_cast<int>(errorCode);
            if (reportErrors) {
                emit errorOccurred(errorCode);
            }
            callback(false, QJsonArray(), QStringList());
            return;
        }

        QJsonObject servicesData = QJsonDocument::fromJson(servicesResponse).object();
        qDebug().noquote() << "[SUBSCRIPTION] /v1/services response:" << QJsonDocument(servicesData).toJson(QJsonDocument::Compact);

        QJsonArray services = servicesData.value(configKey::services).toArray();
        if (services.isEmpty()) {
            qWarning() << "[SUBSCRIPTION] no services found";
            if (reportErrors) {
                emit errorOccurred(ErrorCode::ApiConfigEmptyError);
            }
            callback(false, QJsonArray(), QStringList());
            return;
        }

        const QString userCountryCode = servicesData.value(configKey::userCountryCode).toString();

        struct ConfigWorkItem
        {
            QJsonObject serviceObject;
            QJsonObject connectionObject;
        };
        auto workItems = QSharedPointer<QList<ConfigWorkItem>>::create();
        for (const auto &service : services) {
            QJsonObject serviceObject = service.toObject();

            auto connections = serviceObject.value("connections").toArray();
            if (connections.isEmpty()) {
                auto availableCountries = serviceObject.value(configKey::availableCountries).toArray();
                for (const auto &country : availableCountries) {
                    connections.append(country.toObject());
                }
            }
            if (connections.isEmpty()) {
                connections.append(QJsonObject {
                    { configKey::countryCode, userCountryCode },
                    { "connection_uuid", "" },
                    { "connection_label", "" }
                });
            }
            for (const auto &connection : connections) {
                workItems->append({ serviceObject, connection.toObject() });
            }
        }

        // only this subscription's servers are candidates for the "config_rev
        // unchanged" reuse: identical connection_id/node_id in another subscription
        // must never be picked up here
        QHash<QString, QJsonObject> storedByKey;
        for (int i = 0; i < m_serversModel->getServersCount(); ++i) {
            const QJsonObject server = m_serversModel->getServerConfig(i);
            // Shared subscriptions are keyed by a token, not by a subscription
            // uuid: skip the rev-reuse cache and always fetch fresh configs.
            if (shared || subscriptionIdForServer(server) != subscriptionId) {
                continue;
            }
            const QJsonObject apiConfig = server.value(configKey::apiConfig).toObject();
            const QString connectionUuid = apiConfig.value(QStringLiteral("connection_uuid")).toString();
            if (connectionUuid.isEmpty()) {
                continue;
            }
            const QString key = connectionUuid + QLatin1Char('|') + apiConfig.value(QStringLiteral("node_id")).toString();
            if (!storedByKey.contains(key)) {
                storedByKey.insert(key, server);
            }
        }

        auto decorate = [authData, this](QJsonObject serverConfig, const QJsonObject &serviceObject, const QJsonObject &connectionObject,
                                   const QString &configRev) {
            const QString serviceType = serviceObject.value(configKey::serviceType).toString();
            const QString serviceProtocol = serviceObject.value(configKey::serviceProtocol).toString();
            const QString serverCountryCode = connectionObject.value(configKey::countryCode).toString();
            const QString connectionUuid = connectionObject.value(QStringLiteral("connection_uuid")).toString();
            const QString nodeId = connectionObject.value(QStringLiteral("node_id")).toString();
            QString connectionLabel = connectionObject.value(QStringLiteral("connection_label")).toString();

            serverConfig.insert(configKey::authData, authData);

            QJsonObject apiConfig = serverConfig.value(configKey::apiConfig).toObject();
            apiConfig.insert(configKey::userCountryCode, serverCountryCode);
            apiConfig.insert(configKey::serviceType, serviceType);
            // Prefer the connection's own protocol from /v1/services (accurate since gateway v0.6.10),
            // then the gateway's api_config.service_protocol, then the service card protocol.
            const QString connectionProtocolRaw = connectionObject.value("service_protocol").toString();
            const QString connectionProtocol = canonicalServiceProtocol(connectionProtocolRaw);
            // Wire-compatible variant tags (e.g. AmneziaWgMobile) use the canonical protocol
            // for logic, but the UI shows the backend's own tag so users can tell them apart.
            const QString protocolVariant = connectionProtocolRaw.compare(connectionProtocol, Qt::CaseInsensitive) != 0
                    ? serviceProtocolDisplayName(connectionProtocolRaw) : QString();
            if (!connectionProtocolRaw.isEmpty()) {
                // store the RAW tag: API requests must echo exactly what the backend
                // issued (the mobile config is selected by this value), logic
                // canonicalizes on read
                apiConfig.insert(configKey::serviceProtocol, connectionProtocolRaw);
            } else if (apiConfig.value(configKey::serviceProtocol).toString().isEmpty()) {
                apiConfig.insert(configKey::serviceProtocol, serviceProtocol);
            }
            // Node environment from /v1/services (dev, wl, ru, experimental, production, custom<name>; empty for the placeholder)
            apiConfig.insert("env", connectionObject.value("env").toString());
            apiConfig.insert(configKey::authData, authData);
            apiConfig.insert("connection_uuid", connectionUuid);
            apiConfig.insert("node_id", nodeId);
            if (!configRev.isEmpty()) {
                apiConfig.insert(QStringLiteral("config_rev"), configRev);
            }
            serverConfig.insert(configKey::apiConfig, apiConfig);
            serverConfig.insert(configKey::authData, authData);

            const QString hostName = serverConfig.value(config_key::hostName).toString();
            const QString protocolName = apiConfig.value(configKey::serviceProtocol).toString(serviceProtocol).toUpper();
            QString displayLabel = connectionLabel;
            displayLabel.remove(QChar(0x200D)).replace("<200d>", "");

            // connection_label comes as "<name> · <protocol details>" (e.g. "Suomi · AmneziaWG",
            // "Czech Republic Fast · VLESS TCP Reality"): keep only the name in the title and
            // move the protocol details to the small description line.
            QString name = displayLabel;
            QString protocolDetails;
            const int separatorPos = displayLabel.indexOf(QStringLiteral(" · "));
            if (separatorPos > 0) {
                name = displayLabel.left(separatorPos);
                protocolDetails = displayLabel.mid(separatorPos + 3);
            }
            if (name.isEmpty()) {
                name = QString("reelsoprovod %1 %2").arg(serverCountryCode.toUpper(), protocolName);
            }
            // Optional pool-based localization: the node advertises a pool name
            // plus per-language translations. Prefer the current UI language,
            // then the raw pool, and only then the name parsed from
            // connection_label (old behavior). A user rename applied later
            // (nameOverriddenByUser) always wins; the VPN config and keys are
            // untouched — only the display name changes.
            const QString pool = connectionObject.value(QStringLiteral("pool")).toString();
            const QJsonObject poolTranslation = connectionObject.value(QStringLiteral("pool_translation")).toObject();
            const QString poolName = ServersModel::localizedPoolName(pool, poolTranslation, m_settings->getAppLanguage());
            if (!poolName.isEmpty()) {
                name = poolName;
            }
            if (protocolDetails.isEmpty() || !protocolVariant.isEmpty()) {
                protocolDetails = protocolVariant.isEmpty() ? protocolName : protocolVariant;
            }

            serverConfig[config_key::name] = name;
            serverConfig[config_key::description] = QString("%1 · %2").arg(protocolDetails, hostName);

            QJsonObject displayInfo;
            displayInfo["countryCode"] = serverCountryCode.toUpper();
            displayInfo["countryName"] = connectionObject.value(configKey::countryCode).toString().toUpper();
            displayInfo["protocol"] = protocolVariant.isEmpty() ? protocolName : protocolVariant;
            displayInfo["hostName"] = hostName;
            displayInfo["serviceName"] = serviceObject.value("service_info").toObject().value("name").toString();
            displayInfo["connectionUuid"] = connectionUuid;
            displayInfo["connectionLabel"] = displayLabel;
            // kept so NameRole can re-localize the title when the UI language
            // changes without re-fetching the subscription feed
            displayInfo["pool"] = pool;
            displayInfo["poolTranslation"] = poolTranslation;
            serverConfig["displayInfo"] = displayInfo;
            return serverConfig;
        };

        struct ConfigSlot
        {
            bool ok = false;
            QJsonObject serverConfig;
        };
        auto configSlots = QSharedPointer<QList<ConfigSlot>>::create();
        auto pending = QSharedPointer<int>::create(0);
        auto skipped = QSharedPointer<int>::create(0);
        configSlots->reserve(workItems->size());
        for (const auto &item : *workItems) {
            const QString connectionUuid = item.connectionObject.value(QStringLiteral("connection_uuid")).toString();
            const QString nodeId = item.connectionObject.value(QStringLiteral("node_id")).toString();
            const QString incomingRev = item.connectionObject.value(QStringLiteral("config_rev")).toString();
            const QString key = connectionUuid + QLatin1Char('|') + nodeId;
            const QJsonObject stored = storedByKey.value(key);
            const QString storedRev = stored.value(configKey::apiConfig).toObject().value(QStringLiteral("config_rev")).toString();
            const bool storedUsable = !stored.value(config_key::hostName).toString().isEmpty()
                    && !stored.value(config_key::containers).toArray().isEmpty();
            ConfigSlot slot;
            if (storedUsable && !connectionUuid.isEmpty() && !incomingRev.isEmpty() && incomingRev == storedRev) {
                slot.ok = true;
                slot.serverConfig = decorate(stored, item.serviceObject, item.connectionObject, incomingRev);
                ++*skipped;
                qDebug() << "[SUBSCRIPTION] config rev unchanged, skip" << key;
            } else {
                ++*pending;
            }
            configSlots->append(slot);
        }

        auto anySuccess = QSharedPointer<bool>::create(*skipped > 0);
        auto inFlight = QSharedPointer<int>::create(0);
        auto nextIndex = QSharedPointer<int>::create(0);
        auto pumping = QSharedPointer<bool>::create(false);
        auto finished = QSharedPointer<bool>::create(false);
        auto pump = QSharedPointer<std::function<void()>>::create();
        *pump = [this, pump, workItems, configSlots, pending, skipped, inFlight, nextIndex, pumping, finished, anySuccess, authData,
                 userCountryCode, subscriptionId, outFailures, callback, decorate]() {
            if (*pumping || *finished) {
                return;
            }
            *pumping = true;
            constexpr int kFetchConcurrency = 4;
            while (*inFlight < kFetchConcurrency && *nextIndex < workItems->size()) {
                const int index = (*nextIndex)++;
                if (configSlots->at(index).ok) {
                    continue;
                }

                const ConfigWorkItem item = workItems->at(index);
                const QJsonObject serviceObject = item.serviceObject;
                const QJsonObject connectionObject = item.connectionObject;
                const QString serviceType = serviceObject.value(configKey::serviceType).toString();
                const QString serviceProtocol = serviceObject.value(configKey::serviceProtocol).toString();
                // The connection's own protocol decides what config we ask for.
                // A shared subscription (frkn://sub/shared/<token>) answers
                // /v1/services with ONE service carrying vless, hysteria2 and
                // awg-mobile connections side by side; taking the service-level
                // protocol asked the backend for a vless config for every one of
                // them, so the AWG/hysteria2 cards never materialised and the
                // recipient saw only the protocol the service happened to name.
                const QString connectionProtocolRaw =
                        connectionObject.value(QStringLiteral("service_protocol")).toString();
                const QString protocolForRequest = connectionProtocolRaw.isEmpty()
                        ? serviceProtocol
                        : connectionProtocolRaw;
                const QString serverCountryCode = connectionObject.value(configKey::countryCode).toString();
                const QString connectionUuid = connectionObject.value(QStringLiteral("connection_uuid")).toString();
                const QString connectionLabel = connectionObject.value(QStringLiteral("connection_label")).toString();
                // node_id pins the exact node (gateway v0.6.19+): connection_uuid alone is
                // shared by all nodes of one (env, protocol) group
                const QString nodeId = connectionObject.value(QStringLiteral("node_id")).toString();
                const QString servicesRev = connectionObject.value(QStringLiteral("config_rev")).toString();

                qDebug().noquote() << "[SUBSCRIPTION] connection:"
                                   << "protocol=" << protocolForRequest
                                   << "country=" << serverCountryCode
                                   << "uuid=" << connectionUuid
                                   << "node=" << nodeId
                                   << "rev=" << servicesRev
                                   << "label=" << connectionLabel;

                ++*inFlight;
                const ProtocolData protocolData = generateProtocolData(protocolForRequest);
                GatewayRequestData gatewayRequestData { QSysInfo::productType(),
                                                        QString(APP_VERSION),
                                                        m_settings->getAppLanguage().name().split("_").first(),
                                                        m_settings->getInstallationUuid(true),
                                                        userCountryCode,
                                                        serverCountryCode,
                                                        serviceType,
                                                        protocolForRequest,
                                                        authData };

                QJsonObject apiPayload = gatewayRequestData.toJsonObject();
                if (!connectionUuid.isEmpty()) {
                    apiPayload["connection_id"] = connectionUuid;
                }
                if (!nodeId.isEmpty()) {
                    apiPayload["node_id"] = nodeId;
                }
                appendProtocolDataToApiPayload(protocolForRequest, protocolData, apiPayload);

                executeRequestAsync(QString("%1v1/config"), apiPayload, false,
                                    [pump, configSlots, pending, inFlight, anySuccess, skipped, decorate, outFailures, index, serviceObject,
                                     connectionObject, protocolForRequest, serverCountryCode, connectionUuid, nodeId,
                                     servicesRev, protocolData](ErrorCode errorCode, const QByteArray &responseBody) {
                    auto noteFailure = [outFailures, connectionUuid, nodeId]() {
                        const QString failureKey = connectionUuid + QLatin1Char('|') + nodeId;
                        if (!connectionUuid.isEmpty() && !outFailures->contains(failureKey)) {
                            outFailures->append(failureKey);
                        }
                    };
                    if (errorCode == ErrorCode::NoError) {
                        QJsonObject serverConfig;
                        errorCode = fillServerConfig(protocolForRequest, protocolData, responseBody, serverConfig);
                        if (errorCode != ErrorCode::NoError) {
                            qWarning() << "[SUBSCRIPTION] failed to fill config for" << protocolForRequest << serverCountryCode << ":"
                                       << static_cast<int>(errorCode);
                            noteFailure();
                        } else {
                            QString configRev = servicesRev;
                            const QString responseRev =
                                    QJsonDocument::fromJson(responseBody).object().value(QStringLiteral("config_rev")).toString();
                            if (!responseRev.isEmpty()) {
                                configRev = responseRev;
                            }
                            (*configSlots)[index].serverConfig = decorate(serverConfig, serviceObject, connectionObject, configRev);
                            (*configSlots)[index].ok = true;
                            *anySuccess = true;
                        }
                    } else if (errorCode == frkn::ErrorCode::ApiConfigDownloadError
                               || errorCode == frkn::ErrorCode::ApiConfigEmptyError) {
                        // The shard still advertises a protocol the api has no
                        // config for (vless on a shard without xray). That is a
                        // property of the shard, not a broken subscription:
                        // failing the whole reload over it left the user with an
                        // empty list instead of the configs that DO exist.
                        qWarning() << "[SUBSCRIPTION] no config for" << protocolForRequest << serverCountryCode
                                   << "(ret" << static_cast<int>(errorCode) << ") - skipped";
                        // Count it: the finish below treats "everything skipped,
                        // nothing failed" as a successful reload, and without
                        // this the counter stayed 0 and a shard without xray
                        // still stamped the subscription as "reload failed".
                        ++*skipped;
                    } else {
                        qWarning() << "[SUBSCRIPTION] failed to fetch config for" << protocolForRequest << serverCountryCode << ":"
                                   << static_cast<int>(errorCode);
                        noteFailure();
                    }
                    --*inFlight;
                    --*pending;
                    (*pump)();
                });
            }
            *pumping = false;

            if (!*finished && *pending == 0 && *inFlight == 0) {
                *finished = true;
                QJsonArray configs;
                for (const auto &slot : *configSlots) {
                    if (slot.ok) {
                        configs.append(slot.serverConfig);
                    }
                }
                qDebug() << "[SUBSCRIPTION] fetch done, subscription:" << subscriptionId << "success:" << *anySuccess
                         << "configs:" << configs.size() << "failed:" << outFailures->size() << "skipped:" << *skipped;
                // A shard that does not serve a protocol is not a broken
                // subscription: when everything was skipped and nothing failed,
                // the reload did its job (there was simply nothing to fetch on
                // the v1 plane). Failing here is what stamped the row "reload
                // failed" while its configs were fine.
                const bool allSkippedNoFailure = !*anySuccess && outFailures->isEmpty() && *skipped > 0;
                callback(*anySuccess || allSkippedNoFailure, configs, *outFailures);
            }
        };
        (*pump)();
    });
}

void ApiConfigsController::finalizeSubscriptionConfigs()
{
    m_subscriptionConfigs = applyDisplayIndexAndSort(m_subscriptionConfigs);
    emit subscriptionConfigsChanged();
}

QVariantList ApiConfigsController::getSubscriptionConfigs() const
{
    QVariantList list;
    for (const auto &config : m_subscriptionConfigs) {
        list.append(config.toObject().toVariantMap());
    }
    return list;
}

void ApiConfigsController::setLegacyFetchAllowed(std::function<bool(QString)> predicate)
{
    m_legacyFetchAllowed = std::move(predicate);
}

void ApiConfigsController::cancelSubscriptionReload()
{
    if (!m_subscriptionReloadRunning) {
        return;
    }
    m_subscriptionReloadCancelled->store(true);
    qDebug() << "[SUBSCRIPTION] reload cancelled by the user";
    // The reload flag is cleared here, not in the worker: whatever step is in
    // flight will see the flag and stop, and the queue must accept a new attempt
    // immediately instead of rejecting it as "already running".
    m_subscriptionReloadRunning = false;
    m_subscriptionReloadNotify = false;
    emit reloadSubscriptionConfigsFinished(false);
}

void ApiConfigsController::reloadSubscriptionConfigs(bool silent, const QString &subscriptionId)
{
    if (m_subscriptionReloadRunning) {
        if (!silent) {
            m_subscriptionReloadNotify = true;
        }
        qDebug() << "[SUBSCRIPTION] reload already running";
        return;
    }
    // A fresh reload starts un-cancelled: the flag belongs to one attempt.
    m_subscriptionReloadCancelled->store(false);

    // every FRKN subscription stored in the app, refreshed independently and
    // sequentially — a failure or an empty response of one must not delete or
    // block the others. With a subscription selected in the list only that one
    // is refetched: reloading all of them on a per-subscription filter wasted
    // traffic and made every other row flicker.
    QStringList subscriptionIds = subscriptionId.isEmpty()
                                                ? collectSubscriptionIds()
                                                : QStringList{ subscriptionId };

    if (subscriptionIds.isEmpty()) {
        qWarning() << "[SUBSCRIPTION] reload: no subscription id found";
        if (!silent) {
            emit reloadSubscriptionConfigsFinished(false);
        }
        return;
    }

    // One plane per subscription. A subscription whose v2 cards have already
    // arrived needs nothing from the legacy per-protocol endpoints: the card
    // carries the config, while the v1 fetch only walked protocols the shard
    // does not serve (`vless` 1100 x5, ~25 s on Android) and then reported the
    // whole reload as failed. v1 is asked only for subscriptions that have no
    // cards yet — the ones that have not been migrated to v2.
    if (m_legacyFetchAllowed) {
        QStringList legacyIds;
        for (const QString &id : subscriptionIds) {
            if (!m_legacyFetchAllowed(id)) {
                qDebug() << "[SUBSCRIPTION] v2 cards present for" << id << "- skipping the v1 fetch";
                continue;
            }
            legacyIds.append(id);
        }
        if (legacyIds.isEmpty()) {
            qDebug() << "[SUBSCRIPTION] reload: every subscription is served by v2 cards, nothing to fetch";
            m_settings->setAbsentSubscriptionNodes({});
            emit reloadSubscriptionConfigsFinished(true);
            return;
        }
        subscriptionIds = legacyIds;
    }

    m_subscriptionReloadRunning = true;
    m_subscriptionReloadNotify = !silent;

    // Remember the currently selected connection so the user doesn't end up with
    // "no server selected" after the reinstall (which used to dump them into the
    // legacy self-hosted setup wizard on the next connect attempt).
    QString prevConnectionUuid;
    QString prevNodeId;
    QString prevPool;
    QString prevProtocol;
    QString prevCountry;
    const int prevDefaultIndex = m_serversModel->getDefaultServerIndex();
    if (prevDefaultIndex >= 0 && prevDefaultIndex < m_serversModel->getServersCount()) {
        const QJsonObject prevConfig = m_serversModel->getServerConfig(prevDefaultIndex);
        const QJsonObject prevApiConfig = prevConfig.value(configKey::apiConfig).toObject();
        prevConnectionUuid = prevApiConfig.value(QStringLiteral("connection_uuid")).toString();
        prevNodeId = prevApiConfig.value(QStringLiteral("node_id")).toString();
        prevPool = prevConfig.value(QStringLiteral("displayInfo")).toObject()
                              .value(QStringLiteral("pool")).toString();
        prevProtocol = prevApiConfig.value(QStringLiteral("service_protocol")).toString();
        prevCountry = prevApiConfig.value(QStringLiteral("user_country_code")).toString();
    }

    auto remaining = QSharedPointer<QStringList>::create(subscriptionIds);
    auto anyFetched = QSharedPointer<bool>::create(false);
    auto step = QSharedPointer<std::function<void()>>::create();

    *step = [this, remaining, anyFetched, step, prevConnectionUuid, prevNodeId,
             prevPool, prevProtocol, prevCountry, prevDefaultIndex]() {
        if (remaining->isEmpty()) {
            // Restore the selection. Раньше совпадение искалось только по паре
            // connection_uuid + node_id, и если бэкенд пересобрал ноду, выбор
            // молча падал на индекс 0 — юзер видел «само переключилось» на
            // другой сервер (BelySlon/FK). Теперь идём по убыванию точности
            // и в последнюю очередь сохраняем прежнюю позицию.
            int newDefaultIndex = -1;
            int bestScore = 0;

            // An identity stored by the model is authoritative. A reload
            // reorders rows and the scoring below cannot match a peer card (it
            // has no connection_uuid), so without this a peer selection was
            // replaced by whatever now sits at the old index.
            newDefaultIndex = m_serversModel->rowIndexForDefaultIdentity();
            if (newDefaultIndex >= 0) {
                bestScore = 100;
            }

            // Источник истины — СОХРАНЁННЫЙ ВЫБОР ЮЗЕРА, а не прежний default:
            // default мог быть пересчитан прошлым обновлением, и тогда строка
            // «прыгала» (EST1 → FK) при каждом рефреше подписки.
            const QString selUuid = m_settings ? m_settings->selectedConnectionUuid() : QString();
            const QString selNode = m_settings ? m_settings->selectedNodeId() : QString();
            const QString selPool = m_settings ? m_settings->selectedPool() : QString();
            const QString selProto = m_settings ? m_settings->selectedProtocol() : QString();

            auto rowMatches = [this](const int i, const QString &uuid, const QString &node,
                                     const QString &pool, const QString &proto) {
                const QJsonObject config = m_serversModel->getServerConfig(i);
                const QJsonObject apiConfig = config.value(configKey::apiConfig).toObject();
                if (!uuid.isEmpty() && apiConfig.value(QStringLiteral("connection_uuid")).toString() != uuid) {
                    return false;
                }
                if (!node.isEmpty() && apiConfig.value(QStringLiteral("node_id")).toString() != node) {
                    return false;
                }
                if (!pool.isEmpty() && apiConfig.value(QStringLiteral("pool")).toString() != pool) {
                    return false;
                }
                if (!proto.isEmpty()
                    && apiConfig.value(QStringLiteral("service_protocol")).toString() != proto) {
                    return false;
                }
                return true;
            };

            for (int i = 0; i < m_serversModel->getServersCount() && newDefaultIndex < 0; ++i) {
                // 1) та же строка: соединение + нода
                if (!selUuid.isEmpty() && !selNode.isEmpty()
                    && rowMatches(i, selUuid, selNode, QString(), QString())) {
                    newDefaultIndex = i;
                    bestScore = 100;
                }
            }
            for (int i = 0; i < m_serversModel->getServersCount() && newDefaultIndex < 0; ++i) {
                // 2) пул: uuid стабилен, представительная нода меняется
                if (!selUuid.isEmpty() && !selPool.isEmpty()
                    && rowMatches(i, selUuid, QString(), selPool, selProto)) {
                    newDefaultIndex = i;
                    bestScore = 90;
                }
            }
            for (int i = 0; i < m_serversModel->getServersCount() && newDefaultIndex < 0; ++i) {
                // 3) подписку переимпортировали — uuid новый, пул и протокол те же
                if (!selPool.isEmpty() && rowMatches(i, QString(), QString(), selPool, selProto)) {
                    newDefaultIndex = i;
                    bestScore = 70;
                }
            }
            for (int i = 0; i < m_serversModel->getServersCount() && newDefaultIndex < 0; ++i) {
                // 4) сохранённого выбора нет — ведём себя как раньше, по прежнему default
                if (!prevConnectionUuid.isEmpty() && !prevNodeId.isEmpty()
                    && rowMatches(i, prevConnectionUuid, prevNodeId, QString(), QString())) {
                    newDefaultIndex = i;
                    bestScore = 50;
                }
            }
            if (newDefaultIndex < 0 && prevDefaultIndex >= 0
                && prevDefaultIndex < m_serversModel->getServersCount()) {
                newDefaultIndex = prevDefaultIndex;
            }
            if (newDefaultIndex < 0 && m_serversModel->getServersCount() > 0) {
                newDefaultIndex = 0;
            }
            if (newDefaultIndex >= 0) {
                if (newDefaultIndex != prevDefaultIndex) {
                    qDebug() << "[SUBSCRIPTION] selection restored by score" << bestScore
                             << "old" << prevDefaultIndex << "new" << newDefaultIndex;
                }
                m_serversModel->setDefaultServerIndex(newDefaultIndex);
            }

            const QStringList envs = m_serversModel->availableEnvs();
            QString env;
            if (envs.contains(QStringLiteral("premium"))) {
                env = QStringLiteral("premium");
            } else if (envs.contains(QStringLiteral("private"))) {
                env = QStringLiteral("private");
            }
            m_settings->setServersEnvFilter(env.isEmpty() ? QStringLiteral("all") : env);

            const QStringList protos = m_serversModel->availableProtocolsForEnv(env);
            QString proto = QStringLiteral("awg-mobile");
            if (!protos.contains(proto)) {
                if (protos.contains(QStringLiteral("amneziawgmobile"))) {
                    proto = QStringLiteral("amneziawgmobile");
                } else if (protos.contains(QStringLiteral("awg"))) {
                    proto = QStringLiteral("awg");
                } else if (!protos.isEmpty()) {
                    proto = protos.first();
                }
            }
            m_settings->setServersProtocolFilter(proto);

            if (!m_pendingCatalogVersion.isEmpty()) {
                m_settings->setLastCatalogVersion(m_pendingCatalogVersion);
                m_pendingCatalogVersion.clear();
            }

            const bool notify = m_subscriptionReloadNotify;
            m_subscriptionReloadRunning = false;
            m_subscriptionReloadNotify = false;
            if (*anyFetched) {
                m_settings->setAbsentSubscriptionNodes({});
                emit reloadSubscriptionConfigsFinished(true);
            } else if (notify) {
                emit reloadSubscriptionConfigsFinished(false);
            }
            return;
        }

        const QString subscriptionId = remaining->takeFirst();
        qDebug() << "[SUBSCRIPTION] refreshing subscription" << subscriptionId;
        fetchSubscriptionFeed(subscriptionId,
                              [this, subscriptionId, remaining, anyFetched, step](bool success, const QJsonArray &configs,
                                                                                  const QStringList &failures) {
            if (success) {
                *anyFetched = true;
                reconcileSubscription(subscriptionId, configs, failures);
            } else {
                // keep this subscription's previous configs untouched
                qWarning() << "[SUBSCRIPTION] reload failed for" << subscriptionId;
            }
            (*step)();
        },
                              false);
    };
    (*step)();
}

void ApiConfigsController::reconcileSubscription(const QString &subscriptionId, const QJsonArray &configs,
                                                 const QStringList &failures)
{
    const QJsonArray finalized = applyDisplayIndexAndSort(configs);

    QSet<QString> freshKeys;
    for (const auto &config : finalized) {
        const QJsonObject apiConfig = config.toObject().value(configKey::apiConfig).toObject();
        freshKeys.insert(apiConfig.value(QStringLiteral("connection_uuid")).toString() + QLatin1Char('|')
                         + apiConfig.value(QStringLiteral("node_id")).toString());
    }

    // delete only this subscription's records that really disappeared from its
    // response; failed entries keep their old config, foreign/share records and
    // records of other subscriptions are never touched
    for (int i = m_serversModel->getServersCount() - 1; i >= 0; --i) {
        const QJsonObject serverConfig = m_serversModel->getServerConfig(i);
        if (subscriptionIdForServer(serverConfig) != subscriptionId) {
            continue;
        }
        const QJsonObject apiConfig = serverConfig.value(configKey::apiConfig).toObject();
        const QString connectionUuid = apiConfig.value(QStringLiteral("connection_uuid")).toString();
        if (connectionUuid.isEmpty()) {
            continue;
        }
        const QString key = connectionUuid + QLatin1Char('|') + apiConfig.value(QStringLiteral("node_id")).toString();
        if (freshKeys.contains(key) || failures.contains(key)) {
            continue;
        }
        qDebug() << "[SUBSCRIPTION] removing node missing from subscription" << subscriptionId << key;
        m_serversModel->removeServer(i);
    }

    for (const auto &config : finalized) {
        installSubscriptionConfigObject(config.toObject());
    }
}

QStringList ApiConfigsController::collectSubscriptionIds() const
{
    QStringList ids;
    auto add = [&ids](const QString &id) {
        if (!id.isEmpty() && !ids.contains(id)) {
            ids.append(id);
        }
    };

    // the explicitly entered subscription id first (fresh import), then whatever
    // the stored servers remember
    add(m_subscriptionId);
    for (int i = 0; i < m_serversModel->getServersCount(); ++i) {
        add(subscriptionIdForServer(m_serversModel->getServerConfig(i)));
    }
    // Rows are not the only place a subscription can live: a grant without card
    // protocols drops its pool rows, and the id must survive that.
    if (m_settings) {
        for (const QString &id : m_settings->knownSubscriptions()) {
            add(id);
        }
    }
    return ids;
}

bool ApiConfigsController::installSubscriptionConfig(int index)
{
    if (index < 0 || index >= m_subscriptionConfigs.size()) {
        qDebug() << "[SUBSCRIPTION] invalid index";
        return false;
    }
    qDebug() << "[SUBSCRIPTION] install config index:" << index;
    return installSubscriptionConfigObject(m_subscriptionConfigs.at(index).toObject());
}

bool ApiConfigsController::installSubscriptionConfigObject(const QJsonObject &serverConfig)
{
    QJsonObject apiConfig = serverConfig.value(configKey::apiConfig).toObject();
    QString serviceProtocol = apiConfig.value(configKey::serviceProtocol).toString();
    QString serverCountryCode = apiConfig.value(configKey::userCountryCode).toString();
    QString connectionUuid = apiConfig.value("connection_uuid").toString();
    const QString nodeId = apiConfig.value("node_id").toString();
    const QString subscriptionId = subscriptionIdForServer(serverConfig);

    qDebug() << "[SUBSCRIPTION] protocol:" << serviceProtocol << "country:" << serverCountryCode << "connection:" << connectionUuid
             << "subscription:" << subscriptionId;

    QJsonObject authData = apiConfig.value(configKey::authData).toObject();
    if (authData.isEmpty()) {
        authData = serverConfig.value(configKey::authData).toObject();
    }
    if (!authData.contains(apiDefs::key::apiKey) && authData.contains(apiDefs::key::id)) {
        authData[apiDefs::key::apiKey] = authData.value(apiDefs::key::id);
    }

    apiConfig.insert(configKey::authData, authData);
    QJsonObject configToInstall = serverConfig;
    configToInstall.insert(configKey::authData, authData);
    configToInstall.insert(configKey::apiConfig, apiConfig);

    int serversBefore = m_serversModel->getServersCount();
    QString serverName = configToInstall.value(config_key::name).toString();

    bool sameConnection = false;
    if (!connectionUuid.isEmpty()) {
        for (int i = 0; i < m_serversModel->getServersCount(); ++i) {
            QJsonObject existingServer = m_serversModel->getServerConfig(i);
            // the match key is subscription_id + connection_uuid + node_id: the same
            // connection/node in two different subscriptions is two servers, never one
            // overwriting the other (and a foreign/share record is never a match)
            if (subscriptionIdForServer(existingServer) != subscriptionId) {
                continue;
            }
            const QJsonObject existing = existingServer.value(configKey::apiConfig).toObject();
            if (existing.value("connection_uuid").toString() != connectionUuid
                || existing.value("node_id").toString() != nodeId) {
                continue;
            }
            sameConnection = true;
            const QString previousHost = existingServer.value(config_key::hostName).toString();
            existingServer.insert(config_key::hostName, configToInstall.value(config_key::hostName));
            existingServer.insert(config_key::dns1, configToInstall.value(config_key::dns1));
            existingServer.insert(config_key::dns2, configToInstall.value(config_key::dns2));
            existingServer.insert(config_key::containers, configToInstall.value(config_key::containers));
            existingServer.insert(configKey::apiConfig, apiConfig);
            existingServer.insert(configKey::authData, configToInstall.value(configKey::authData));
            existingServer.insert(QStringLiteral("displayInfo"), configToInstall.value(QStringLiteral("displayInfo")));
            if (configToInstall.contains(QStringLiteral("node_ips"))) {
                existingServer.insert(QStringLiteral("node_ips"), configToInstall.value(QStringLiteral("node_ips")));
            } else {
                existingServer.remove(QStringLiteral("node_ips"));
            }
            // Same for the one endpoint shape: refreshed rows carry it, old
            // ones do not, and a stale list must not survive a refresh.
            if (configToInstall.contains(QStringLiteral("endpoints"))) {
                existingServer.insert(QStringLiteral("endpoints"), configToInstall.value(QStringLiteral("endpoints")));
            } else {
                existingServer.remove(QStringLiteral("endpoints"));
            }
            const QString freshDescription = configToInstall.value(config_key::description).toString();
            if (!freshDescription.isEmpty()) {
                existingServer.insert(config_key::description, freshDescription);
            }
            if (!existingServer.value(config_key::nameOverriddenByUser).toBool() && !serverName.isEmpty()) {
                existingServer.insert(config_key::name, serverName);
            }
            m_serversModel->editServer(existingServer, i);
            qDebug() << "[SUBSCRIPTION] updated" << serverName << connectionUuid << nodeId
                     << previousHost << "->" << existingServer.value(config_key::hostName).toString();
            break;
        }
    }
    if (!sameConnection) {
        qDebug() << "[SUBSCRIPTION] adding server" << serverName;
        m_serversModel->addServer(configToInstall);
    }

    int serversAfter = m_serversModel->getServersCount();
    qDebug() << "[SUBSCRIPTION] count before:" << serversBefore << "after:" << serversAfter;
    return sameConnection || serversAfter > serversBefore;
}

void ApiConfigsController::pruneAbsentRowsForFetched()
{
    if (!m_serversModel) {
        return;
    }
    QStringList ids;
    QHash<QString, QStringList> keep;
    for (const QJsonValue &value : m_subscriptionConfigs) {
        const QJsonObject object = value.toObject();
        const QString id = subscriptionIdForServer(object);
        if (id.isEmpty()) {
            continue;
        }
        const QString uuid = object.value(configKey::apiConfig)
                                     .toObject()
                                     .value(QStringLiteral("connection_uuid"))
                                     .toString();
        if (!uuid.isEmpty()) {
            keep[id].append(uuid);
        }
        if (!ids.contains(id)) {
            ids.append(id);
        }
    }
    for (const QString &id : ids) {
        m_serversModel->pruneAbsentRows(id, keep.value(id));
    }
}

int ApiConfigsController::installAllSubscriptionConfigs()
{
    int importedCount = 0;
    for (int i = 0; i < m_subscriptionConfigs.size(); ++i) {
        if (installSubscriptionConfig(i)) {
            ++importedCount;
        }
    }
    qDebug() << "[SUBSCRIPTION] install all: imported" << importedCount << "of" << m_subscriptionConfigs.size();
    return importedCount;
}

QList<QString> ApiConfigsController::getQrCodes()
{
    return m_qrCodes;
}

int ApiConfigsController::getQrCodesCount()
{
    return static_cast<int>(m_qrCodes.size());
}

QString ApiConfigsController::getVpnKey()
{
    return m_vpnKey;
}

ErrorCode ApiConfigsController::importServiceFromBilling(const QByteArray &responseBody, const bool isTestPurchase)
{
#ifdef Q_OS_IOS
    QJsonObject responseObject = QJsonDocument::fromJson(responseBody).object();
    QString key = responseObject.value(QStringLiteral("key")).toString();
    if (key.isEmpty()) {
        qWarning().noquote() << "[IAP] Subscription response does not contain a key field";
        return ErrorCode::ApiPurchaseError;
    }

    if (m_serversModel->hasServerWithVpnKey(key)) {
        qInfo().noquote() << "[IAP] Subscription config with the same vpn_key already exists";
        return ErrorCode::ApiConfigAlreadyAdded;
    }

    QString normalizedKey = key;
    normalizedKey.replace(QStringLiteral("vpn://"), QString());

    QByteArray configString = QByteArray::fromBase64(normalizedKey.toUtf8(), QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    QByteArray configUncompressed = qUncompress(configString);
    if (!configUncompressed.isEmpty()) {
        configString = configUncompressed;
    }

    if (configString.isEmpty()) {
        qWarning().noquote() << "[IAP] Subscription response config payload is empty";
        return ErrorCode::ApiPurchaseError;
    }

    QJsonObject configObject = QJsonDocument::fromJson(configString).object();

    quint16 crc = qChecksum(QJsonDocument(configObject).toJson());
    auto apiConfig = configObject.value(apiDefs::key::apiConfig).toObject();
    apiConfig[apiDefs::key::vpnKey] = normalizedKey;
    apiConfig[apiDefs::key::isTestPurchase] = isTestPurchase;

    configObject.insert(apiDefs::key::apiConfig, apiConfig);
    configObject.insert(config_key::crc, crc);
    m_serversModel->addServer(configObject);

    return ErrorCode::NoError;
#else
    Q_UNUSED(responseBody)
    Q_UNUSED(isTestPurchase)
    return ErrorCode::NoError;
#endif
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

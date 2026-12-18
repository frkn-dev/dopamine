#include "core/peerConfigBuilder.h"

#include <QDebug>
#include <QCryptographicHash>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#include <QUrl>
#include <QUrlQuery>
#include <QDateTime>

#include "protocols/protocols_defs.h"

namespace
{
// Canonical spelling of every obfuscation key we understand, keyed by the
// normalized form (lower case, no underscores) so both the api's
// `random_trailers` and an already-canonical `RandomTrailers` resolve.
const QHash<QString, QString> &obfuscationKeys()
{
    static const QHash<QString, QString> keys = {
        { "jc", "Jc" }, { "jmin", "Jmin" }, { "jmax", "Jmax" },
        { "s1", "S1" }, { "s2", "S2" }, { "s3", "S3" }, { "s4", "S4" },
        { "h1", "H1" }, { "h2", "H2" }, { "h3", "H3" }, { "h4", "H4" },
        { "i1", "I1" }, { "i2", "I2" }, { "i3", "I3" }, { "i4", "I4" }, { "i5", "I5" },
        { "randomtrailers", "RandomTrailers" },
        { "disablecookies", "DisableCookies" },
        { "headerprotectionkey", "HeaderProtectionKey" },
        { "contentpaddingaddition", "ContentPaddingAddition" },
        { "rekeyaftertime", "RekeyAfterTime" },
        { "rekeytimeout", "RekeyTimeout" },
        { "rejectaftertime", "RejectAfterTime" },
        { "keepalivetimeout", "KeepaliveTimeout" },
        { "maxhandshakeattempts", "MaxHandshakeAttempts" },
    };
    return keys;
}

// Every consumer reads the profile as a string (the INI, the daemon's
// InterfaceConfig, the iOS WGConfig), so numbers and the AWG 3.1 on/off flags
// are flattened the same way. Arrays and objects are not part of a profile.
QString scalarValue(const QJsonValue &value)
{
    switch (value.type()) {
    case QJsonValue::Double:
        return QString::number(static_cast<qint64>(value.toDouble()));
    case QJsonValue::String:
        return value.toString().trimmed();
    case QJsonValue::Bool:
        return value.toBool() ? QStringLiteral("on") : QStringLiteral("off");
    default:
        return {};
    }
}
} // namespace

namespace frkn::peers
{

QString PeerConfigBuilder::canonicalObfuscationKey(const QString &apiKey)
{
    QString normalized = apiKey.trimmed().toLower();
    normalized.remove(QLatin1Char('_'));
    return obfuscationKeys().value(normalized);
}

QString PeerConfigBuilder::obfuscationBlock(const PoolNode &node)
{
    if (!node.hasObfuscation || node.obfuscation.isEmpty()) {
        return {};
    }

    QStringList lines;
    for (auto it = node.obfuscation.constBegin(); it != node.obfuscation.constEnd(); ++it) {
        const auto key = canonicalObfuscationKey(it.key());
        if (key.isEmpty()) {
            continue;
        }
        const auto value = scalarValue(it.value());
        if (!value.isEmpty()) {
            lines.append(QStringLiteral("%1 = %2").arg(key, value));
        }
    }
    return lines.join('\n');
}

QJsonObject PeerConfigBuilder::obfuscationData(const PoolNode &node)
{
    QJsonObject out;
    if (!node.hasObfuscation) {
        return out;
    }
    for (auto it = node.obfuscation.constBegin(); it != node.obfuscation.constEnd(); ++it) {
        const auto key = canonicalObfuscationKey(it.key());
        if (key.isEmpty()) {
            continue;
        }
        const auto value = scalarValue(it.value());
        if (!value.isEmpty()) {
            out.insert(key, value);
        }
    }
    return out;
}

QString PeerConfigBuilder::build(const PoolCard &card, const PoolNode &node, const QString &privateKey, const QString &address)
{
    const bool isAmnezia = card.proto.startsWith(QStringLiteral("amnezia"));
    const auto dns = node.dns.isEmpty() ? QStringLiteral("1.1.1.1, 1.0.0.1") : node.dns.join(QStringLiteral(", "));
    const auto peerAddress = address.contains('/') ? address : address + QStringLiteral("/32");
    const auto keepalive = node.keepalive > 0 ? node.keepalive : 25;

    QStringList lines;
    lines << QStringLiteral("[Interface]");
    lines << QStringLiteral("PrivateKey = %1").arg(privateKey);
    lines << QStringLiteral("Address = %1").arg(peerAddress);
    lines << QStringLiteral("DNS = %1").arg(dns);
    lines << QStringLiteral("MTU = %1").arg(node.mtu);

    if (isAmnezia) {
        const auto obfuscation = obfuscationBlock(node);
        if (!obfuscation.isEmpty()) {
            lines << obfuscation;
        }
    }

    lines << QString();
    lines << QStringLiteral("[Peer]");
    lines << QStringLiteral("PublicKey = %1").arg(node.serverPublicKey);
    // IPv4-only full tunnel: our nodes provide no IPv6, and advertising ::/0
    // blackholes IPv6-preferring apps (the same reason the v1 AWG import keeps
    // AllowedIPs to 0.0.0.0/0).
    lines << QStringLiteral("AllowedIPs = 0.0.0.0/0");
    lines << QStringLiteral("Endpoint = %1").arg(node.endpoint);
    lines << QStringLiteral("PersistentKeepalive = %1").arg(keepalive);

    return lines.join('\n') + '\n';
}

namespace
{
// Host part of `host:port`. IPv4 and hostnames only (our nodes), same spelling
// the peers importer uses.
QString endpointHostOf(const QString &endpoint)
{
    const int colon = endpoint.lastIndexOf(QLatin1Char(':'));
    return colon > 0 ? endpoint.left(colon).trimmed() : endpoint.trimmed();
}

int endpointPortOf(const QString &endpoint)
{
    const int colon = endpoint.lastIndexOf(QLatin1Char(':'));
    if (colon <= 0 || colon >= endpoint.size() - 1) {
        return 0;
    }
    bool ok = false;
    const int port = endpoint.mid(colon + 1).toInt(&ok);
    return ok ? port : 0;
}

// `vless_xhttp_cdn` card → xray outbound.
//
// The api hands out the dial parameters flat (…, `uuid`, `transport`, `path`,
// `host`, `sni`, `mode`, `alpn`, `extra`), and the node dialled is the card's
// own endpoint — the v1 CDN form fronted the same inbound by name, a v2 card
// states the entry IP and the announced name separately. The outbound is the
// standard xray schema the app already runs for v1 VLESS (`network: "xhttp"`,
// `security: "tls"`), so nothing here is a second transport implementation.
//
// Missing `uuid`, `host` or `path` = not dialable: the node cannot authenticate
// the user or route the request, and inventing a value would only fail after
// the tunnel comes up. `extra` is the transport's own knob bag (padding
// obfuscation and friends) and is copied verbatim: the node enforces it, so a
// client that reproduces only part of it gets its requests dropped before the
// uuid is ever checked.
QString buildVlessClientConfig(const PoolCard &card, const PoolNode &node)
{
    const QJsonObject payload = node.payload;
    const QString uuid = payload.value(QStringLiteral("uuid")).toString().trimmed();
    const QString path = payload.value(QStringLiteral("path")).toString().trimmed();
    const QString host = payload.value(QStringLiteral("host")).toString().trimmed();
    const QString transport = payload.value(QStringLiteral("transport")).toString().trimmed().toLower();
    if (uuid.isEmpty() || path.isEmpty() || host.isEmpty()) {
        qWarning() << "[PEERS] vless client_config" << card.cardId << "is not dialable (payload keys:"
                   << payload.keys() << ") — uuid/host/path are required";
        return {};
    }
    if (!transport.isEmpty() && transport != QStringLiteral("xhttp")) {
        qWarning() << "[PEERS] vless client_config" << card.cardId << "announces transport" << transport
                   << "— only xhttp is supported by this build";
        return {};
    }

    const QString dialHost = payload.value(QStringLiteral("server")).toString().trimmed().isEmpty()
            ? endpointHostOf(node.endpoint)
            : payload.value(QStringLiteral("server")).toString().trimmed();
    const int payloadPort = payload.value(QStringLiteral("port")).toInt();
    const int dialPort = payloadPort > 0 ? payloadPort : endpointPortOf(node.endpoint);
    if (dialHost.isEmpty() || dialPort <= 0) {
        qWarning() << "[PEERS] vless client_config" << card.cardId << "has no dial address:"
                   << node.endpoint;
        return {};
    }

    QJsonObject user;
    user[QStringLiteral("id")] = uuid;
    user[QStringLiteral("encryption")] = QStringLiteral("none");
    const QString flow = payload.value(QStringLiteral("flow")).toString().trimmed();
    if (!flow.isEmpty()) {
        user[QStringLiteral("flow")] = flow;
    }

    QJsonObject vnext;
    vnext[QStringLiteral("address")] = dialHost;
    vnext[QStringLiteral("port")] = dialPort;
    vnext[QStringLiteral("users")] = QJsonArray { user };

    QJsonObject settings;
    settings[QStringLiteral("vnext")] = QJsonArray { vnext };

    // xhttp transport. `host` is the Host header the inbound/CDN expects,
    // `path` the request path and `mode` the packet-up/auto split; all three
    // come from the card, none is defaulted.
    QJsonObject xhttp;
    xhttp[QStringLiteral("path")] = path;
    xhttp[QStringLiteral("host")] = host;
    const QString mode = payload.value(QStringLiteral("mode")).toString().trimmed();
    if (!mode.isEmpty()) {
        xhttp[QStringLiteral("mode")] = mode;
    }
    // The transport's own extras, verbatim from the card: `xPaddingObfsMode`
    // and friends change how every request is framed, and a client that sends
    // plain requests to a padded inbound is dropped before authentication.
    const QJsonObject extra = payload.value(QStringLiteral("extra")).toObject();
    if (!extra.isEmpty()) {
        xhttp[QStringLiteral("extra")] = extra;
    } else if (!payload.value(QStringLiteral("padding")).toObject().isEmpty()) {
        // api < 0.7.63 modelled the same block as `padding{header,key,bytes}`,
        // which xray never read — say so instead of silently dialling unpadded.
        qWarning() << "[PEERS] vless client_config" << card.cardId
                   << "carries the legacy padding block — api too old for a padded pool";
    }

    // TLS: the CDN/announced name the certificate is issued for, never the dial
    // address when the payload names one.
    const QString sni = payload.value(QStringLiteral("sni")).toString().trimmed();
    QJsonObject tls;
    tls[QStringLiteral("serverName")] = sni.isEmpty() ? host : sni;
    const QJsonArray alpn = payload.value(QStringLiteral("alpn")).toArray();
    if (!alpn.isEmpty()) {
        tls[QStringLiteral("alpn")] = alpn;
    }

    QJsonObject stream;
    stream[QStringLiteral("network")] = QStringLiteral("xhttp");
    stream[QStringLiteral("security")] = QStringLiteral("tls");
    stream[QStringLiteral("tlsSettings")] = tls;
    stream[QStringLiteral("xhttpSettings")] = xhttp;

    QJsonObject outbound;
    outbound[QStringLiteral("protocol")] = QStringLiteral("vless");
    outbound[QStringLiteral("settings")] = settings;
    outbound[QStringLiteral("streamSettings")] = stream;

    qDebug().noquote() << QStringLiteral("[PEERS] vless client_config %1 -> xhttp %2%3 (sni %4)")
                                  .arg(card.cardId, dialHost, path,
                                       tls.value(QStringLiteral("serverName")).toString());

    QJsonObject root;
    root[QStringLiteral("outbounds")] = QJsonArray { outbound };
    return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact));
}
} // namespace

// Client-built tunnel of a `client_config` card.
//
// The api hands out the dial parameters per node (`payload`) instead of an
// address: a hysteria2 node terminates the tunnel itself, so nothing on the
// client side has to be registered on the shard. The outbound is emitted in the
// schema the v1 plane already ships and the app already runs — the legacy one —
// so the single conversion that exists
// (`apiUtils::translateLegacyHysteria2Outbound`, applied by
// VpnConfigurationsController for every platform and again, idempotently, by
// IosController::setupXray) is the only hysteria2 code in the client.
QString PeerConfigBuilder::buildClientConfig(const PoolCard &card, const PoolNode &node)
{
    const QString proto = card.proto.trimmed().toLower();
    if (proto.startsWith(QStringLiteral("vless"))) {
        return buildVlessClientConfig(card, node);
    }
    if (!proto.startsWith(QStringLiteral("hysteria"))) {
        // No client builder for any other client_config protocol: guessing a
        // config here would produce one nobody validated.
        qWarning() << "[PEERS] client_config card" << card.cardId << "of protocol" << proto
                   << "has no client builder in this build";
        return {};
    }

    const QJsonObject payload = node.payload;
    const QString auth = payload.value(QStringLiteral("auth")).toString().trimmed();
    const QString server = payload.value(QStringLiteral("server")).toString().trimmed();
    const int port = payload.value(QStringLiteral("port")).toInt();
    if (auth.isEmpty() || server.isEmpty() || port <= 0) {
        // auth is the subscription's own token (the same one the v1 plane
        // hands out and the node's auth service validates); an invented
        // password or a guessed endpoint would only fail at connect time.
        qWarning() << "[PEERS] hysteria2 payload of node" << node.endpoint
                   << "is not dialable, keys:" << payload.keys();
        return {};
    }

    const QString payloadSni = payload.value(QStringLiteral("sni")).toString().trimmed();
    const QString sni = payloadSni.isEmpty() ? server : payloadSni;

    QJsonObject serverEntry;
    serverEntry[QStringLiteral("address")] = server;
    serverEntry[QStringLiteral("port")] = port;
    // The legacy schema spells the credential "password"; the api calls it
    // "auth". Same value, and it is what translateLegacyHysteria2Outbound reads.
    serverEntry[QStringLiteral("password")] = auth;
    serverEntry[QStringLiteral("serverName")] = sni;

    QJsonObject settings;
    settings[QStringLiteral("servers")] = QJsonArray { serverEntry };
    // hysteria2 obfs. The api hands the PSK flat (`{type, password}`); hysteria2
    // itself only accepts its own nested shape
    // (`obfs: {type: salamander, salamander: {password}}`) — a flat
    // `obfs.password` is read as an empty PSK and rejected with "PSK must be at
    // least 4 bytes". Emit the nested form here; the transport translation
    // (translateLegacyHysteria2Outbound) turns it into the UDP mask the core
    // applies. No obfs, or an empty password, means plain hysteria2 and the
    // block is left out entirely.
    const QJsonObject payloadObfs = payload.value(QStringLiteral("obfs")).toObject();
    const QString obfsType = payloadObfs.value(QStringLiteral("type")).toString().trimmed();
    const QString obfsPassword = payloadObfs.value(QStringLiteral("password")).toString();
    if (!obfsType.isEmpty() && !obfsPassword.isEmpty()) {
        QJsonObject obfs;
        obfs[QStringLiteral("type")] = obfsType;
        obfs[obfsType] = QJsonObject { { QStringLiteral("password"), obfsPassword } };
        settings[QStringLiteral("obfs")] = obfs;
    }

    QJsonObject tlsSettings;
    tlsSettings[QStringLiteral("serverName")] = sni;
    tlsSettings[QStringLiteral("fingerprint")] = QStringLiteral("chrome");
    // hysteria2 runs over HTTP/3; the translator pins this too.
    tlsSettings[QStringLiteral("alpn")] = QJsonArray { QStringLiteral("h3") };
    tlsSettings[QStringLiteral("allowInsecure")] = payload.value(QStringLiteral("insecure")).toBool(false);

    QJsonObject streamSettings;
    streamSettings[QStringLiteral("network")] = QStringLiteral("udp");
    streamSettings[QStringLiteral("security")] = QStringLiteral("tls");
    streamSettings[QStringLiteral("tlsSettings")] = tlsSettings;

    QJsonObject outbound;
    outbound[QStringLiteral("protocol")] = QStringLiteral("hysteria2");
    outbound[QStringLiteral("settings")] = settings;
    outbound[QStringLiteral("streamSettings")] = streamSettings;

    QJsonObject root;
    root[QStringLiteral("outbounds")] = QJsonArray { outbound };
    return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact));
}

// Standard share link of a `client_config` card.
//
// The app dials the card from its own config, but the card's "Configuration
// Files" row used to hand out a WireGuard INI built out of an empty xray
// payload — an Amnezia container dump that no other client can import. What a
// user actually wants there is the protocol's own URI, so the same server can
// be pasted into Hiddify, Streisand, NekoBox or sing-box.
//
// Both links are the published formats, nothing invented:
//   hysteria2://auth@host:port/?sni=…&insecure=1&obfs=salamander&obfs-password=…#name
//   vless://uuid@host:port?encryption=none&security=tls&type=xhttp&host=…&path=…&mode=…&sni=…#name
QString PeerConfigBuilder::connectionLink(const PoolCard &card, const PoolNode &node,
                                          const QString &name)
{
    const QJsonObject payload = node.payload;
    if (payload.isEmpty()) {
        // A peer card: its config is a WireGuard/AmneziaWG INI, which those
        // clients import from the file row, not from a URI.
        return {};
    }

    const QString proto = card.proto.trimmed().toLower();
    // The label the other client shows: the pool's localized name when the
    // caller has one, the raw pool id otherwise.
    const QString label = name.trimmed().isEmpty() ? card.pool.trimmed() : name.trimmed();

    const QString dialHost = payload.value(QStringLiteral("server")).toString().trimmed().isEmpty()
            ? endpointHostOf(node.endpoint)
            : payload.value(QStringLiteral("server")).toString().trimmed();
    const int payloadPort = payload.value(QStringLiteral("port")).toInt();
    const int dialPort = payloadPort > 0 ? payloadPort : endpointPortOf(node.endpoint);
    if (dialHost.isEmpty() || dialPort <= 0) {
        return {};
    }

    if (proto.startsWith(QStringLiteral("hysteria"))) {
        const QString auth = payload.value(QStringLiteral("auth")).toString().trimmed();
        if (auth.isEmpty()) {
            return {};
        }
        const QString sni = payload.value(QStringLiteral("sni")).toString().trimmed();
        const bool insecure = payload.value(QStringLiteral("insecure")).toBool(false);

        QUrlQuery query;
        if (!sni.isEmpty()) {
            query.addQueryItem(QStringLiteral("sni"), sni);
        }
        if (insecure) {
            query.addQueryItem(QStringLiteral("insecure"), QStringLiteral("1"));
        }
        // hysteria2 spells the obfs PSK as its own two parameters; the api sends
        // it flat (`{type, password}`), which is exactly what these map onto.
        const QJsonObject obfs = payload.value(QStringLiteral("obfs")).toObject();
        const QString obfsType = obfs.value(QStringLiteral("type")).toString().trimmed();
        const QString obfsPassword = obfs.value(QStringLiteral("password")).toString();
        if (!obfsType.isEmpty() && !obfsPassword.isEmpty()) {
            query.addQueryItem(QStringLiteral("obfs"), obfsType);
            query.addQueryItem(QStringLiteral("obfs-password"), obfsPassword);
        }

        QUrl url;
        url.setScheme(QStringLiteral("hysteria2"));
        // The auth token is the whole userinfo: hysteria2 has no separate user.
        url.setUserInfo(auth);
        url.setHost(dialHost);
        url.setPort(dialPort);
        // Published form keeps a `/` before the query (`hysteria2://a@h:p/?sni=`).
        url.setPath(QStringLiteral("/"));
        url.setQuery(query);
        url.setFragment(label);
        return url.toString(QUrl::FullyEncoded);
    }

    if (proto.startsWith(QStringLiteral("vless"))) {
        const QString uuid = payload.value(QStringLiteral("uuid")).toString().trimmed();
        const QString host = payload.value(QStringLiteral("host")).toString().trimmed();
        const QString path = payload.value(QStringLiteral("path")).toString().trimmed();
        if (uuid.isEmpty() || host.isEmpty() || path.isEmpty()) {
            return {};
        }
        const QString sni = payload.value(QStringLiteral("sni")).toString().trimmed();
        const QString transport = payload.value(QStringLiteral("transport")).toString().trimmed();
        const QString mode = payload.value(QStringLiteral("mode")).toString().trimmed();

        QUrlQuery query;
        query.addQueryItem(QStringLiteral("encryption"), QStringLiteral("none"));
        query.addQueryItem(QStringLiteral("security"), QStringLiteral("tls"));
        query.addQueryItem(QStringLiteral("type"),
                           transport.isEmpty() ? QStringLiteral("xhttp") : transport);
        query.addQueryItem(QStringLiteral("host"), host);
        query.addQueryItem(QStringLiteral("path"), path);
        if (!mode.isEmpty()) {
            query.addQueryItem(QStringLiteral("mode"), mode);
        }
        query.addQueryItem(QStringLiteral("sni"), sni.isEmpty() ? host : sni);
        // Padding and the rest of the xhttp extras travel as the `extra` JSON
        // parameter xray-derived clients read; without it the link is only
        // usable against an unpadded inbound.
        const QJsonObject extra = payload.value(QStringLiteral("extra")).toObject();
        if (!extra.isEmpty()) {
            query.addQueryItem(QStringLiteral("extra"),
                               QString::fromUtf8(QJsonDocument(extra).toJson(QJsonDocument::Compact)));
        }

        QUrl url;
        url.setScheme(QStringLiteral("vless"));
        url.setUserInfo(uuid);
        url.setHost(dialHost);
        url.setPort(dialPort);
        url.setQuery(query);
        url.setFragment(label);
        return url.toString(QUrl::FullyEncoded);
    }

    return {};
}

namespace
{
// SHA-256 of the payload array in node order. QJsonObject sorts its keys, so
// two identical payloads hash the same whatever order the api serialized them
// in, and any changed field (obfs, auth, sni, port) hashes differently.
QString fingerprintOfPayloads(const QJsonArray &payloads)
{
    if (payloads.isEmpty()) {
        return {};
    }
    const QByteArray compact = QJsonDocument(payloads).toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(compact, QCryptographicHash::Sha256).toHex());
}
} // namespace

// A peer card carries NO payload at all: the api sends its dial parameters as
// separate node fields (`server_public_key`, `obfuscation`, `mtu`, `dns`,
// `keepalive`), and `payload = None` on the server for `PeerProto::Amnezia`
// (ffcore/src/bin/api/http/handlers/peers.rs, the `CardProto::Peer` arm). Hashing
// only `payload` therefore produced an EMPTY fingerprint for every peer card, so
// a change to the obfuscation profile (`i1..i5`, `jc/jmin/jmax`, `s1..s4`,
// `h1..h4`) never invalidated the cached tunnel and the client kept dialling the
// previous one until the handshake failed.
//
// The fingerprint of a peer node is therefore the material the config is
// actually built from, in one JSON object per node: the server key, the mtu, the
// dns list, the keepalive and the whole obfuscation profile. Endpoints are
// deliberately excluded — an address moving is a failover, not a stale tunnel
// (ConnectionController::retargetPeerConfig rebuilds those), while every field
// here makes the existing tunnel unusable if it changed.
QJsonObject peerNodeFingerprintMaterial(const PoolNode &node)
{
    QJsonObject material;
    if (!node.serverPublicKey.isEmpty()) {
        material.insert(QStringLiteral("server_public_key"), node.serverPublicKey);
    }
    material.insert(QStringLiteral("mtu"), node.mtu);
    if (!node.dns.isEmpty()) {
        material.insert(QStringLiteral("dns"), QJsonArray::fromStringList(node.dns));
    }
    material.insert(QStringLiteral("keepalive"), node.keepalive);
    if (node.hasObfuscation && !node.obfuscation.isEmpty()) {
        material.insert(QStringLiteral("obfuscation"), node.obfuscation);
    }
    return material;
}

QString payloadFingerprint(const QVector<PoolNode> &nodes)
{
    QJsonArray payloads;
    for (const auto &node : nodes) {
        // Only what the config is built from: a card's endpoints and labels may
        // move without invalidating a tunnel, its dial parameters may not.
        if (!node.payload.isEmpty()) {
            payloads.append(node.payload);
            continue;
        }
        // A peer node: no payload, so the fingerprint covers the fields the INI
        // is built from instead (see peerNodeFingerprintMaterial).
        const QJsonObject material = peerNodeFingerprintMaterial(node);
        if (!material.isEmpty()) {
            payloads.append(material);
        }
    }
    return fingerprintOfPayloads(payloads);
}

// Complete protocol object for one node of a card: the INI the platform layers
// parse plus the JSON fields they read. Used when a tunnel is created, when the
// connect switches to another endpoint of the card and when a row is re-rendered
// on refresh, so all three produce exactly the same shape.
QJsonObject protoForNode(const PoolCard &card, const PoolNode &node, const QString &privateKey,
                        const QString &publicKey, const QString &peerAddress, const QString &peerId)
{
    const auto hostOf = [](const QString &endpoint) {
        const int colon = endpoint.lastIndexOf(QLatin1Char(':'));
        return colon > 0 ? endpoint.left(colon) : endpoint;
    };
    const auto portOf = [](const QString &endpoint) {
        const int colon = endpoint.lastIndexOf(QLatin1Char(':'));
        if (colon <= 0 || colon >= endpoint.size() - 1) {
            return 0;
        }
        return endpoint.mid(colon + 1).toInt();
    };

    QJsonObject proto;
    proto[config_key::config] = PeerConfigBuilder::build(card, node, privateKey, peerAddress);
    proto[config_key::client_priv_key] = privateKey;
    proto[config_key::client_pub_key] = publicKey;
    proto[config_key::client_ip] = peerAddress;
    proto[config_key::server_pub_key] = node.serverPublicKey;
    proto[config_key::hostName] = hostOf(node.endpoint);
    proto[config_key::port] = portOf(node.endpoint);
    // MTU and keepalive stay strings: the desktop daemon and the iOS extension
    // read them as strings, the same way a v1 gateway config carries them.
    proto[config_key::mtu] = QString::number(node.mtu);
    proto[config_key::allowed_ips] = QJsonArray { QStringLiteral("0.0.0.0/0") };
    proto[config_key::persistent_keep_alive] = QString::number(node.keepalive > 0 ? node.keepalive : 25);
    // Junk parameters go in under the names the daemon and the iOS extension
    // read (`Jc`, `H1`, `RandomTrailers`), not the api's lower_snake_case ones
    // (`jc`, `h1`, `random_trailers`): keyed by `jc` the config carried no
    // obfuscation at all, so the client handshaked with the default magic
    // headers and the node silently dropped every packet.
    const QJsonObject obfuscation = PeerConfigBuilder::obfuscationData(node);
    for (auto it = obfuscation.constBegin(); it != obfuscation.constEnd(); ++it) {
        proto[it.key()] = it.value();
    }
    if (!peerId.isEmpty()) {
        proto[QStringLiteral("peer_id")] = peerId;
    }
    // When this config was provisioned. A peer tunnel older than a week is
    // refreshed on the next connect: the address may have been recycled and the
    // card's parameters may have moved.
    proto[QStringLiteral("config_created_at")] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    // iOS reads the JSON blob and uses its `config` field as the INI source.
    proto[config_key::last_config] = QString(QJsonDocument(proto).toJson(QJsonDocument::Compact));
    return proto;
}

// The protocol object of a peer card inside the container a row stores
// (`{container, <alias>, <containerName>}`); it sits under one of the two names.
QJsonObject protoOfContainer(const QJsonObject &container)
{
    // The container names its own type; the same object is written under the
    // short protocol alias and under that name, so either key resolves it.
    const QString name = container.value(config_key::container).toString();
    QJsonObject protoObject = container.value(name).toObject();
    if (!protoObject.value(config_key::config).toString().isEmpty()) {
        return protoObject;
    }
    // Any other key that carries a built config (an older row keyed it by the
    // protocol alias only).
    for (auto it = container.constBegin(); it != container.constEnd(); ++it) {
        if (it.key() == QLatin1String(config_key::container)) {
            continue;
        }
        const QJsonObject candidate = it.value().toObject();
        if (!candidate.value(config_key::config).toString().isEmpty()) {
            return candidate;
        }
    }
    return {};
}

// A fresh protocol object for a peer card, built from the card's CURRENT nodes
// while keeping the identity the peer already has — private key, assigned
// address and peer id. Empty when the container carries no identity to keep.
//
// This is what makes the settings screen honest before a connect: the api
// re-rolls the obfuscation profile under a stable card id, and a peer card
// carries no `payload` (ffcore sets `payload = None` for `PeerProto::Amnezia`),
// so nothing but the card itself says the profile moved. Rendering the tunnel
// from the cached container and the fresh nodes is local work: no
// `POST /v1/peers`, no new peer slot, no device-limit burn.
QJsonObject rebuiltPeerProto(const PoolCard &card, const QJsonObject &cachedContainer,
                             const QStringList &disabledHosts)
{
    // A client_config card is built from its payload, never from a peer
    // identity: it has no peer, and re-rendering it here would produce a config
    // the shard does not know.
    if (card.kind.compare(QLatin1String("client_config"), Qt::CaseInsensitive) == 0) {
        return {};
    }
    if (card.nodes.isEmpty() || cachedContainer.isEmpty()) {
        return {};
    }
    const QJsonObject cached = protoOfContainer(cachedContainer);
    const QString privateKey = cached.value(config_key::client_priv_key).toString();
    const QString publicKey = cached.value(config_key::client_pub_key).toString();
    const QString peerAddress = cached.value(config_key::client_ip).toString();
    if (privateKey.isEmpty() || peerAddress.isEmpty()) {
        return {}; // no peer identity to preserve: only a create call can mint one
    }

    const auto hostOf = [](const QString &endpoint) {
        const int colon = endpoint.lastIndexOf(QLatin1Char(':'));
        return colon > 0 ? endpoint.left(colon) : endpoint;
    };
    // Prefer the node the cached tunnel was dialling, so the assigned address
    // stays on the node that knows it; otherwise take the first enabled one.
    const QString cachedHost = hostOf(cached.value(config_key::hostName).toString());
    const PoolNode *target = nullptr;
    for (const auto &node : card.nodes) {
        if (hostOf(node.endpoint) != cachedHost || node.serverPublicKey.isEmpty()) {
            continue;
        }
        target = &node;
        break;
    }
    if (!target) {
        for (const auto &node : card.nodes) {
            if (node.serverPublicKey.isEmpty() || hostOf(node.endpoint).isEmpty()
                || disabledHosts.contains(hostOf(node.endpoint))) {
                continue;
            }
            target = &node;
            break;
        }
    }
    if (!target) {
        return {};
    }

    QJsonObject proto = protoForNode(card, *target, privateKey, publicKey, peerAddress,
                                     cached.value(QStringLiteral("peer_id")).toString());
    if (proto.value(config_key::config).toString().isEmpty()) {
        return {};
    }
    // The fingerprint this config was built from, inside the config itself, so
    // the next refresh — and the next app start — compares against the card the
    // tunnel really came from.
    proto[QStringLiteral("payloadHash")] = payloadFingerprint(card.nodes);
    // The peer itself was not re-created, so its age must not reset: the connect
    // path refreshes a week-old tunnel before dialling it (the address may have
    // been recycled), and stamping "now" on every refresh would hide that.
    const QString createdAt = cached.value(QStringLiteral("config_created_at")).toString();
    if (!createdAt.isEmpty()) {
        proto[QStringLiteral("config_created_at")] = createdAt;
        proto[config_key::last_config] = QString(QJsonDocument(proto).toJson(QJsonDocument::Compact));
    }
    return proto;
}

QString payloadFingerprint(const QJsonArray &nodeJson)
{
    QJsonArray payloads;
    for (const QJsonValue &value : nodeJson) {
        const QJsonObject node = value.toObject();
        const QJsonObject payload = node.value(QStringLiteral("payload")).toObject();
        if (!payload.isEmpty()) {
            payloads.append(payload);
            continue;
        }
        // A peer node of the row: same material as the builder side, read from
        // the stored JSON rather than from a PoolNode.
        QJsonObject material;
        const QString serverKey = node.value(QStringLiteral("server_public_key")).toString();
        if (!serverKey.isEmpty()) {
            material.insert(QStringLiteral("server_public_key"), serverKey);
        }
        if (node.contains(QStringLiteral("mtu"))) {
            material.insert(QStringLiteral("mtu"), node.value(QStringLiteral("mtu")));
        }
        const QJsonArray dns = node.value(QStringLiteral("dns")).toArray();
        if (!dns.isEmpty()) {
            material.insert(QStringLiteral("dns"), dns);
        }
        if (node.contains(QStringLiteral("keepalive"))) {
            material.insert(QStringLiteral("keepalive"), node.value(QStringLiteral("keepalive")));
        }
        const QJsonObject obfuscation = node.value(QStringLiteral("obfuscation")).toObject();
        if (!obfuscation.isEmpty()) {
            material.insert(QStringLiteral("obfuscation"), obfuscation);
        }
        if (!material.isEmpty()) {
            payloads.append(material);
        }
    }
    return fingerprintOfPayloads(payloads);
}

} // namespace frkn::peers

#ifndef SETTINGS_H
#define SETTINGS_H

#include <QDateTime>
#include <QDebug>
#include <QObject>
#include <QSettings>
#include <QString>
#include <QUuid>
#include <QVariantMap>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "containers/containers_defs.h"
#include "core/defs.h"
#include "secure_qsettings.h"

using namespace frkn;

class QSettings;

class Settings : public QObject
{
    Q_OBJECT

public:
    explicit Settings(QObject *parent = nullptr);

    ServerCredentials defaultServerCredentials() const;
    ServerCredentials serverCredentials(int index) const;

    QJsonArray serversArray() const
    {
        return QJsonDocument::fromJson(m_settings.value("Servers/serversList").toByteArray()).array();
    }
    void setServersArray(const QJsonArray &servers)
    {
        m_settings.setValue("Servers/serversList", QJsonDocument(servers).toJson());
    }

    // Servers section
    int serversCount() const;
    QJsonObject server(int index) const;
    void addServer(const QJsonObject &server);
    void addServers(const QJsonArray &newServers);
    void removeServer(int index);
    bool editServer(int index, const QJsonObject &server);

    int defaultServerIndex() const
    {
        return m_settings.value("Servers/defaultServerIndex", 0).toInt();
    }
    void setDefaultServer(int index)
    {
        m_settings.setValue("Servers/defaultServerIndex", index);
    }
    // Stable identity of the default row (`peer:<cardId>` / `uuid:<uuid>`),
    // stored next to the index: the index alone drifts when a refresh inserts,
    // drops or reorders rows, and the home card silently showed another server.
    // `Servers/defaultServerIndex` stays the compatibility key (old builds and
    // the migration path still read it).
    QString defaultServerIdentity() const
    {
        return m_settings.value("Servers/defaultServerIdentity").toString();
    }
    void setDefaultServerIdentity(const QString &identity)
    {
        if (identity.isEmpty()) {
            m_settings.remove("Servers/defaultServerIdentity");
        } else {
            m_settings.setValue("Servers/defaultServerIdentity", identity);
        }
    }
    QJsonObject defaultServer() const
    {
        return server(defaultServerIndex());
    }

    void setDefaultContainer(int serverIndex, DockerContainer container);
    DockerContainer defaultContainer(int serverIndex) const;
    QString defaultContainerName(int serverIndex) const;

    QMap<DockerContainer, QJsonObject> containers(int serverIndex) const;
    void setContainers(int serverIndex, const QMap<DockerContainer, QJsonObject> &containers);

    QJsonObject containerConfig(int serverIndex, DockerContainer container);
    void setContainerConfig(int serverIndex, DockerContainer container, const QJsonObject &config);
    void removeContainerConfig(int serverIndex, DockerContainer container);

    QJsonObject protocolConfig(int serverIndex, DockerContainer container, Proto proto);
    void setProtocolConfig(int serverIndex, DockerContainer container, Proto proto, const QJsonObject &config);

    void clearLastConnectionConfig(int serverIndex, DockerContainer container, Proto proto = Proto::Any);

    bool haveAuthData(int serverIndex) const;
    QString nextAvailableServerName() const;

    // App settings section
    bool isAutoConnect() const
    {
        return m_settings.value("Conf/autoConnect", false).toBool();
    }
    void setAutoConnect(bool enabled)
    {
        m_settings.setValue("Conf/autoConnect", enabled);
    }

    bool isStartMinimized() const
    {
        return m_settings.value("Conf/startMinimized", false).toBool();
    }
    void setStartMinimized(bool enabled)
    {
        m_settings.setValue("Conf/startMinimized", enabled);
    }

    // In-app warnings about the Super Duper traffic balance and about a
    // subscription ending soon (banner + one local notification per state).
    bool isSubscriptionAlertsEnabled() const
    {
        return m_settings.value("Conf/subscriptionAlerts", true).toBool();
    }
    void setSubscriptionAlertsEnabled(bool enabled)
    {
        m_settings.setValue("Conf/subscriptionAlerts", enabled);
    }

    // Already-notified alert keys, so the same exhaustion is not announced on
    // every launch. Cleared by the controller when the state goes away.
    QStringList shownSubscriptionAlerts() const
    {
        return m_settings.value("Conf/subscriptionAlertsShown").toStringList();
    }
    void setShownSubscriptionAlerts(const QStringList &keys)
    {
        m_settings.setValue("Conf/subscriptionAlertsShown", keys);
    }

    // Alert keys the user closed with the cross, stored as "key|epochSeconds".
    // A dismissal lives for a day: the plate must not return on the next
    // refresh, and must not stay hidden forever either.
    QStringList dismissedSubscriptionAlerts() const
    {
        return m_settings.value("Conf/subscriptionAlertsDismissed").toStringList();
    }
    void setDismissedSubscriptionAlerts(const QStringList &entries)
    {
        m_settings.setValue("Conf/subscriptionAlertsDismissed", entries);
    }

    bool isSaveLogs() const
    {
        return m_settings.value("Conf/saveLogs", false).toBool();
    }
    void setSaveLogs(bool enabled);

    // Клиентский override MTU для WG/AWG. 0 = брать значение из конфига сервера.
    int mtuOverride() const
    {
        return m_settings.value("Conf/mtuOverride", 0).toInt();
    }
    void setMtuOverride(int mtu)
    {
        m_settings.setValue("Conf/mtuOverride", mtu);
        emit mtuOverrideChanged(mtu);
    }

    // Адреса пула, которые пользователь выключил (ключ пула -> список IP).
    // Отключённые пользователем адреса узлов — просто список IP. Раньше хранили
    // "<подписка>|<ip>", и после обновления конфига ключ не совпадал: выключенные
    // адреса «включались» сами. IP — единственное, что стабильно между коннектами.
    QStringList poolDisabledEndpoints() const
    {
        const QStringList raw = m_settings.value("Conf/poolDisabledEndpoints", QStringList()).toStringList();
        QStringList ips;
        for (const QString &entry : raw) {
            // старые записи вида "subscription|ip" — берём только IP
            const int sep = entry.lastIndexOf(QLatin1Char('|'));
            const QString ip = (sep >= 0) ? entry.mid(sep + 1) : entry;
            if (!ip.isEmpty() && !ips.contains(ip)) {
                ips.append(ip);
            }
        }
        return ips;
    }
    void setPoolDisabledEndpoints(const QStringList &entries)
    {
        m_settings.setValue("Conf/poolDisabledEndpoints", entries);
        m_settings.sync();
        emit poolDisabledIpsChanged();
    }

    // Диагностическая трасса (кольцевой буфер в настройках приложения).
    // Пишем через ТОТ ЖЕ экземпляр настроек, что и всё приложение: отдельный
    // QSettings на тот же plist затирал записи при следующем sync.
    void appendDiagTrace(const QString &line)
    {
        QStringList trace = m_settings.value("Conf/diagTrace").toStringList();
        trace.append(QTime::currentTime().toString("HH:mm:ss") + QLatin1Char(' ') + line);
        while (trace.size() > 40) {
            trace.removeFirst();
        }
        m_settings.setValue("Conf/diagTrace", trace);
        m_settings.sync();
    }

    void clearDiagTrace()
    {
        m_settings.remove("Conf/diagTrace");
        m_settings.sync();
    }

    // Last sampled process memory ("rss=.. peak=.. at=.."): the phone kills the app
    // on RAM pressure and nothing else on the device reports the number, so the
    // client writes it itself and support reads it from the settings plist.
    QString memorySample() const
    {
        return m_settings.value("Conf/memorySample").toString();
    }

    void setMemorySample(const QString &value)
    {
        m_settings.setValue("Conf/memorySample", value);
    }

    QString diagBuild() const
    {
        return m_settings.value("Conf/diagBuild").toString();
    }

    void setDiagBuildMarker(const QString &value)
    {
        m_settings.setValue("Conf/diagBuild", value);
        m_settings.sync();
    }

    // Бесконечные попытки подключения: если сеть пропала, приложение не сдаётся
    // с ошибкой, а ждёт и переподключается само, пока пользователь не нажмёт «Отмена».
    // Время последнего автоотчёта (при провале подключения) — для троттлинга.
    QString lastAutoReportAt() const
    {
        return m_settings.value("Conf/lastAutoReportAt", QString()).toString();
    }
    void setLastAutoReportAt(const QString &iso)
    {
        m_settings.setValue("Conf/lastAutoReportAt", iso);
    }

    // Разрешить юзеру выключать отдельные адреса пула. По умолчанию да: подпись
    // настройки обещает «On by default», и без этого тумблеров в карточке не
    // видно вовсе — юзер не может отключить мёртвый адрес, который нашёл в
    // спидтесте. Явное `false` от юзера сохраняется как есть.
    bool isEndpointTogglesAllowed() const
    {
        return m_settings.value("Conf/endpointTogglesAllowed", true).toBool();
    }
    void setEndpointTogglesAllowed(bool allowed)
    {
        if (isEndpointTogglesAllowed() != allowed) {
            m_settings.setValue("Conf/endpointTogglesAllowed", allowed);
            emit endpointTogglesAllowedChanged();
        }
    }

    // MTU, с которым реально подняли туннель в последний раз (для диагностики).
    int lastAppliedMtu() const
    {
        return m_settings.value("Conf/lastAppliedMtu", 0).toInt();
    }

    // Адрес ноды, к которому реально подключились в последний раз. Нужен отчёту,
    // чтобы пометить в пуле «in use» и не путать с выключенным юзером.
    QString lastConnectedEndpoint() const
    {
        return m_settings.value("Conf/lastConnectedEndpoint").toString();
    }
    // Кэш замеров адресов: переживает перезапуск приложения, чтобы свежая
    // (< 1 мин) проверка не запускалась заново при каждом открытии.
    QString endpointHealthCache() const
    {
        return m_settings.value("Conf.endpointHealthCache").toString();
    }
    void setEndpointHealthCache(const QString &json)
    {
        m_settings.setValue("Conf.endpointHealthCache", json);
        // QSettings пишет лениво: без sync кэш не доживал до перезапуска,
        // и приложение снова меряло всё заново.
        m_settings.sync();
    }
    qint64 lastProbeRunMs() const
    {
        return m_settings.value("Conf.lastProbeRunMs", 0).toLongLong();
    }
    void setLastProbeRunMs(qint64 ms)
    {
        m_settings.setValue("Conf.lastProbeRunMs", ms);
        m_settings.sync();
    }

    // Строка, которую юзер выбрал в списке последней раз (не «по умолчанию»).
    // Восстанавливается при запуске: экран не должен прыгать на дефолтный сервер.
    int selectedServerIndex() const
    {
        return m_settings.value("Conf/selectedServerIndex", -1).toInt();
    }
    void setSelectedServerIndex(int index)
    {
        if (index >= 0) {
            m_settings.setValue("Conf/selectedServerIndex", index);
        }
    }

    // Идентичность выбранной строки: пара uuid соединения + id ноды. Индекс
    // «плывёт» при обновлении подписки, пара — нет.
    QString selectedConnectionUuid() const
    {
        return m_settings.value("Conf/selectedConnectionUuid").toString();
    }
    QString selectedNodeId() const
    {
        return m_settings.value("Conf/selectedNodeId").toString();
    }
    // Пул — отдельная идентичность: у строк пула представительная нода
    // меняется между обновлениями подписки, а страна у членов разная (EU:
    // at/ee/fr/pl). Поэтому для пула ключ — имя пула + протокол.
    QString selectedPool() const
    {
        return m_settings.value("Conf/selectedPool").toString();
    }
    QString selectedProtocol() const
    {
        return m_settings.value("Conf/selectedProtocol").toString();
    }
    // Peer cards have no connection uuid: their identity is the card id
    // (`<shard>:<pool>:<proto>`). Empty for v1 config rows.
    QString selectedPeerCardId() const
    {
        return m_settings.value("Conf/selectedPeerCardId").toString();
    }
    void setSelectedPeerCardId(const QString &cardId)
    {
        m_settings.setValue("Conf/selectedPeerCardId", cardId);
    }

    // Which protocol variant of a peer pool the user picked, keyed by
    // "<subscription>|<shard>:<pool>" and holding the card's protocol tag
    // (`amnezia_peer` / `wireguard_peer`). One pool is one row, and it can serve
    // several protocols: without this the row snapped back to AmneziaWG on every
    // refreshCards() and the app re-opened on the other protocol than the one
    // the user chose.
    QJsonObject peerPoolProtocols() const
    {
        return QJsonDocument::fromJson(m_settings.value("Conf/peerPoolProtocols").toString().toUtf8()).object();
    }
    QString peerPoolProtocol(const QString &key) const
    {
        return peerPoolProtocols().value(key).toString();
    }
    void setPeerPoolProtocol(const QString &key, const QString &proto)
    {
        if (key.isEmpty() || proto.isEmpty()) {
            return;
        }
        QJsonObject all = peerPoolProtocols();
        if (all.value(key).toString() == proto) {
            return;
        }
        all.insert(key, proto);
        m_settings.setValue("Conf/peerPoolProtocols",
                            QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact)));
        m_settings.sync();
    }
    // Forget the choice for one pool. Called when a fresh card set proves the
    // pool no longer serves the stored protocol: keeping the entry would make
    // every later refresh (and the card's protocol picker) reason about a
    // protocol that is not on offer any more.
    void removePeerPoolProtocol(const QString &key)
    {
        if (key.isEmpty()) {
            return;
        }
        QJsonObject all = peerPoolProtocols();
        if (!all.contains(key)) {
            return;
        }
        all.remove(key);
        m_settings.setValue("Conf/peerPoolProtocols",
                            QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact)));
        m_settings.sync();
    }
    // Subscriptions the api has served v2 cards for, persisted so the
    // "one plane per subscription" gate (ApiConfigsController's legacy fetch
    // skip) survives an app restart. Without this every launch re-ran the
    // legacy per-protocol fetch for a migrated subscription and re-created
    // its stale v1 rows. Mirrors the in-memory PeersImportController flag;
    // the runtime value always wins when the two disagree (an empty answer
    // clears the persisted mark as well).
    QJsonObject peerV2Subscriptions() const
    {
        return QJsonDocument::fromJson(m_settings.value("Conf/peerV2Subscriptions").toString().toUtf8()).object();
    }
    bool peerV2Subscription(const QString &id) const
    {
        return peerV2Subscriptions().value(id).toBool();
    }
    void setPeerV2Subscription(const QString &id, bool hasCards)
    {
        if (!isSubscriptionId(id)) {
            return;
        }
        QJsonObject all = peerV2Subscriptions();
        if (all.value(id).toBool() == hasCards) {
            return;
        }
        if (hasCards) {
            all.insert(id, true);
        } else {
            all.remove(id);
        }
        m_settings.setValue("Conf/peerV2Subscriptions",
                            QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact)));
        m_settings.sync();
    }
    void setSelectedIdentity(const QString &connectionUuid, const QString &nodeId,
                             const QString &pool = QString(), const QString &protocol = QString())
    {
        m_settings.setValue("Conf/selectedConnectionUuid", connectionUuid);
        m_settings.setValue("Conf/selectedNodeId", nodeId);
        m_settings.setValue("Conf/selectedPool", pool);
        m_settings.setValue("Conf/selectedProtocol", protocol);
    }

    // Строка, к которой реально подключены (для показа в UI после перезапуска:
    // иначе главный экран показывает выбранный сервер, а туннель живёт на другом).
    int lastConnectedServerIndex() const
    {
        return m_settings.value("Conf/lastConnectedServerIndex", -1).toInt();
    }
    void setLastConnectedServerIndex(int index)
    {
        m_settings.setValue("Conf/lastConnectedServerIndex", index);
    }

    void setLastConnectedEndpoint(const QString &ip)
    {
        m_settings.setValue("Conf/lastConnectedEndpoint", ip);
    }

    // Порт того адреса (у пула у каждого IP свой порт): без него «быстрый путь»
    // на реконнекте тыкал бы в дефолтный порт и падал.
    int lastConnectedPort() const
    {
        return m_settings.value("Conf/lastConnectedPort", 0).toInt();
    }
    void setLastConnectedPort(int port)
    {
        m_settings.setValue("Conf/lastConnectedPort", port);
    }

    // Фидбек, который не ушёл из-за отсутствия сети: копим и отправляем позже,
    // иначе юзер пишет в пустоту и думает, что мы его игнорируем.
    QJsonArray pendingFeedback() const
    {
        return QJsonDocument::fromJson(m_settings.value("Conf/pendingFeedback").toString().toUtf8()).array();
    }
    void setPendingFeedback(const QJsonArray &items)
    {
        m_settings.setValue("Conf/pendingFeedback",
                            QString::fromUtf8(QJsonDocument(items).toJson(QJsonDocument::Compact)));
    }

    // История попыток подключения (последние 20): время, адрес, порт, итог.
    // Нужна отчёту — по ней видно, что юзер шесть раз тыкал в разные ноды,
    // а не «просто не работает».
    QJsonArray connectAttempts() const
    {
        return QJsonDocument::fromJson(m_settings.value("Conf/connectAttempts").toString().toUtf8()).array();
    }
    void addConnectAttempt(const QJsonObject &entry)
    {
        QJsonArray attempts = connectAttempts();
        attempts.append(entry);
        while (attempts.size() > 20) {
            attempts.removeFirst();
        }
        m_settings.setValue("Conf/connectAttempts",
                            QString::fromUtf8(QJsonDocument(attempts).toJson(QJsonDocument::Compact)));
    }
    void setLastAppliedMtu(int mtu)
    {
        if (lastAppliedMtu() != mtu) {
            m_settings.setValue("Conf/lastAppliedMtu", mtu);
            emit lastAppliedMtuChanged();
        }
    }

    bool isReconnectUntilCancelled() const
    {
        return m_settings.value("Conf/reconnectUntilCancelled", true).toBool();
    }
    void setReconnectUntilCancelled(bool enabled)
    {
        m_settings.setValue("Conf/reconnectUntilCancelled", enabled);
        emit reconnectUntilCancelledChanged(enabled);
    }

    // Проверка «интернет реально идёт» сразу после подключения: DNS-запрос через
    // туннель. По умолчанию включена — именно она ловит односторонний трафик,
    // когда handshake прошёл, а данные не ходят.
    bool isPostConnectCheckEnabled() const
    {
        return m_settings.value("Conf/postConnectCheck", true).toBool();
    }
    void setPostConnectCheckEnabled(bool enabled)
    {
        m_settings.setValue("Conf/postConnectCheck", enabled);
        emit postConnectCheckChanged(enabled);
    }

    // Последний случай «подключено, но данные не идут» (адрес, причина, время) —
    // для отчёта: иначе в поддержке видно только «соединено».
    QString lastNoDataInfo() const
    {
        return m_settings.value("Conf/lastNoData").toString();
    }
    void setLastNoDataInfo(const QString &info)
    {
        m_settings.setValue("Conf/lastNoData", info);
    }

    // Телеметрия блокировок (отчёт по серверу / скан всех адресов / автосбор сессии).
    // По умолчанию выключена: это исходящие данные о сети пользователя.
    // Живые счётчики трафика текущей сессии: только в памяти, в отчёт попадают
    // как tunnel.transport_bytes. Пишутся из ConnectionController на bytesChanged.
    void setLiveTraffic(qint64 rx, qint64 tx)
    {
        m_liveRxBytes = rx;
        m_liveTxBytes = tx;
    }
    qint64 liveRxBytes() const { return m_liveRxBytes; }
    qint64 liveTxBytes() const { return m_liveTxBytes; }

    // Сводка прошлой сессии (пишется при разрыве, читается в отчёте как prev_session)
    void setPrevSession(const QJsonObject &session)
    {
        m_settings.setValue("Conf.prevSession", QString::fromUtf8(QJsonDocument(session).toJson(QJsonDocument::Compact)));
        m_settings.sync();
    }
    QJsonObject prevSession() const
    {
        const QString raw = m_settings.value("Conf.prevSession").toString();
        return raw.isEmpty() ? QJsonObject() : QJsonDocument::fromJson(raw.toUtf8()).object();
    }

    // Экспериментальные фичи (сейчас — сплит-туннель по сервисам): по умолчанию
    // выключены, включаются тумблером в «Диагностике».
    void clearLastGoodEndpointFor(const QString &key)
    {
        if (key.isEmpty()) {
            return;
        }
        QJsonObject all = lastGoodEndpoints();
        if (!all.contains(key)) {
            return;
        }
        all.remove(key);
        m_settings.setValue("Conf.lastGoodEndpoints",
                            QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact)));
        m_settings.sync();
    }

    QString debugTimeline() const
    {
        return m_settings.value("Conf.dbgTimeline").toString();
    }
    void setDebugTimeline(const QString &value)
    {
        m_settings.setValue("Conf.dbgTimeline", value);
        m_settings.sync();
    }

    void setDebugDial(const QString &value)
    {
        m_settings.setValue("Conf.dbgDial", value);
        m_settings.sync();
    }

    // Память «где строка успешно поднималась» — по идентичности строки
    // (connection_uuid), а не глобально: иначе при переключении RU↔EU память
    // терялась и каждый коннект шёл полным алгоритмом.
    QJsonObject lastGoodEndpoints() const
    {
        return QJsonDocument::fromJson(m_settings.value("Conf.lastGoodEndpoints").toString().toUtf8()).object();
    }
    QJsonObject lastGoodEndpointFor(const QString &key) const
    {
        return lastGoodEndpoints().value(key).toObject();
    }
    void setLastGoodEndpointFor(const QString &key, const QString &ip, int port)
    {
        if (key.isEmpty() || ip.isEmpty()) {
            return;
        }
        QJsonObject all = lastGoodEndpoints();
        QJsonObject entry;
        entry.insert("ip", ip);
        entry.insert("port", port);
        all.insert(key, entry);
        m_settings.setValue("Conf.lastGoodEndpoints",
                            QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact)));
        m_settings.sync();
    }

    bool isExperimentalFeaturesEnabled() const
    {
        return m_settings.value("Conf.experimentalFeatures", false).toBool();
    }
    void setExperimentalFeaturesEnabled(bool enabled)
    {
        m_settings.setValue("Conf.experimentalFeatures", enabled);
        m_settings.sync();
    }

    // Одноразовый вопрос про телеметрию после первого успешного подключения.
    bool isTelemetryPromptShown() const
    {
        return m_settings.value("Conf/telemetryPromptShown", false).toBool();
    }
    void setTelemetryPromptShown(bool shown)
    {
        m_settings.setValue("Conf/telemetryPromptShown", shown);
        m_settings.sync();
    }

    bool isTelemetryEnabled() const
    {
        return m_settings.value("Conf/telemetryEnabled", false).toBool();
    }
    void setTelemetryEnabled(bool enabled)
    {
        m_settings.setValue("Conf/telemetryEnabled", enabled);
        emit telemetryEnabledChanged(enabled);
    }

    QDateTime getLogEnableDate();
    void setLogEnableDate(QDateTime date);

    enum RouteMode {
        VpnAllSites,
        VpnOnlyForwardSites,
        VpnAllExceptSites
    };
    Q_ENUM(RouteMode)

    QString routeModeString(RouteMode mode) const;

    RouteMode routeMode() const;
    void setRouteMode(RouteMode mode) { m_settings.setValue("Conf/routeMode", mode); }

    bool isSitesSplitTunnelingEnabled() const;
    void setSitesSplitTunnelingEnabled(bool enabled);

    QVariantMap vpnSites(RouteMode mode) const
    {
        return m_settings.value("Conf/" + routeModeString(mode)).toMap();
    }
    void setVpnSites(RouteMode mode, const QVariantMap &sites)
    {
        m_settings.setValue("Conf/" + routeModeString(mode), sites);
    }
    bool addVpnSite(RouteMode mode, const QString &site, const QString &ip = "");
    void addVpnSites(RouteMode mode, const QMap<QString, QString> &sites); // map <site, ip>
    QStringList getVpnIps(RouteMode mode) const;
    void removeVpnSite(RouteMode mode, const QString &site);

    void addVpnIps(RouteMode mode, const QStringList &ip);
    void removeVpnSites(RouteMode mode, const QStringList &sites);
    void removeAllVpnSites(RouteMode mode);

    bool useAmneziaDns() const
    {
        return m_settings.value("Conf/useAmneziaDns", true).toBool();
    }
    void setUseAmneziaDns(bool enabled)
    {
        m_settings.setValue("Conf/useAmneziaDns", enabled);
    }

    QString primaryDns() const;
    QString secondaryDns() const;

    // When enabled, these client-side DNS servers replace the values sent by
    // every server. When disabled, the same values remain the fallback for
    // configs that do not carry valid DNS servers of their own.
    bool isDnsOverrideEnabled() const
    {
        return m_settings.value("Conf/dnsOverrideEnabled", false).toBool();
    }
    void setDnsOverrideEnabled(bool enabled)
    {
        m_settings.setValue("Conf/dnsOverrideEnabled", enabled);
        m_settings.sync();
    }

    // QString primaryDns() const { return m_primaryDns; }
    void setPrimaryDns(const QString &primaryDns)
    {
        m_settings.setValue("Conf/primaryDns", primaryDns);
    }

    // QString secondaryDns() const { return m_secondaryDns; }
    void setSecondaryDns(const QString &secondaryDns)
    {
        m_settings.setValue("Conf/secondaryDns", secondaryDns);
    }

    QString serversProtocolFilter() const
    {
        return m_settings.value("Conf/serversProtocolFilter", QString()).toString();
    }
    void setServersProtocolFilter(const QString &filter)
    {
        m_settings.setValue("Conf/serversProtocolFilter", filter);
    }

    QString serversEnvFilter() const
    {
        return m_settings.value("Conf/serversEnvFilter", QString()).toString();
    }
    void setServersEnvFilter(const QString &filter)
    {
        m_settings.setValue("Conf/serversEnvFilter", filter);
    }

    QString serversSubscriptionFilter() const
    {
        return m_settings.value("Conf/serversSubscriptionFilter", QString()).toString();
    }
    void setServersSubscriptionFilter(const QString &filter)
    {
        m_settings.setValue("Conf/serversSubscriptionFilter", filter);
    }

    qint64 lastSubscriptionRefresh() const
    {
        return m_settings.value("Conf/lastSubscriptionRefresh", 0).toLongLong();
    }
    void setLastSubscriptionRefresh(qint64 timestamp)
    {
        m_settings.setValue("Conf/lastSubscriptionRefresh", timestamp);
    }

    // Catalog versioning: the client polls GET v1/catalog/version and reloads
    // the subscription feed only when the hash actually changed.
    QString lastCatalogVersion() const
    {
        return m_settings.value("Conf/lastCatalogVersion").toString();
    }
    void setLastCatalogVersion(const QString &version)
    {
        m_settings.setValue("Conf/lastCatalogVersion", version);
    }
    bool isAutoServerListUpdateEnabled() const
    {
        return m_settings.value("Conf/autoServerListUpdate", true).toBool();
    }
    void setAutoServerListUpdateEnabled(bool enabled)
    {
        m_settings.setValue("Conf/autoServerListUpdate", enabled);
    }

    // Subscription ids the app has ever imported. Rows can legitimately
    // disappear (a grant with no card protocols, a wiped list), and the id used
    // to live only in those rows — dropping them lost the subscription for good,
    // so the reload then answered "no subscription id found" and the list stayed
    // empty. The feed is the durable place for the handle.
    //
    // A subscription id is a UUID, and only UUIDs come back: the list used to
    // keep whatever the import field was given, so a typo like `qwe` became a
    // permanent entry. Every reload then asked the api for it, the api answered
    // 400, and the app showed "Could not load servers (400)" underneath a mascot
    // flying "Servers loaded" for the subscriptions that did answer.
    QStringList knownSubscriptions() const
    {
        const QStringList stored = m_settings.value("Conf/knownSubscriptions").toStringList();
        QStringList valid;
        valid.reserve(stored.size());
        for (const QString &id : stored) {
            if (isSubscriptionId(id)) {
                valid.append(id);
            }
        }
        return valid;
    }

    void rememberSubscription(const QString &id)
    {
        if (!isSubscriptionId(id)) {
            if (!id.trimmed().isEmpty()) {
                qWarning() << "[SUBSCRIPTIONS] not a subscription id, ignoring:" << id;
            }
            return;
        }
        QStringList list = knownSubscriptions();
        const QStringList stored = m_settings.value("Conf/knownSubscriptions").toStringList();
        if (!list.contains(id)) {
            list.append(id);
            m_settings.setValue("Conf/knownSubscriptions", list);
        } else if (list.size() != stored.size()) {
            // the stored list carried a malformed entry: rewrite it without one,
            // so the typo stops being asked for on every reload
            qWarning() << "[SUBSCRIPTIONS] pruning malformed remembered ids:" << stored.size()
                       << "->" << list.size();
            m_settings.setValue("Conf/knownSubscriptions", list);
        }
    }


    // Emergency endpoints from `frkn://e/` links, keyed by subscription id.
    //
    // A link exists because the declared api mirrors are unreachable for this
    // user: it names the one host that still answers. The entry therefore lives
    // in the head of the api chain until a declared mirror answers again, and
    // carries the link's own expiry as a hard stop — an emergency host must not
    // outlive the incident by months.
    QJsonObject emergencyEndpoints() const
    {
        const QString raw = m_settings.value("Conf/emergencyEndpoints").toString();
        return raw.isEmpty() ? QJsonObject() : QJsonDocument::fromJson(raw.toUtf8()).object();
    }

    void setEmergencyEndpoint(const QString &subscriptionId, const QString &baseUrl, qint64 expiresAt,
                              qint64 epoch)
    {
        if (baseUrl.trimmed().isEmpty()) {
            return;
        }
        QJsonObject all = emergencyEndpoints();
        QJsonObject entry;
        entry[QStringLiteral("u")] = baseUrl;
        entry[QStringLiteral("exp")] = static_cast<double>(expiresAt);
        entry[QStringLiteral("epoch")] = static_cast<double>(epoch);
        entry[QStringLiteral("head")] = true;
        all[subscriptionId] = entry;
        m_settings.setValue("Conf/emergencyEndpoints",
                            QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact)));
        m_settings.sync();
        qInfo().noquote() << "[EMERGENCY] endpoint stored for" << subscriptionId << baseUrl
                          << "exp" << expiresAt << "epoch" << epoch;
    }

    void dropEmergencyEndpoint(const QString &subscriptionId)
    {
        QJsonObject all = emergencyEndpoints();
        if (!all.contains(subscriptionId)) {
            return;
        }
        all.remove(subscriptionId);
        m_settings.setValue("Conf/emergencyEndpoints",
                            QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact)));
        m_settings.sync();
        qInfo().noquote() << "[EMERGENCY] endpoint dropped for" << subscriptionId;
    }

    /// Demote (head -> tail) or promote (tail -> head) one entry. A demoted
    /// endpoint stays on the device: the incident may be only partly over.
    void setEmergencyEndpointHead(const QString &subscriptionId, bool head)
    {
        QJsonObject all = emergencyEndpoints();
        if (!all.contains(subscriptionId)) {
            return;
        }
        QJsonObject entry = all.value(subscriptionId).toObject();
        if (entry.value(QStringLiteral("head")).toBool() == head) {
            return;
        }
        entry[QStringLiteral("head")] = head;
        all[subscriptionId] = entry;
        m_settings.setValue("Conf/emergencyEndpoints",
                            QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact)));
        m_settings.sync();
        qInfo().noquote() << "[EMERGENCY] endpoint" << (head ? "promoted to head" : "demoted to tail")
                          << subscriptionId;
    }

    /// Subscription ids that currently carry an emergency endpoint.
    QStringList emergencySubscriptions() const
    {
        return emergencyEndpoints().keys();
    }

    /// Endpoints still worth dialling, most recent first. Expired entries are
    /// dropped here so a stale link cannot keep a dead host in the chain.
    QStringList activeEmergencyEndpoints()
    {
        QJsonObject all = emergencyEndpoints();
        QStringList head;
        QStringList tail;
        bool changed = false;
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        for (auto it = all.begin(); it != all.end(); ++it) {
            const QJsonObject entry = it.value().toObject();
            const QString url = entry.value(QStringLiteral("u")).toString();
            const qint64 exp = static_cast<qint64>(entry.value(QStringLiteral("exp")).toDouble());
            if (url.isEmpty() || (exp > 0 && now > exp)) {
                qInfo().noquote() << "[EMERGENCY] dropping expired endpoint for" << it.key();
                it = all.erase(it);
                changed = true;
                continue;
            }
            if (entry.value(QStringLiteral("head")).toBool()) {
                head.append(url);
            } else {
                tail.append(url);
            }
        }
        if (changed) {
            m_settings.setValue("Conf/emergencyEndpoints",
                                QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact)));
            m_settings.sync();
        }
        head.append(tail);
        return head;
    }

    QVariantMap absentSubscriptionNodes() const
    {
        return m_settings.value("Conf/absentSubscriptionNodes").toMap();
    }
    void setAbsentSubscriptionNodes(const QVariantMap &nodes)
    {
        m_settings.setValue("Conf/absentSubscriptionNodes", nodes);
    }

    // "Auto-select" entry in the server list: on connect the best server is
    // picked by protocol priority + health probe latency (see ConnectionController)
    bool isAutoServerSelection() const
    {
        return m_settings.value("Conf/autoServerSelection", false).toBool();
    }
    void setAutoServerSelection(bool enabled)
    {
        m_settings.setValue("Conf/autoServerSelection", enabled);
    }

    // The exact latency is on by default: the coloured dot alone cannot tell a
    // 40 ms node from a 300 ms one, and that is the number users act on. An
    // explicit `false` from the toggle is preserved as-is.
    bool isServerPingTextVisible() const
    {
        return m_settings.value("Conf/showServerPingText", true).toBool();
    }
    void setServerPingTextVisible(bool visible)
    {
        m_settings.setValue("Conf/showServerPingText", visible);
    }

    QString splitPresetsVersion() const
    {
        return m_settings.value("Conf/splitPresetsVersion", QString()).toString();
    }
    void setSplitPresetsVersion(const QString &version)
    {
        m_settings.setValue("Conf/splitPresetsVersion", version);
    }
    QString splitPresetsCache() const
    {
        return m_settings.value("Conf/splitPresetsCache", QString()).toString();
    }
    void setSplitPresetsCache(const QString &cache)
    {
        m_settings.setValue("Conf/splitPresetsCache", cache);
    }
    QStringList splitPresetsEnabled() const
    {
        return m_settings.value("Conf/splitPresetsEnabled", QStringList()).toStringList();
    }
    void setSplitPresetsEnabled(const QStringList &enabled)
    {
        m_settings.setValue("Conf/splitPresetsEnabled", enabled);
    }
    // direction of the whole presets section: 1 = via VPN, 2 = bypass VPN (mirrors RouteMode)
    int splitPresetsRouteMode() const
    {
        return m_settings.value("Conf/splitPresetsRouteMode", 1).toInt();
    }
    void setSplitPresetsRouteMode(int mode)
    {
        m_settings.setValue("Conf/splitPresetsRouteMode", mode);
    }

    //    static constexpr char openNicNs5[] = "94.103.153.176";
    //    static constexpr char openNicNs13[] = "144.76.103.143";

    QByteArray backupAppConfig() const
    {
        return m_settings.backupAppConfig();
    }
    bool restoreAppConfig(const QByteArray &cfg)
    {
        return m_settings.restoreAppConfig(cfg);
    }

    QLocale getAppLanguage()
    {
        QString localeStr = m_settings.value("Conf/appLanguage", QLocale::system().name()).toString();
        return QLocale(localeStr);
    };
    void setAppLanguage(QLocale locale)
    {
        m_settings.setValue("Conf/appLanguage", locale.name());
    };

    bool isScreenshotsEnabled() const
    {
        // Always on: the setting was removed from the UI, and old installs may
        // still carry Conf/screenshotsEnabled=false.
        return true;
    }
    void setScreenshotsEnabled(bool enabled)
    {
        m_settings.setValue("Conf/screenshotsEnabled", enabled);
        emit screenshotsEnabledChanged(enabled);
    }

    void clearSettings();

    enum AppsRouteMode {
        VpnAllApps,
        VpnOnlyForwardApps,
        VpnAllExceptApps
    };
    Q_ENUM(AppsRouteMode)

    QString appsRouteModeString(AppsRouteMode mode) const;

    AppsRouteMode getAppsRouteMode() const;
    void setAppsRouteMode(AppsRouteMode mode);

    QVector<InstalledAppInfo> getVpnApps(AppsRouteMode mode) const;
    void setVpnApps(AppsRouteMode mode, const QVector<InstalledAppInfo> &apps);

    bool isAppsSplitTunnelingEnabled() const;
    void setAppsSplitTunnelingEnabled(bool enabled);

    bool isKillSwitchEnabled() const;
    void setKillSwitchEnabled(bool enabled);

    // false (default): LAN is routed around the tunnel; true: LAN goes through the VPN
    bool isRouteLanThroughVpn() const;
    void setRouteLanThroughVpn(bool enabled);

    bool isStrictKillSwitchEnabled() const;
    void setStrictKillSwitchEnabled(bool enabled);

    QString getInstallationUuid(const bool needCreate);

    void resetGatewayEndpoint();
    void setGatewayEndpoint(const QString &endpoint);
    void setDevGatewayEndpoint();
    QString getGatewayEndpoint(bool isTestPurchase = false);
    QString getGatewayEndpointFallback(bool isTestPurchase = false);
    /// Full endpoint chain, in the order requests must try them.
    QStringList getGatewayEndpoints(bool isTestPurchase = false);
    bool isDevGatewayEnv(bool isTestPurchase = false);
    void toggleDevGatewayEnv(bool enabled);

    bool isHomeAdLabelVisible();
    void disableHomeAdLabel();

    bool isPremV1MigrationReminderActive();
    void disablePremV1MigrationReminder();
    
    QStringList allowedDnsServers() const;
    void setAllowedDnsServers(const QStringList &servers);

    /// Local subnets that must bypass the tunnel ("Conf/localSubnetExclusions").
    ///
    /// Stored normalized (see NetworkUtilities::normalizeSubnetExclusions):
    /// CIDR entries of both families, no duplicates, no `/0`, bare addresses
    /// widened to /32 or /128. An empty list means "no local exceptions".
    /// These entries always win over the site/preset split tunneling "via VPN"
    /// choice — they are not a split-tunneling direction, they are a route
    /// around the tunnel.
    QStringList localSubnetExclusions() const;
    void setLocalSubnetExclusions(const QStringList &subnets);

    bool frknDarkMode() const { return m_settings.value("FRKN/darkMode", true).toBool(); }
    void setFrknDarkMode(bool enabled) { m_settings.setValue("FRKN/darkMode", enabled); }

private:
    qint64 m_liveRxBytes = 0;
    qint64 m_liveTxBytes = 0;

signals:
    void saveLogsChanged(bool enabled);
    void screenshotsEnabledChanged(bool enabled);

    void telemetryEnabledChanged(bool enabled);
    void reconnectUntilCancelledChanged(bool enabled);
    void postConnectCheckChanged(bool enabled);
    void mtuOverrideChanged(int mtu);
    void poolDisabledIpsChanged();
    void lastAppliedMtuChanged();
    void endpointTogglesAllowedChanged();
    void serverRemoved(int serverIndex);
    void settingsCleared();

private:
    void setInstallationUuid(const QString &uuid);

    // A subscription id is a UUID (`f76c2814-f9ed-4a40-a231-d34ec51f7584`). The
    // import field takes free text, so a typo must be rejected at the door
    // instead of being remembered and asked for on every reload.
    static bool isSubscriptionId(const QString &id)
    {
        const QString trimmed = id.trimmed();
        if (trimmed.isEmpty()) {
            return false;
        }
        const QUuid uuid = QUuid::fromString(trimmed);
        return !uuid.isNull();
    }

    mutable SecureQSettings m_settings;

    QString m_gatewayEndpoint;
};

#endif // SETTINGS_H

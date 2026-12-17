#include "ui/controllers/subscriptionsInfoController.h"

#if defined(Q_OS_IOS)
#include "platforms/ios/ios_controller.h"
#endif

#include <QCoreApplication>
#include <QLocale>

#include <QClipboard>
#include <QDateTime>
#include <QDebug>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSet>
#include <QTimer>
#include <QVariantMap>
#include <QtConcurrent/QtConcurrent>

#include "core/api/apiDefs.h"
#include "core/controllers/gatewayController.h"
#include "core/controllers/peersController.h"
#include "core/defs.h"
#include "dopamine_application.h"
#include "settings.h"
#include "ui/models/servers_model.h"
#include "version.h"

namespace
{
namespace configKey
{
constexpr char apiConfig[] = "api_config";
constexpr char authData[] = "auth_data";
constexpr char apiKey[] = "api_key";
constexpr char shareToken[] = "share_token";
constexpr char serviceType[] = "service_type";
constexpr char userCountryCode[] = "user_country_code";
constexpr char peerSubscriptionId[] = "peerSubscriptionId";
} // namespace configKey

// One subscription as the api sees it, before it becomes a QML row.
struct SubscriptionSource
{
    QString id;
    QString serviceType;
    QString userCountryCode;
    bool isTestPurchase = false;
};

struct SubscriptionRow
{
    QString id;
    QString code;
    QString planTitle;
    QString expiresText;
    QString usedText;
    QString limitText; // empty: no limit
    bool expired = false;
    bool hasDetails = false;
    bool hasTraffic = false;

    // Numbers the alert banner works from: a volume package (Super Duper) burns
    // a limit, a term subscription just runs out of days.
    qint64 trafficLimit = -1; // -1 = no limit / unknown
    qint64 usedBytes = 0;
    QDateTime expiresAt;
    bool isVolumePackage = false;
};

QString formatGb(qint64 bytes)
{
    const double gib = static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0);
    if (gib < 1.0) {
        const double mib = static_cast<double>(bytes) / (1024.0 * 1024.0);
        return QStringLiteral("%1 MB").arg(QString::number(mib, 'f', mib < 10.0 ? 1 : 0));
    }
    return QStringLiteral("%1 GB").arg(QString::number(gib, 'f', gib < 10.0 ? 1 : 0));
}

// Product name for a plan kind. The api titles an unknown plan «Доступ»
// (`plans::title(None)`), which is a fallback string, not something a customer
// bought — the app names the two plans we sell itself.
QString planTitleFor(const QString &planKind, const QString &serverTitle)
{
    const QString kind = planKind.toLower();
    if (kind == QStringLiteral("lite")) {
        return QStringLiteral("Super Duper");
    }
    if (kind == QStringLiteral("standard")) {
        return QStringLiteral("Standard");
    }
    if (!serverTitle.isEmpty()) {
        return serverTitle;
    }
    if (!planKind.isEmpty() && planKind.compare(QStringLiteral("Доступ"), Qt::CaseInsensitive) != 0) {
        return planKind;
    }
    return {};
}

// `traffic_limit: null` means "no limit" on the peers plane: PeersController
// keeps it as -1.
QString formatLimit(qint64 limit)
{
    if (limit < 0) {
        return {};
    }
    return formatGb(limit);
}

// Plain (not enveloped) GET: the share code is served by a public endpoint.
QString fetchShortCode(const QString &subscriptionId)
{
    QNetworkAccessManager manager; // lives in the worker thread on purpose
    QNetworkRequest request(QUrl(QStringLiteral("https://api.frkn.org/short?subscription_id=") + subscriptionId));
    request.setRawHeader("Accept", "application/json");
    request.setTransferTimeout(10000);

    QNetworkReply *reply = manager.get(request);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    // Transfer timeout does not fire on every platform before the socket is up.
    QTimer::singleShot(12000, &loop, &QEventLoop::quit);
    loop.exec();

    if (!reply->isFinished()) {
        reply->abort();
    }
    if (reply->error() != QNetworkReply::NoError) {
        qWarning() << "[SUBSCRIPTIONS] short code fetch failed:" << reply->errorString();
        reply->deleteLater();
        return {};
    }

    const QJsonObject body = QJsonDocument::fromJson(reply->readAll()).object();
    reply->deleteLater();

    QString code = body.value(QStringLiteral("code")).toString();
    if (code.isEmpty()) {
        code = body.value(QStringLiteral("short_code")).toString();
    }
    return code;
}

// Old v1 subscriptions: expiry (and traffic, when the backend sends it) come
// from account_info. Same payload shape as ApiSettingsController::getAccountInfo.
bool fetchAccountInfo(Settings &settings, QSharedPointer<GatewayController> &gateway,
                      const SubscriptionSource &source, SubscriptionRow &row)
{
    QJsonObject authData;
    authData[QLatin1String(configKey::apiKey)] = source.id;
    authData[QStringLiteral("id")] = source.id;

    QJsonObject payload;
    payload[QStringLiteral("user_country_code")] = source.userCountryCode;
    payload[QStringLiteral("service_type")] = source.serviceType;
    payload[QStringLiteral("auth_data")] = authData;
    payload[QStringLiteral("cli_version")] = QString(APP_VERSION);
    payload[QStringLiteral("app_language")] = settings.getAppLanguage().name().split("_").first();

    QByteArray body;
    if (gateway->post(QStringLiteral("%1v1/account_info"), payload, body) != ErrorCode::NoError) {
        return false;
    }

    const QJsonObject info = QJsonDocument::fromJson(body).object();
    if (info.isEmpty()) {
        return false;
    }

    row.planTitle = info.value(QStringLiteral("subscription_description")).toString();

    const QString endDate = info.value(QStringLiteral("subscription_end_date")).toString();
    QDateTime expiresAt = QDateTime::fromString(endDate, Qt::ISODateWithMs);
    if (!expiresAt.isValid()) {
        expiresAt = QDateTime::fromString(endDate, Qt::ISODate);
    }
    if (expiresAt.isValid()) {
        const QDateTime local = expiresAt.toLocalTime();
        row.expiresText = local.toString(QStringLiteral("d MMM yyyy"));
        row.expired = local < QDateTime::currentDateTime();
    }

    // The v1 payload is not guaranteed to carry traffic counters; read the
    // names the backend has used so far and leave the line empty otherwise.
    auto bytesOf = [&info](const QStringList &keys, bool &found) {
        for (const QString &key : keys) {
            const QJsonValue value = info.value(key);
            if (value.isUndefined()) {
                continue;
            }
            found = true;
            if (value.isNull()) {
                return qint64(-1); // null limit / unknown counter
            }
            return static_cast<qint64>(value.toDouble(0));
        }
        return qint64(-1);
    };

    bool hasUsed = false;
    // Total traffic of the subscription, all time, all envs — the number the
    // cabinet shows. `downlink`+`uplink` is the full pipe; the per-grant
    // `used_bytes` (day-only) would read as a few MB next to the cabinet's GB.
    qint64 used = bytesOf({ QStringLiteral("downlink"), QStringLiteral("used_bytes"), QStringLiteral("traffic_used") }, hasUsed);
    const qint64 uplink = bytesOf({ QStringLiteral("uplink") }, hasUsed);
    if (uplink > 0) {
        used += uplink;
    }
    bool hasLimit = false;
    const qint64 limit = bytesOf({ QStringLiteral("traffic_limit"), QStringLiteral("traffic_limit_bytes") },
                                 hasLimit);

    if (hasUsed || hasLimit) {
        row.hasTraffic = true;
        row.usedText = formatGb(used > 0 ? used : 0);
    }
    if (hasLimit) {
        row.limitText = limit > 0 ? formatGb(limit) : QString();
    }
    row.usedBytes = used > 0 ? used : 0;
    row.trafficLimit = limit;
    row.expiresAt = expiresAt;
    const QString planKind = info.value(QStringLiteral("plan_kind")).toString();
    row.isVolumePackage = planKind.compare(QStringLiteral("lite"), Qt::CaseInsensitive) == 0;

    row.hasDetails = true;
    return true;
}

SubscriptionRow fetchSubscription(Settings &settings, const SubscriptionSource &source)
{
    SubscriptionRow row;
    row.id = source.id;

    auto gateway = QSharedPointer<GatewayController>::create(
            settings.getGatewayEndpoint(source.isTestPurchase), settings.isDevGatewayEnv(source.isTestPurchase),
            apiDefs::requestTimeoutMsecs, false);

    frkn::peers::PeersController peers(gateway.get());
    QVector<frkn::peers::PoolCard> cards;
    QVector<frkn::peers::AccessInfo> access;
    const auto code = peers.locations(source.id, cards, access);
    if (code == ErrorCode::NoError && !access.isEmpty()) {
        auto info = access.first();
        row.planTitle = info.planTitle.isEmpty() ? info.plan : info.planTitle;
        if (info.expiresAt.isValid()) {
            const QDateTime local = info.expiresAt.toLocalTime();
            row.expiresText = local.toString(QStringLiteral("d MMM yyyy"));
            row.expired = local < QDateTime::currentDateTime();
        }
        row.hasTraffic = true;
        row.usedBytes = info.usedBytes > 0 ? info.usedBytes : 0;
        row.trafficLimit = info.trafficLimit;
        row.expiresAt = info.expiresAt;
        const QString planName = info.plan.isEmpty() ? info.planTitle : info.plan;
        row.isVolumePackage = planName.compare(QStringLiteral("lite"), Qt::CaseInsensitive) == 0
                || planName.compare(QStringLiteral("super duper"), Qt::CaseInsensitive) == 0;
        // The peers plane counts used_bytes per grant per day — a few MB for a
        // fresh day. The cabinet shows the subscription's total, so the app
        // fetches the same `GET /subscription/{id}` and takes `downlink`+`uplink`
        // from it instead of summing the day counters.
        qint64 totalBytes = info.usedBytes > 0 ? info.usedBytes : 0;
        {
            QNetworkAccessManager manager;
            QNetworkRequest request(QUrl(QStringLiteral("https://api.frkn.org/subscription/") + source.id));
            request.setRawHeader("Accept", "application/json");
            // This wait blocks a worker thread, so its ceiling is the iOS
            // watchdog budget, not a UX preference: a request still in flight at
            // exit made QThreadPool::waitForDone() outlive the 5 s iOS grants and
            // the app was SIGKILLed (0x8BADF00D) on the way out.
            request.setTransferTimeout(2200);
            QNetworkReply *reply = manager.get(request);
            QEventLoop loop;
            QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
            QTimer::singleShot(2200, &loop, &QEventLoop::quit);
            loop.exec();
            if (reply->error() == QNetworkReply::NoError) {
                const QJsonObject sub = QJsonDocument::fromJson(reply->readAll()).object();
                const qint64 downlink = static_cast<qint64>(sub.value(QStringLiteral("downlink")).toDouble(0));
                const qint64 uplink = static_cast<qint64>(sub.value(QStringLiteral("uplink")).toDouble(0));
                if (downlink + uplink > 0) {
                    totalBytes = downlink + uplink;
                }

                // The grant does not always carry the plan or the limit: older
                // grants were written with plan = NULL and traffic_limit = NULL,
                // and the api then titles the plan «Доступ» (a fallback string,
                // not a product) and the row shows no traffic limit at all. The
                // subscription behind it knows both, and this request already
                // asked for it.
                const qint64 subLimit = static_cast<qint64>(sub.value(QStringLiteral("limit_bytes")).toDouble(0));
                if (subLimit > 0) {
                    info.trafficLimit = subLimit;
                }
                info.plan = sub.value(QStringLiteral("plan_kind")).toString();
                const QJsonObject product = sub.value(QStringLiteral("product")).toObject();
                if (info.plan.isEmpty()) {
                    info.plan = product.value(QStringLiteral("kind")).toString();
                }
                if (!info.plan.isEmpty()) {
                    info.planTitle = planTitleFor(info.plan, product.value(QStringLiteral("title")).toString());
                }
            }
            reply->deleteLater();
        }
        row.planTitle = info.planTitle.isEmpty() ? info.plan : info.planTitle;
        row.isVolumePackage = info.plan.compare(QStringLiteral("lite"), Qt::CaseInsensitive) == 0;
        row.trafficLimit = info.trafficLimit;
        row.usedText = formatGb(totalBytes);
        row.limitText = formatLimit(info.trafficLimit);
        row.hasDetails = true;
    } else {
        // No peers grant: an old v1 subscription, ask account_info instead.
        fetchAccountInfo(settings, gateway, source, row);
    }

    row.code = fetchShortCode(source.id);
    return row;
}

QVariantMap rowToMap(const SubscriptionRow &row)
{
    QVariantMap map;
    map[QStringLiteral("id")] = row.id;
    map[QStringLiteral("code")] = row.code;
    map[QStringLiteral("planTitle")] = row.planTitle;
    map[QStringLiteral("expiresText")] = row.expiresText;
    map[QStringLiteral("expired")] = row.expired;
    map[QStringLiteral("usedText")] = row.usedText;
    map[QStringLiteral("limitText")] = row.limitText;
    map[QStringLiteral("hasTraffic")] = row.hasTraffic;
    map[QStringLiteral("trafficLimit")] = row.trafficLimit;
    map[QStringLiteral("usedBytes")] = row.usedBytes;
    map[QStringLiteral("expiresAt")] = row.expiresAt;
    map[QStringLiteral("isVolumePackage")] = row.isVolumePackage;
    map[QStringLiteral("hasDetails")] = row.hasDetails;
    return map;
}
} // namespace

SubscriptionsInfoController::SubscriptionsInfoController(QSharedPointer<ServersModel> serversModel,
                                                         std::shared_ptr<Settings> settings, QObject *parent)
    : QObject(parent), m_serversModel(std::move(serversModel)), m_settings(std::move(settings))
{
    // Qt's QCoreApplication destructor waits for the global thread pool
    // (`QThreadPool::waitForDone`). A refresh still in flight makes that wait
    // long enough for the iOS watchdog to kill the app on quit — the SIGKILL
    // reports all sit in QWaitCondition::wait under ~QGuiApplication. Cancelling
    // at quit lets the worker bail between subscriptions instead.
    if (auto *app = QCoreApplication::instance()) {
        connect(app, &QCoreApplication::aboutToQuit, this, [this]() {
            m_cancelled->store(true);
        });
    }

    // The home banner works off these rows, and the rows used to be loaded only
    // when the Subscriptions page was opened — so a package that ran out stayed
    // silent until the user went looking. One delayed refresh after startup is
    // enough: it is also what feeds the local notification on a fresh launch.
    QTimer::singleShot(12000, this, [this]() {
        refresh();
    });
}

void SubscriptionsInfoController::refresh()
{
    if (!m_serversModel || !m_settings || m_busy) {
        return;
    }

    // Collecting the ids touches the model: GUI thread only. The list is
    // rebuilt from scratch every time, so a subscription that was replaced or
    // removed since the last refresh cannot leak its id into the new list.
    m_subscriptions.clear();
    emit subscriptionsChanged();

    QVector<SubscriptionSource> sources;
    QSet<QString> seen;
    for (int i = 0; i < m_serversModel->rowCount(); ++i) {
        const QJsonObject row = m_serversModel->serverRow(i);
        const QJsonObject apiConfig = row.value(QLatin1String(configKey::apiConfig)).toObject();
        const QJsonObject apiAuthData = apiConfig.value(QLatin1String(configKey::authData)).toObject();
        const QJsonObject rootAuthData = row.value(QLatin1String(configKey::authData)).toObject();

        // Shared connections are somebody else's subscription: they carry a
        // share_token and are not listed here.
        if (apiAuthData.contains(QLatin1String(configKey::shareToken))
            || rootAuthData.contains(QLatin1String(configKey::shareToken))) {
            continue;
        }

        QString id = row.value(QLatin1String(configKey::peerSubscriptionId)).toString();
        if (id.isEmpty()) {
            id = apiAuthData.value(QLatin1String(configKey::apiKey)).toString();
        }
        if (id.isEmpty()) {
            id = rootAuthData.value(QLatin1String(configKey::apiKey)).toString();
        }
        if (id.isEmpty() || seen.contains(id)) {
            continue;
        }
        seen.insert(id);

        SubscriptionSource source;
        source.id = id;
        source.serviceType = apiConfig.value(QLatin1String(configKey::serviceType)).toString();
        source.userCountryCode = apiConfig.value(QLatin1String(configKey::userCountryCode)).toString();
        source.isTestPurchase = apiConfig.value(apiDefs::key::isTestPurchase).toBool(false);
        sources.append(source);
    }

    if (sources.isEmpty()) {
        m_subscriptions.clear();
        emit subscriptionsChanged();
        return;
    }

    setBusy(true);
    auto settings = m_settings;
    auto cancelled = m_cancelled;
    cancelled->store(false);

    auto *watcher = new QFutureWatcher<QVariantList>(this);
    connect(watcher, &QFutureWatcher<QVariantList>::finished, this, [this, watcher, cancelled]() {
        const QVariantList rows = watcher->result();
        watcher->deleteLater();
        setBusy(false);
        // A cancelled refresh must not overwrite the list it was reloading.
        if (cancelled->load()) {
            return;
        }
        applyRows(rows);
    });

    watcher->setFuture(QtConcurrent::run([settings, sources, cancelled]() {
        QVariantList rows;
        for (const auto &source : sources) {
            // Between subscriptions the worker is interruptible: a user who
            // pressed Cancel does not wait for the rest of the list.
            if (cancelled->load()) {
                break;
            }
            rows.append(rowToMap(fetchSubscription(*settings, source)));
        }
        return rows;
    }));
}

void SubscriptionsInfoController::cancel()
{
    if (!m_busy) {
        return;
    }
    m_cancelled->store(true);
    // The spinner goes away at once; the worker's answer is dropped by the
    // finished handler.
    setBusy(false);
}

void SubscriptionsInfoController::applyRows(const QVariantList &rows)
{
    m_subscriptions = rows;
    emit subscriptionsChanged();
    updateAlerts(rows);
}

bool SubscriptionsInfoController::alertsEnabled() const
{
    return m_settings && m_settings->isSubscriptionAlertsEnabled();
}

void SubscriptionsInfoController::setAlertsEnabled(bool enabled)
{
    if (!m_settings || alertsEnabled() == enabled) {
        return;
    }
    m_settings->setSubscriptionAlertsEnabled(enabled);
    emit alertsEnabledChanged();
    // Turning the warnings back on should re-evaluate them right away, and the
    // ones already announced must not fire again for the same state.
    if (enabled) {
        updateAlerts(m_subscriptions);
    } else {
        m_alertVisible = false;
        emit alertChanged();
    }
}

void SubscriptionsInfoController::dismissAlert()
{
    if (!m_alertVisible) {
        return;
    }
    m_alertVisible = false;
    emit alertChanged();
}

namespace {
// The banner works from the row map, so it needs the same numbers the row
// carried from the api — not text.
struct AlertCandidate
{
    int severity = 0;
    QString kind;
    int daysLeft = -1;
    int percent = -1;
    QString planTitle;
    QString key;
    QString notifyTitle;
    QString notifyBody;
};

QString alertText(const QString &ru, const QString &en)
{
    const bool russian = QLocale::system().name().startsWith(QLatin1String("ru"));
    return russian ? ru : en;
}
} // namespace

void SubscriptionsInfoController::updateAlerts(const QVariantList &rows)
{
    AlertCandidate worst;
    const QDateTime now = QDateTime::currentDateTime();

    for (const QVariant &entry : rows) {
        const QVariantMap row = entry.toMap();
        const QString id = row.value(QStringLiteral("id")).toString();
        const QString planTitle = row.value(QStringLiteral("planTitle")).toString();
        const bool volume = row.value(QStringLiteral("isVolumePackage")).toBool();
        const qint64 limit = row.value(QStringLiteral("trafficLimit")).toLongLong();
        const qint64 used = row.value(QStringLiteral("usedBytes")).toLongLong();
        const QDateTime expiresAt = row.value(QStringLiteral("expiresAt")).toDateTime();

        // Volume package: the balance is what ends, and it ends quietly — the
        // user only notices when nothing connects.
        if (volume && limit > 0) {
            const int percent = static_cast<int>((used * 100) / limit);
            if (percent >= 100) {
                AlertCandidate c;
                c.severity = 2;
                c.kind = QStringLiteral("trafficFull");
                c.percent = percent;
                c.planTitle = planTitle;
                c.key = QStringLiteral("traffic-full:") + id;
                c.notifyTitle = alertText(QStringLiteral("Трафик пакета закончился"),
                                          QStringLiteral("Package traffic used up"));
                c.notifyBody = alertText(
                        QStringLiteral("Докупите трафик, чтобы продолжить пользоваться VPN."),
                        QStringLiteral("Buy more traffic to keep using the VPN."));
                if (c.severity > worst.severity) {
                    worst = c;
                }
            } else if (percent >= 90) {
                AlertCandidate c;
                c.severity = 1;
                c.kind = QStringLiteral("traffic90");
                c.percent = percent;
                c.planTitle = planTitle;
                c.key = QStringLiteral("traffic-90:") + id;
                c.notifyTitle = alertText(QStringLiteral("Трафик пакета почти закончился"),
                                          QStringLiteral("Package traffic is almost out"));
                c.notifyBody = alertText(
                        QStringLiteral("Осталось меньше 10% пакета."),
                        QStringLiteral("Less than 10% of the package left."));
                if (c.severity > worst.severity) {
                    worst = c;
                }
            }
        }

        // Term subscription: three days of warning is enough to renew without
        // losing a day, and the last day is the loud one.
        if (expiresAt.isValid()) {
            const qint64 seconds = now.secsTo(expiresAt);
            const int days = static_cast<int>((seconds + 86399) / 86400);
            if (seconds <= 0) {
                AlertCandidate c;
                c.severity = 2;
                c.kind = QStringLiteral("expired");
                c.daysLeft = 0;
                c.planTitle = planTitle;
                c.key = QStringLiteral("expired:") + id + QLatin1Char(':') + expiresAt.toString(Qt::ISODate);
                c.notifyTitle = alertText(QStringLiteral("Подписка закончилась"),
                                          QStringLiteral("Subscription ended"));
                c.notifyBody = alertText(QStringLiteral("Продлите подписку, чтобы вернуть доступ."),
                                         QStringLiteral("Renew to get access back."));
                if (c.severity > worst.severity) {
                    worst = c;
                }
            } else if (days <= 3) {
                AlertCandidate c;
                c.severity = days <= 1 ? 2 : 1;
                c.kind = QStringLiteral("expirySoon");
                c.daysLeft = days;
                c.planTitle = planTitle;
                c.key = QStringLiteral("expiry:") + id + QLatin1Char(':') + expiresAt.toString(Qt::ISODate);
                c.notifyTitle = alertText(QStringLiteral("Подписка скоро закончится"),
                                          QStringLiteral("Subscription ends soon"));
                c.notifyBody = alertText(
                        QStringLiteral("Осталось дней: %1. Продлите заранее.").arg(days),
                        QStringLiteral("%1 day(s) left. Renew in advance.").arg(days));
                if (c.severity > worst.severity) {
                    worst = c;
                }
            }
        }
    }

    const bool visible = worst.severity > 0 && alertsEnabled();
    const bool changed = visible != m_alertVisible || worst.kind != m_alertKind
            || worst.daysLeft != m_alertDaysLeft || worst.percent != m_alertPercent;

    m_alertVisible = visible;
    m_alertKind = worst.kind;
    m_alertSeverity = worst.severity;
    m_alertDaysLeft = worst.daysLeft;
    m_alertPercent = worst.percent;
    m_alertPlanTitle = worst.planTitle;
    m_alertKey = worst.key;
    if (changed) {
        emit alertChanged();
    }

    // One system notification per state, and only while the warning is on: the
    // banner is the in-app channel, this is the one that reaches a closed app.
    if (!worst.severity || !m_settings || !alertsEnabled()) {
        return;
    }
    QStringList shown = m_settings->shownSubscriptionAlerts();
    if (shown.contains(worst.key)) {
        return;
    }
#if defined(Q_OS_IOS)
    IosController::postLocalNotification(worst.notifyTitle, worst.notifyBody);
#else
    Q_UNUSED(worst);
#endif
    shown.append(worst.key);
    m_settings->setShownSubscriptionAlerts(shown);

    // Keep the list from growing forever: a key is dropped once its state is
    // gone, so the same exhaustion can be announced again next month.
    QSet<QString> live;
    if (worst.severity) {
        live.insert(worst.key);
    }
    QStringList kept;
    for (const QString &key : shown) {
        if (live.contains(key) || key != worst.key) {
            kept.append(key);
        }
    }
    if (kept.size() != shown.size()) {
        m_settings->setShownSubscriptionAlerts(kept);
    }
}

void SubscriptionsInfoController::setBusy(bool busy)
{
    if (m_busy == busy) {
        return;
    }
    m_busy = busy;
    emit busyChanged();
}

void SubscriptionsInfoController::copyToClipboard(const QString &text)
{
    if (text.isEmpty()) {
        return;
    }
    amnApp->getClipboard()->setText(text);
}

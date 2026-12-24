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
#include "core/api/apiFallback.h"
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
    // The api's own remainder (`remaining_bytes`), which is what the package
    // counter actually enforces. -1 when the api did not send it.
    qint64 remainingBytes = -1;
    QDateTime expiresAt;
    bool isVolumePackage = false;
    // The api's own verdict (GET /subscription/{id} → traffic_exhausted). It is
    // the only thing that survives a quota revoke: the grant is gone, so the
    // percentages have nothing to divide, but the subscription still knows.
    bool trafficExhausted = false;
};

QString formatGb(qint64 bytes)
{
    if (bytes <= 0) {
        return QStringLiteral("0 MB");
    }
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
    // Transfer timeout does not fire on every platform before the socket is up,
    // so getBlocking also guards the whole chain with its own timer.
    QNetworkReply *reply = apiFallback::getBlocking(
        &manager, QStringLiteral("/short?subscription_id=") + subscriptionId,
        { { QByteArrayLiteral("Accept"), QByteArrayLiteral("application/json") } }, 10000);
    if (!reply) {
        qWarning() << "[SUBSCRIPTIONS] short code fetch failed: every mirror is down";
        return {};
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

// Facts about a subscription that do not depend on its grants.
//
// `GET /subscription/{id}` is the cabinet's own endpoint: it answers with the
// plan, the limit, the counters and `traffic_exhausted` even when every grant
// has been revoked (quota) or has expired — which is exactly the state the
// banner exists for. The peers plane, on the other hand, answers with an empty
// `access` list in that state, so a banner built only from it could never
// appear: the user got «ErrorCode 1100» instead.
//
// Returns false when the endpoint itself is unreachable; the caller then keeps
// whatever the peers answer gave it.
bool fetchSubscriptionFacts(const QString &subscriptionId, SubscriptionRow &row)
{
    QNetworkAccessManager manager; // lives in the worker thread on purpose
    // Under the iOS watchdog budget: this wait blocks a worker thread.
    QNetworkReply *reply = apiFallback::getBlocking(
        &manager, QStringLiteral("/subscription/") + subscriptionId,
        { { QByteArrayLiteral("Accept"), QByteArrayLiteral("application/json") } }, 2200);
    if (!reply) {
        return false;
    }

    const bool ok = reply->error() == QNetworkReply::NoError;
    const QJsonObject sub = ok ? QJsonDocument::fromJson(reply->readAll()).object() : QJsonObject();
    reply->deleteLater();
    if (!ok || sub.isEmpty()) {
        return false;
    }

    const QString planKind = sub.value(QStringLiteral("plan_kind")).toString();
    const QJsonObject product = sub.value(QStringLiteral("product")).toObject();
    if (!planKind.isEmpty()) {
        row.planTitle = planTitleFor(planKind, product.value(QStringLiteral("title")).toString());
        row.isVolumePackage = planKind.compare(QStringLiteral("lite"), Qt::CaseInsensitive) == 0;
    }

    const qint64 limit = static_cast<qint64>(sub.value(QStringLiteral("limit_bytes")).toDouble(0));
    const qint64 used = static_cast<qint64>(sub.value(QStringLiteral("used_bytes")).toDouble(0));
    const qint64 remaining = static_cast<qint64>(sub.value(QStringLiteral("remaining_bytes")).toDouble(-1));
    if (remaining >= 0) {
        row.remainingBytes = remaining;
    } else if (limit > 0) {
        row.remainingBytes = qMax<qint64>(0, limit - used);
    }
    if (limit > 0) {
        row.trafficLimit = limit;
        row.limitText = formatGb(limit);
        row.hasTraffic = true;
    }
    if (used > 0) {
        row.usedBytes = used;
        row.usedText = formatGb(used);
        row.hasTraffic = true;
    }

    row.trafficExhausted = sub.value(QStringLiteral("traffic_exhausted")).toBool(false);

    const QString expires = sub.value(QStringLiteral("expires")).toString();
    QDateTime expiresAt = QDateTime::fromString(expires, Qt::ISODateWithMs);
    if (!expiresAt.isValid()) {
        expiresAt = QDateTime::fromString(expires, Qt::ISODate);
    }
    if (expiresAt.isValid()) {
        const QDateTime local = expiresAt.toLocalTime();
        row.expiresAt = expiresAt;
        row.expiresText = local.toString(QStringLiteral("d MMM yyyy"));
        row.expired = local < QDateTime::currentDateTime();
    }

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

    // The grant is the fastest summary when there is one, but it is also the
    // first thing to disappear: a quota revoke removes it, so the state the
    // banner exists for has no grant to read. The subscription endpoint knows
    // everything (plan, limit, counters, `traffic_exhausted`, expiry) and does
    // not care about grants — take the truth from there and let the grant only
    // fill in what it can.
    const bool facts = fetchSubscriptionFacts(source.id, row);

    if (code == ErrorCode::NoError && !access.isEmpty()) {
        auto info = access.first();
        if (row.planTitle.isEmpty()) {
            row.planTitle = info.planTitle.isEmpty() ? info.plan : info.planTitle;
        }
        if (!row.expiresAt.isValid() && info.expiresAt.isValid()) {
            const QDateTime local = info.expiresAt.toLocalTime();
            row.expiresText = local.toString(QStringLiteral("d MMM yyyy"));
            row.expired = local < QDateTime::currentDateTime();
            row.expiresAt = info.expiresAt;
        }
        if (row.trafficLimit <= 0 && info.trafficLimit > 0) {
            row.trafficLimit = info.trafficLimit;
            row.limitText = formatGb(info.trafficLimit);
        }
        if (row.usedBytes <= 0 && info.usedBytes > 0) {
            row.usedBytes = info.usedBytes;
        }
        if (row.usedText.isEmpty()) {
            row.usedText = formatGb(info.usedBytes > 0 ? info.usedBytes : 0);
        }
        if (row.limitText.isEmpty() && !facts) {
            row.limitText = formatLimit(info.trafficLimit);
        }
        if (row.planTitle.isEmpty() && !facts) {
            const QString planName = info.plan.isEmpty() ? info.planTitle : info.plan;
            row.isVolumePackage = planName.compare(QStringLiteral("lite"), Qt::CaseInsensitive) == 0
                    || planName.compare(QStringLiteral("super duper"), Qt::CaseInsensitive) == 0;
        }
        row.hasTraffic = row.hasTraffic || !facts;
        row.hasDetails = row.hasDetails || !facts;
    } else if (!facts && code == ErrorCode::NoError) {
        // Reachable api, no grants, and the subscription endpoint said nothing:
        // nothing to show for this row beyond its id.
        row.hasDetails = false;
    } else if (!facts) {
        // Neither plane answered — an old v1 subscription, ask account_info.
        fetchAccountInfo(settings, gateway, source, row);
    }

    // A quota revoke or an expired term must not read as a broken subscription:
    // that is the banner's job, and it needs the numbers above.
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
    map[QStringLiteral("remainingBytes")] = row.remainingBytes;
    map[QStringLiteral("expiresAt")] = row.expiresAt;
    map[QStringLiteral("isVolumePackage")] = row.isVolumePackage;
    map[QStringLiteral("trafficExhausted")] = row.trafficExhausted;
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
    updateInfo(rows);
}

void SubscriptionsInfoController::setActiveId(const QString &id)
{
    if (m_activeId == id) {
        return;
    }
    m_activeId = id;
    emit activeIdChanged();
    // Другая подписка в наборе — её же и предупреждения: строки уже под рукой.
    updateAlerts(m_subscriptions);
    // Another subscription is being dialed: its numbers are the ones the plate
    // has to show, and the rows are already in hand.
    updateInfo(m_subscriptions);
}

namespace {
// Declared here, defined with the alert machinery below: the calm line needs the
// same ru/en choice the warnings use.
QString alertText(const QString &ru, const QString &en);

// «1 day left» / «2 days left» / «less than a day left». Plural on purpose: the
// old «1 day(s) left» read like a placeholder in the warning it was born in.
QString daysLeftText(int days)
{
    if (days < 0) {
        return QString();
    }
    if (days == 0) {
        return alertText(QStringLiteral("меньше дня"), QStringLiteral("less than a day left"));
    }
    if (days == 1) {
        return alertText(QStringLiteral("остался 1 день"), QStringLiteral("1 day left"));
    }
    return alertText(QStringLiteral("осталось %1 дн.").arg(days),
                     QStringLiteral("%1 days left").arg(days));
}

QString bytesLeftText(qint64 left)
{
    if (left < 0) {
        return QString();
    }
    const QString amount = formatGb(left);
    return alertText(QStringLiteral("%1 осталось").arg(amount),
                     QStringLiteral("%1 left").arg(amount));
}
} // namespace

void SubscriptionsInfoController::updateInfo(const QVariantList &rows)
{
    bool visible = false;
    QString text;

    // Which row the numbers come from: while a warning is on, the subscription
    // the warning is about; otherwise the one the app is dialing. A
    // single-subscription install has no ambiguity either way.
    const QString wantedId = m_alertVisible && !m_alertId.isEmpty() ? m_alertId : m_activeId;
    const QVariantMap *chosen = nullptr;
    QVariantMap held;
    for (const QVariant &entry : rows) {
        const QVariantMap row = entry.toMap();
        const QString id = row.value(QStringLiteral("id")).toString();
        if (!wantedId.isEmpty() && id == wantedId) {
            held = row;
            chosen = &held;
            break;
        }
        if (rows.size() == 1 || !chosen) {
            held = row;
            chosen = &held;
        }
    }

    if (chosen) {
        const QDateTime expiresAt = chosen->value(QStringLiteral("expiresAt")).toDateTime();
        int days = -1;
        if (expiresAt.isValid()) {
            const qint64 seconds = QDateTime::currentDateTime().secsTo(expiresAt);
            // Round up: with 5 hours left the honest answer is «1 day left», and
            // a term that already ran out is the warning's business, not this line.
            days = seconds > 0 ? static_cast<int>((seconds + 86399) / 86400) : -1;
        }

        // The api's own remainder wins: it is the number the package counter
        // enforces, and it survives a quota revoke. Falling back on limit-used
        // only covers an api that did not send it.
        qint64 bytesLeft = chosen->value(QStringLiteral("remainingBytes")).toLongLong();
        if (bytesLeft < 0) {
            const qint64 limit = chosen->value(QStringLiteral("trafficLimit")).toLongLong();
            const qint64 used = chosen->value(QStringLiteral("usedBytes")).toLongLong();
            if (limit > 0) {
                bytesLeft = qMax<qint64>(0, limit - used);
            }
        }

        QStringList parts;
        // The warning headline already says what state the subscription is in
        // and, for «expiring», how many days are left. The detail line adds the
        // numbers it does not carry — the package balance, always.
        if (!m_alertVisible) {
            const QString daysText = daysLeftText(days);
            if (!daysText.isEmpty()) {
                parts << daysText;
            }
        }
        const QString bytesText = bytesLeftText(bytesLeft);
        if (!bytesText.isEmpty()) {
            parts << bytesText;
        }
        text = parts.join(QStringLiteral(" · "));
        visible = !text.isEmpty();
    }

    if (visible != m_infoVisible || text != m_infoText) {
        m_infoVisible = visible;
        m_infoText = text;
        emit alertChanged();
    }
}

QString SubscriptionsInfoController::alertDaysText() const
{
    return m_alertKind == QLatin1String("expirySoon") ? daysLeftText(m_alertDaysLeft) : QString();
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
    // Either way the calm line has to follow: it is hidden only while a warning
    // is actually on screen.
    updateInfo(m_subscriptions);
}

void SubscriptionsInfoController::dismissAlert()
{
    if (!m_alertVisible && !m_infoVisible) {
        return;
    }
    m_alertVisible = false;
    emit alertChanged();
    // Dismissing the warning leaves the calm line in its place — the plate the
    // user just hid the warning on still carries what is left.
    updateInfo(m_subscriptions);
}

namespace {
// The banner works from the row map, so it needs the same numbers the row
// carried from the api — not text.
struct AlertCandidate
{
    int severity = 0;
    QString kind;
    QString id;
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

    // Плашка говорит только про ту подписку, которую приложение набирает.
    // В списке серверов, кроме неё, живут вручную добавленные конфиги и серверы
    // прошлых подписок — без этого фильтра баннер показывал «100% пакета
    // использовано» и «214 дней осталось» из подписки, к которой пользователь
    // сейчас не подключён (реальный случай 24.12: новый триал + старые конфиги).
    QVariantList scoped;
    if (!m_activeId.isEmpty()) {
        for (const QVariant &entry : rows) {
            if (entry.toMap().value(QStringLiteral("id")).toString() == m_activeId) {
                scoped.append(entry);
            }
        }
    }
    if (scoped.isEmpty()) {
        scoped = rows;
    }

    for (const QVariant &entry : scoped) {
        const QVariantMap row = entry.toMap();
        const QString id = row.value(QStringLiteral("id")).toString();
        const QString planTitle = row.value(QStringLiteral("planTitle")).toString();
        const bool volume = row.value(QStringLiteral("isVolumePackage")).toBool();
        const qint64 limit = row.value(QStringLiteral("trafficLimit")).toLongLong();
        const qint64 used = row.value(QStringLiteral("usedBytes")).toLongLong();
        const QDateTime expiresAt = row.value(QStringLiteral("expiresAt")).toDateTime();

        // The api's own verdict first: once a quota is spent the grant is
        // revoked and there is no percentage left to compute, so this flag is
        // the only thing that still knows the package is empty.
        if (row.value(QStringLiteral("trafficExhausted")).toBool()) {
            AlertCandidate c;
            c.id = id;
            c.severity = 2;
            c.kind = QStringLiteral("trafficFull");
            c.percent = 100;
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
        } else if (volume && limit > 0) {
            const int percent = static_cast<int>((used * 100) / limit);
            if (percent >= 100) {
                AlertCandidate c;
            c.id = id;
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
            c.id = id;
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
            c.id = id;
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
            c.id = id;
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
    m_alertId = worst.id;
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

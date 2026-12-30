#include "ui/controllers/subscriptionsInfoController.h"
#include "ui/controllers/grantAlerts.h"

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

// One live grant of the subscription (the peers plane's `access` entry): its
// own plan, its own term and its own traffic quota. A subscription carries
// several of these at once — a Standard term, a Super Duper volume package, a
// premium slot — and each one runs out on its own, so the plate is evaluated
// per grant instead of against the legacy row-level limit.
struct GrantRow
{
    QString planTitle;
    QDateTime expiresAt;
    qint64 trafficLimit = -1; // -1 = no quota on this grant
    qint64 usedBytes = 0;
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
    QVector<GrantRow> grants;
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

    // Live grants come from the peers plane: one row per grant, each with its
    // own plan title, term and quota. They drive the plate; the flattened row
    // above only feeds the Subscriptions page.
    for (const auto &info : access) {
        GrantRow grant;
        grant.planTitle = info.planTitle.isEmpty() ? info.plan : info.planTitle;
        grant.expiresAt = info.expiresAt;
        grant.trafficLimit = info.trafficLimit;
        grant.usedBytes = info.usedBytes;
        row.grants.append(grant);
    }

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
        // Neither plane answered. There is no /v1/account_info fallback any
        // more (v1-only endpoint), so the row stays with what it has.
        row.hasDetails = false;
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

    QVariantList grants;
    grants.reserve(row.grants.size());
    for (const GrantRow &grant : row.grants) {
        const QDateTime local = grant.expiresAt.isValid() ? grant.expiresAt.toLocalTime()
                                                          : QDateTime();
        const qint64 remaining = grant.trafficLimit > 0
                ? qMax<qint64>(0, grant.trafficLimit - grant.usedBytes)
                : -1;
        QVariantMap g;
        g[QStringLiteral("planTitle")] = grant.planTitle;
        g[QStringLiteral("expiresAt")] = grant.expiresAt;
        g[QStringLiteral("trafficLimit")] = grant.trafficLimit;
        g[QStringLiteral("usedBytes")] = grant.usedBytes;
        // Display fields for the Subscriptions page: the same date and balance
        // wording as the row itself, but per grant.
        g[QStringLiteral("expiresText")] = local.isValid()
                ? local.toString(QStringLiteral("d MMM yyyy")) : QString();
        g[QStringLiteral("expired")] = local.isValid() && local < QDateTime::currentDateTime();
        g[QStringLiteral("hasTraffic")] = grant.trafficLimit > 0;
        g[QStringLiteral("usedText")] = grant.trafficLimit > 0
                ? formatGb(grant.usedBytes) : QString();
        g[QStringLiteral("limitText")] = grant.trafficLimit > 0
                ? formatGb(grant.trafficLimit) : QString();
        g[QStringLiteral("remainingText")] = remaining >= 0 ? formatGb(remaining) : QString();
        grants.append(g);
    }
    map[QStringLiteral("grants")] = grants;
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

void SubscriptionsInfoController::setActiveId(const QString &id)
{
    if (m_activeId == id) {
        return;
    }
    m_activeId = id;
    emit activeIdChanged();
    // Другая подписка в наборе — её же и предупреждения: строки уже под рукой.
    updateAlerts(m_subscriptions);
}

namespace {
using grantAlerts::alertText;
using grantAlerts::AlertCandidate;
using grantAlerts::evaluateGrants;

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

// A dismissal lives for a day: the plate must not come back on the next refresh
// after the cross, and must not stay hidden forever either.
constexpr qint64 kDismissedAlertSeconds = 24 * 3600;

QStringList liveDismissals(const Settings &settings, qint64 nowSeconds)
{
    QStringList kept;
    for (const QString &entry : settings.dismissedSubscriptionAlerts()) {
        const int sep = entry.lastIndexOf(QLatin1Char('|'));
        if (sep <= 0) {
            continue;
        }
        const qint64 at = entry.mid(sep + 1).toLongLong();
        if (at > 0 && nowSeconds - at < kDismissedAlertSeconds) {
            kept.append(entry);
        }
    }
    return kept;
}

bool isDismissed(const QStringList &dismissals, const QString &key)
{
    for (const QString &entry : dismissals) {
        const int sep = entry.lastIndexOf(QLatin1Char('|'));
        if (sep > 0 && entry.left(sep) == key) {
            return true;
        }
    }
    return false;
}
} // namespace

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
    // Turning the warnings back on re-evaluates them right away; the ones
    // already announced must not fire again for the same state.
    updateAlerts(m_subscriptions);
}

void SubscriptionsInfoController::dismissAlert(const QString &key)
{
    if (!m_settings) {
        return;
    }
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    QStringList dismissals = liveDismissals(*m_settings, now);

    QStringList keys;
    if (key.isEmpty()) {
        // No key: the cross on the plate closes every line it shows.
        for (const QVariant &entry : m_alerts) {
            keys.append(entry.toMap().value(QStringLiteral("key")).toString());
        }
    } else {
        keys.append(key);
    }
    for (const QString &k : keys) {
        if (!k.isEmpty() && !isDismissed(dismissals, k)) {
            dismissals.append(k + QLatin1Char('|') + QString::number(now));
        }
    }
    m_settings->setDismissedSubscriptionAlerts(dismissals);
    updateAlerts(m_subscriptions);
}

void SubscriptionsInfoController::updateAlerts(const QVariantList &rows)
{
    const QDateTime now = QDateTime::currentDateTime();
    const grantAlerts::AlertSet set = evaluateGrants(rows, m_activeId, now);
    const QStringList dismissals = m_settings ? liveDismissals(*m_settings, now.toSecsSinceEpoch())
                                              : QStringList();

    // Two lines at most: the traffic package and the term. Each is its own
    // grant state with its own key, so both can be on the plate at once and
    // dismissing one leaves the other.
    QVariantList alerts;
    int severity = 0;
    auto append = [&](const AlertCandidate &c) {
        if (c.severity <= 0 || isDismissed(dismissals, c.key)) {
            return;
        }
        QVariantMap entry;
        entry[QStringLiteral("kind")] = c.kind;
        entry[QStringLiteral("severity")] = c.severity;
        entry[QStringLiteral("planTitle")] = c.planTitle;
        entry[QStringLiteral("daysLeft")] = c.daysLeft;
        entry[QStringLiteral("daysText")] = daysLeftText(c.daysLeft);
        entry[QStringLiteral("percent")] = c.percent;
        // A spent package has nothing left to measure: «100% of the package
        // used · 0 MB left» read worse than no tail at all.
        entry[QStringLiteral("detail")] = c.kind == QLatin1String("trafficFull")
                ? QString()
                : bytesLeftText(c.bytesLeft);
        entry[QStringLiteral("key")] = c.key;
        alerts.append(entry);
        severity = qMax(severity, c.severity);
    };
    append(set.traffic);
    append(set.term);

    const bool visible = !alerts.isEmpty() && alertsEnabled();
    const bool changed = alerts != m_alerts || visible != m_alertVisible
            || severity != m_alertSeverity;
    m_alerts = alerts;
    m_alertSeverity = severity;
    m_alertVisible = visible;
    if (changed) {
        emit alertChanged();
    }

    // One system notification per state, and only while the warnings are on:
    // the plate is the in-app channel, this is the one that reaches a closed
    // app. The traffic and the term warnings carry different keys, so each is
    // announced on its own.
    if (!m_settings || !alertsEnabled()) {
        return;
    }
    QStringList shown = m_settings->shownSubscriptionAlerts();
    bool shownChanged = false;
    QSet<QString> live;
    for (const AlertCandidate &c : {set.traffic, set.term}) {
        if (c.severity <= 0) {
            continue;
        }
        live.insert(c.key);
        if (shown.contains(c.key)) {
            continue;
        }
#if defined(Q_OS_IOS)
        IosController::postLocalNotification(c.notifyTitle, c.notifyBody);
#endif
        shown.append(c.key);
        shownChanged = true;
    }
    // Keep the list from growing forever: a key is dropped once its state is
    // gone, so the same exhaustion can be announced again next month.
    QStringList kept;
    for (const QString &k : shown) {
        if (live.contains(k)) {
            kept.append(k);
        }
    }
    if (shownChanged || kept != shown) {
        m_settings->setShownSubscriptionAlerts(kept);
    }
}

void SubscriptionsInfoController::removeSubscription(const QString &id)
{
    if (!m_serversModel || id.isEmpty()) {
        return;
    }
    // The device's own server list is what goes: the api keeps the subscription
    // itself (it can be added back by key or link). refresh() then rebuilds the
    // rows from what is left.
    m_serversModel->removeSubscription(id);
    refresh();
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

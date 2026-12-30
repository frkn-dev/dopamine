#ifndef SUBSCRIPTIONSINFOCONTROLLER_H
#define SUBSCRIPTIONSINFOCONTROLLER_H

#include <QObject>
#include <QSharedPointer>
#include <QString>
#include <QVariantList>

#include <atomic>
#include <memory>

class ServersModel;
class Settings;

// Settings → Subscriptions: every subscription this device is linked to.
//
// The ids come from ServersModel (the peers `peerSubscriptionId` and the v1
// `api_config.auth_data.api_key`), the details come from the api: the peers
// plane (`POST /v1/locations`) for shard subscriptions, `POST /v1/account_info`
// for the old v1 ones, and the plain `GET /short?subscription_id=...` for the
// share code.
//
// Nothing blocks the UI thread: the ids are collected on the GUI thread, the
// network work runs in QtConcurrent (with its own network manager, created
// inside the worker) and only the finished rows are applied back here.
class SubscriptionsInfoController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList subscriptions READ subscriptions NOTIFY subscriptionsChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)

public:
    explicit SubscriptionsInfoController(QSharedPointer<ServersModel> serversModel,
                                         std::shared_ptr<Settings> settings, QObject *parent = nullptr);

    // The plate above the orb: at most two warnings, one for the traffic
    // package and one for the term — a Standard ending in 2 days and a spent
    // Super Duper package are shown together, not one hiding the other.
    // Each entry: { kind, severity, planTitle, daysLeft, daysText, percent,
    //               detail, key }; the wording stays in QML with the rest of
    // the translations.
    Q_PROPERTY(QVariantList alerts READ alerts NOTIFY alertChanged)
    Q_PROPERTY(bool alertBannerVisible READ alertBannerVisible NOTIFY alertChanged)
    Q_PROPERTY(int alertSeverity READ alertSeverity NOTIFY alertChanged)
    // Which subscription's grants drive the plate: the one being dialed.
    Q_PROPERTY(QString activeId READ activeId WRITE setActiveId NOTIFY activeIdChanged)
    Q_PROPERTY(bool alertsEnabled READ alertsEnabled WRITE setAlertsEnabled NOTIFY alertsEnabledChanged)

    QVariantList subscriptions() const { return m_subscriptions; }
    bool busy() const { return m_busy; }

    QVariantList alerts() const { return m_alerts; }
    bool alertBannerVisible() const { return m_alertVisible; }
    int alertSeverity() const { return m_alertSeverity; }
    QString activeId() const { return m_activeId; }
    void setActiveId(const QString &id);
    bool alertsEnabled() const;
    void setAlertsEnabled(bool enabled);

    Q_INVOKABLE void refresh();
    // Stops a refresh that is taking too long. The in-flight request finishes
    // on its own timeout, but the spinner clears immediately and whatever the
    // worker still returns is dropped — otherwise a dead subscription leaves
    // the page spinning with no way out.
    Q_INVOKABLE void cancel();
    // Closes one warning (its key) for a day; no key = the whole plate.
    Q_INVOKABLE void dismissAlert(const QString &key = QString());
    Q_INVOKABLE void copyToClipboard(const QString &text);
    // Drops the subscription's servers from the app list and refreshes the
    // rows; the api side is untouched.
    Q_INVOKABLE void removeSubscription(const QString &id);

signals:
    void subscriptionsChanged();
    void busyChanged();
    void alertChanged();
    void alertsEnabledChanged();
    void activeIdChanged();

private:
    void setBusy(bool busy);
    void applyRows(const QVariantList &rows);

    QSharedPointer<ServersModel> m_serversModel;
    std::shared_ptr<Settings> m_settings;

    // Re-evaluates the grants of the dialed subscription with every row set.
    void updateAlerts(const QVariantList &rows);

    QVariantList m_alerts;
    bool m_alertVisible = false;
    int m_alertSeverity = 0;
    QString m_activeId;

    QVariantList m_subscriptions;
    bool m_busy = false;
    // Shared with the worker: it checks between subscriptions and stops early.
    std::shared_ptr<std::atomic_bool> m_cancelled = std::make_shared<std::atomic_bool>(false);
};

#endif // SUBSCRIPTIONSINFOCONTROLLER_H

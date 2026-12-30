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

    // Banner about the Super Duper traffic balance and about a subscription
    // ending soon. The page composes the text from `alertKind`/`alertDaysLeft`
    // so the wording stays in QML with the rest of the translations.
    Q_PROPERTY(bool alertBannerVisible READ alertBannerVisible NOTIFY alertChanged)
    Q_PROPERTY(QString alertKind READ alertKind NOTIFY alertChanged)
    Q_PROPERTY(int alertSeverity READ alertSeverity NOTIFY alertChanged)
    Q_PROPERTY(int alertDaysLeft READ alertDaysLeft NOTIFY alertChanged)
    // Same number, phrased for a human: «1 day left» instead of «1 day(s) left».
    Q_PROPERTY(QString alertDaysText READ alertDaysText NOTIFY alertChanged)
    Q_PROPERTY(int alertPercent READ alertPercent NOTIFY alertChanged)
    Q_PROPERTY(QString alertPlanTitle READ alertPlanTitle NOTIFY alertChanged)
    // Calm state of the same plate: what is left on the subscription the app is
    // dialing — «1 day left · 2.0 GB left». Shown only in the last stretch
    // (≤ 3 days left or ≥ 90 % of a volume package used, i.e. «less than 10 %
    // left»), so a long-lived subscription does not keep «10973 days left» on
    // the home screen; silent for a plan with neither a term nor a traffic package.
    Q_PROPERTY(bool infoVisible READ infoVisible NOTIFY alertChanged)
    Q_PROPERTY(QString infoText READ infoText NOTIFY alertChanged)
    // Which subscription's row drives the calm text: the one being dialed.
    Q_PROPERTY(QString activeId READ activeId WRITE setActiveId NOTIFY activeIdChanged)
    Q_PROPERTY(bool alertsEnabled READ alertsEnabled WRITE setAlertsEnabled NOTIFY alertsEnabledChanged)

    QVariantList subscriptions() const { return m_subscriptions; }
    bool busy() const { return m_busy; }

    bool alertBannerVisible() const { return m_alertVisible; }
    QString alertKind() const { return m_alertKind; }
    int alertSeverity() const { return m_alertSeverity; }
    int alertDaysLeft() const { return m_alertDaysLeft; }
    QString alertDaysText() const;
    int alertPercent() const { return m_alertPercent; }
    bool infoVisible() const { return m_infoVisible; }
    QString infoText() const { return m_infoText; }
    QString activeId() const { return m_activeId; }
    void setActiveId(const QString &id);
    QString alertPlanTitle() const { return m_alertPlanTitle; }
    bool alertsEnabled() const;
    void setAlertsEnabled(bool enabled);

    Q_INVOKABLE void refresh();
    // Stops a refresh that is taking too long. The in-flight request finishes
    // on its own timeout, but the spinner clears immediately and whatever the
    // worker still returns is dropped — otherwise a dead subscription leaves
    // the page spinning with no way out.
    Q_INVOKABLE void cancel();
    // Hides the banner until the next refresh re-evaluates the state.
    Q_INVOKABLE void dismissAlert();
    Q_INVOKABLE void copyToClipboard(const QString &text);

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

    // Worst alert across the subscriptions, refreshed with every row set.
    void updateAlerts(const QVariantList &rows);

    // Calm line of the plate: «1 day left · 2.0 GB left» for the subscription
    // the app is dialing. Recomputed when the rows or the active id change.
    void updateInfo(const QVariantList &rows);

    bool m_alertVisible = false;
    QString m_alertKind;
    int m_alertSeverity = 0;
    int m_alertDaysLeft = -1;
    int m_alertPercent = -1;
    QString m_alertPlanTitle;
    QString m_alertKey;
    // Which subscription the warning is about: its numbers feed the detail line
    // while the warning is on screen.
    QString m_alertId;

    bool m_infoVisible = false;
    QString m_infoText;
    // Key of the warning the user closed with the cross: the plate stays hidden
    // until the next refresh re-evaluates the state (or another grant starts
    // running out, which has its own key).
    QString m_dismissedKey;
    QString m_activeId;

    QVariantList m_subscriptions;
    bool m_busy = false;
    // Shared with the worker: it checks between subscriptions and stops early.
    std::shared_ptr<std::atomic_bool> m_cancelled = std::make_shared<std::atomic_bool>(false);
};

#endif // SUBSCRIPTIONSINFOCONTROLLER_H

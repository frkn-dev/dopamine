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

    QVariantList subscriptions() const { return m_subscriptions; }
    bool busy() const { return m_busy; }

    Q_INVOKABLE void refresh();
    // Stops a refresh that is taking too long. The in-flight request finishes
    // on its own timeout, but the spinner clears immediately and whatever the
    // worker still returns is dropped — otherwise a dead subscription leaves
    // the page spinning with no way out.
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void copyToClipboard(const QString &text);

signals:
    void subscriptionsChanged();
    void busyChanged();

private:
    void setBusy(bool busy);
    void applyRows(const QVariantList &rows);

    QSharedPointer<ServersModel> m_serversModel;
    std::shared_ptr<Settings> m_settings;

    QVariantList m_subscriptions;
    bool m_busy = false;
    // Shared with the worker: it checks between subscriptions and stops early.
    std::shared_ptr<std::atomic_bool> m_cancelled = std::make_shared<std::atomic_bool>(false);
};

#endif // SUBSCRIPTIONSINFOCONTROLLER_H

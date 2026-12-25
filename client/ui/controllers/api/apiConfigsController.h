#ifndef APICONFIGSCONTROLLER_H
#define APICONFIGSCONTROLLER_H

#include <QObject>

#include <atomic>
#include <memory>
#include <QJsonArray>
#include <QNetworkAccessManager>
#include <QStringList>

#include <functional>

#include "ui/models/api/apiServicesModel.h"
#include "ui/models/servers_model.h"

struct ProtocolData
{
    QString wireGuardClientPrivKey;
    QString wireGuardClientPubKey;

    QString xrayUuid;
};

class ApiConfigsController : public QObject
{
    Q_OBJECT
public:
    ApiConfigsController(const QSharedPointer<ServersModel> &serversModel, const QSharedPointer<ApiServicesModel> &apiServicesModel,
                         const std::shared_ptr<Settings> &settings, QObject *parent = nullptr);

    Q_PROPERTY(QString subscriptionId READ getSubscriptionId WRITE setSubscriptionId NOTIFY subscriptionIdChanged)
    Q_PROPERTY(QString shortCode READ getShortCode NOTIFY shortCodeChanged)

    // Referral invite: the code is the last 12 chars of the subscription id, so
    // the cabinet and this screen always agree. Status comes from the public
    // /v1/referral/status read, which also says whether this subscription may
    // invite at all (a trial earns nothing, a paid one always may).
    Q_PROPERTY(QString referralCode READ getReferralCode NOTIFY referralChanged)
    Q_PROPERTY(QString referralLink READ getReferralLink NOTIFY referralChanged)
    Q_PROPERTY(QString referralQrImage READ getReferralQrImage NOTIFY referralChanged)
    Q_PROPERTY(int referralInvited READ getReferralInvited NOTIFY referralChanged)
    Q_PROPERTY(int referralGrantedGib READ getReferralGrantedGib NOTIFY referralChanged)
    Q_PROPERTY(bool referralEligible READ getReferralEligible NOTIFY referralChanged)
    Q_PROPERTY(QString referralReason READ getReferralReason NOTIFY referralChanged)
    Q_PROPERTY(bool referralLoading READ getReferralLoading NOTIFY referralChanged)



    // Occupancy of the pool behind a row (POST /v1/nodes/load): utilisation and
    // live peers per endpoint address. Cached for 60 s and never blocks the
    // connect — no answer means the picker works on declared weights alone.
    void refreshNodeLoad(int serverIndex);
    // Keyed by endpoint address (`node_ips`) or node uuid, whichever the api
    // echoed back. -1 = unknown/stale, never 0: 0 would read as "free".
    double nodeLoadFor(const QString &key) const;
    double nodePeersFor(const QString &key) const;

public slots:
    // FRKN short code (k7f2-9mxq-4t) for the processed server's subscription —
    // fetched from the backend on demand, empty until loaded/unsupported
    Q_INVOKABLE void fetchShortCode();
    Q_INVOKABLE void copyShortCodeToClipboard();
    QString getShortCode() const { return m_shortCode; }

    // Referral invite screen (Settings → Invite a friend). fetchReferralStatus
    // asks the backend what this subscription has earned so far and whether it
    // may invite; the code and link are derived locally so the screen paints
    // even with no network. Sharing goes through the platform sheet.
    Q_INVOKABLE void fetchReferralStatus();
    Q_INVOKABLE void shareReferralLink();
    Q_INVOKABLE void copyReferralLink();
    Q_INVOKABLE void copyReferralCode();

    QString getReferralCode() const { return m_referralCode; }
    QString getReferralLink() const { return m_referralLink; }
    QString getReferralQrImage() const { return m_referralQrImage; }
    int getReferralInvited() const { return m_referralInvited; }
    int getReferralGrantedGib() const { return m_referralGrantedGib; }
    bool getReferralEligible() const { return m_referralEligible; }
    QString getReferralReason() const { return m_referralReason; }
    bool getReferralLoading() const { return m_referralLoading; }


    QString getSubscriptionId() const;
    void setSubscriptionId(const QString &subscriptionId);
    Q_INVOKABLE void copySubscriptionIdToClipboard();

    bool isConfigValid();

    // The same two, for an explicit row. The server card pins its row by the
    // card's identity: a refresh rebuilds the row list (syncPeerCards), so the
    // number captured when the page opened can name another server by the time
    // the user taps «Configuration Files».
    Q_INVOKABLE QString serverConfigJsonForIndex(const int serverIndex);
    Q_INVOKABLE QString serverConfigIniForIndex(const int serverIndex);
    Q_INVOKABLE QString getCurrentServerMtu();
    Q_INVOKABLE QString getCurrentServerDns();
    Q_INVOKABLE QString getCurrentServerClientIp();

signals:
    void errorOccurred(ErrorCode errorCode);
    void subscriptionIdChanged();

    // every referral property above rides this one signal: the invite screen
    // reads them together and never needs a partial update
    void referralChanged();

    void shortCodeChanged();

private:

    // Cache of /v1/nodes/load: address|uuid -> utilisation 0..1 and live peers,
    // both alive for kNodeLoadTtlMs.
    QHash<QString, double> m_nodeLoad;
    QHash<QString, double> m_nodePeers;
    qint64 m_nodeLoadAtMs = 0;
    bool m_nodeLoadInFlight = false;
    static constexpr qint64 kNodeLoadTtlMs = 60000;

    ErrorCode executeRequest(const QString &endpoint, const QJsonObject &apiPayload, QByteArray &responseBody, bool isTestPurchase = false);
    // async counterpart of executeRequest (postAsync + QSharedPointer controller,
    // same pattern as SplitPresetsModel::fetchPresets); the callback runs on this thread
    void executeRequestAsync(const QString &endpoint, const QJsonObject &apiPayload, bool isTestPurchase,
                             const std::function<void(ErrorCode, const QByteArray &)> &callback);
    // m_subscriptionId, or recovered from an already imported gateway server
    QString resolveSubscriptionId() const;

    // Referral invite state. Code and link are derived from the subscription id
    // in fetchReferralStatus, so they exist offline; invited/granted/eligible
    // only ever come from the backend.
    QString m_referralCode;
    QString m_referralLink;
    QString m_referralQrImage;
    int m_referralInvited = 0;
    int m_referralGrantedGib = 0;
    bool m_referralEligible = false;
    QString m_referralReason;
    bool m_referralLoading = false;
    QString m_shortCode;

    QSharedPointer<ServersModel> m_serversModel;
    QSharedPointer<ApiServicesModel> m_apiServicesModel;
    std::shared_ptr<Settings> m_settings;

    QString m_subscriptionId;

};

#endif // APICONFIGSCONTROLLER_H

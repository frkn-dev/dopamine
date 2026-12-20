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

    Q_PROPERTY(QList<QString> qrCodes READ getQrCodes NOTIFY vpnKeyExportReady)
    Q_PROPERTY(int qrCodesCount READ getQrCodesCount NOTIFY vpnKeyExportReady)
    Q_PROPERTY(QString vpnKey READ getVpnKey NOTIFY vpnKeyExportReady)
    Q_PROPERTY(QString subscriptionId READ getSubscriptionId WRITE setSubscriptionId NOTIFY subscriptionIdChanged)
    Q_PROPERTY(QString selectedServerCountryCode READ getSelectedServerCountryCode WRITE setSelectedServerCountryCode NOTIFY selectedServerCountryCodeChanged)
    Q_PROPERTY(bool importAllCountries READ getImportAllCountries WRITE setImportAllCountries NOTIFY importAllCountriesChanged)
    Q_PROPERTY(QVariantList subscriptionConfigs READ getSubscriptionConfigs NOTIFY subscriptionConfigsChanged)
    Q_PROPERTY(QVariantList subscriptionPlans READ subscriptionPlans NOTIFY subscriptionPlansChanged)
    Q_PROPERTY(int selectedPlanIndex READ selectedPlanIndex WRITE setSelectedPlanIndex NOTIFY selectedPlanIndexChanged)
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

    // Событие успешного подключения: какой адрес/порт реально набрали (см. notifyConnected).
    void notifyConnected(const int serverIndex, const QString &endpoint, const int port);
public slots:
    bool exportNativeConfig(const QString &serverCountryCode, const QString &fileName);
    bool revokeNativeConfig(const QString &serverCountryCode);
    bool exportVpnKey(const QString &fileName);
    void prepareVpnKeyExport();
    void copyVpnKeyToClipboard();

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


    bool fillAvailableServices();
    bool importService();
    bool importSerivceFromAppStore();
    bool restoreSerivceFromAppStore();
    bool importServiceFromGateway();

    QString getSubscriptionId() const;
    void setSubscriptionId(const QString &subscriptionId);
    Q_INVOKABLE void copySubscriptionIdToClipboard();

    QString getSelectedServerCountryCode() const;
    void setSelectedServerCountryCode(const QString &countryCode);

    bool getImportAllCountries() const;
    void setImportAllCountries(bool importAll);

    bool updateServiceFromGateway(const int serverIndex, const QString &newCountryCode, const QString &newCountryName,
                                  bool reloadServiceConfig = false, bool silent = false);
    void refreshSubscriptionConfigs();
    // polls GET v1/catalog/version; reloads the subscription feed only when
    // the server-side catalog hash changed (respects the auto-update toggle)
    void checkCatalogVersion();
    bool updateServiceFromTelegram(const int serverIndex);
    bool deactivateDevice(const bool isRemoveEvent);
    bool deactivateExternalDevice(const QString &uuid, const QString &serverCountryCode);

    bool isConfigValid();

    void setCurrentProtocol(const QString &protocolName);
    bool isVlessProtocol();
    Q_INVOKABLE bool isAwgProtocol();

    Q_INVOKABLE QString getCurrentServerConfigJson();
    Q_INVOKABLE QString getCurrentServerConfigIni();
    // The same two, for an explicit row. The server card pins its row by the
    // card's identity: a refresh rebuilds the row list (syncPeerCards), so the
    // number captured when the page opened can name another server by the time
    // the user taps «Configuration Files».
    Q_INVOKABLE QString serverConfigJsonForIndex(const int serverIndex);
    Q_INVOKABLE QString serverConfigIniForIndex(const int serverIndex);
    Q_INVOKABLE QString getCurrentServerTunnelParams();
    Q_INVOKABLE QString getCurrentServerMtu();
    Q_INVOKABLE QString getCurrentServerDns();
    Q_INVOKABLE QString getCurrentServerClientIp();

    // `shared` = the id is a shared-subscription token (frkn://sub/shared/<uuid>):
    // /v1/services and /v1/config authenticate by share_token instead of the
    // subscription uuid, and the recipient gets every server of the shared region.
    Q_INVOKABLE void fetchSubscriptionConfigs(const QString &subscriptionId, bool shared = false);
    Q_INVOKABLE bool installSubscriptionConfig(int index);
    // installs every fetched subscription config at once (we no longer show the
    // protocol selection screen — users were confused by it); returns the count
    int installAllSubscriptionConfigs();

    // Drop stored rows of the subscriptions that answered, when the answer no
    // longer contains their connection (a v2 migration retires dev/ru/wl rows).
    // Subscriptions that did not answer are left untouched.
    void pruneAbsentRowsForFetched();
    // subscriptionId empty = every subscription stored on the device ("All");
    // otherwise only that subscription is refetched.
    // Abandon an in-flight reload at its next step. The spinner is dropped at
    // once and no notification follows: the user asked to stop, not to learn how
    // the aborted fetch would have ended. Without this a reload started while
    // the tunnel was down kept the modal spinner up until its own timeout.
    Q_INVOKABLE void cancelSubscriptionReload();

    Q_INVOKABLE void reloadSubscriptionConfigs(bool silent = false, const QString &subscriptionId = QString());

    // Which subscriptions still need the v1 plane. A subscription that already
    // delivered v2 peer cards carries its own config per card, so the legacy
    // per-protocol fetch is pointless there — it only produced the sequential
    // `vless` 1100 retries and a spurious "reload failed". The owner of both
    // controllers (coreController) wires this to the peers importer; without a
    // predicate everything is fetched on v1, as before.
    // moc cannot parse `bool(const QString &)` inside std::function (it reads the
    // leading const as part of the return type), so the parameter is taken by value.
    void setLegacyFetchAllowed(std::function<bool(QString)> predicate);

    // FRKN connection sharing (frkn://conn/<share_token>): the recipient imports a single
    // shared connection via importSharedConnection; the owner creates/lists/revokes share
    // tokens with shareConnection/listShares/revokeShare. All of them are synchronous
    // (executeRequest spins its own event loop) and report via signals, like
    // updateServiceFromGateway.
    Q_INVOKABLE bool importSharedConnection(const QString &shareToken);
    Q_INVOKABLE void shareConnection(int serverIndex, const QString &label);
    Q_INVOKABLE void listShares();
    Q_INVOKABLE void revokeShare(const QString &shareToken);

    QVariantList getSubscriptionConfigs() const;

    QVariantList subscriptionPlans() const;
    int selectedPlanIndex() const;
    void setSelectedPlanIndex(int index);

signals:
    void errorOccurred(ErrorCode errorCode);
    void subscriptionIdChanged();
    void selectedServerCountryCodeChanged();
    void importAllCountriesChanged();
    void subscriptionConfigsChanged();
    void subscriptionPlansChanged();
    void selectedPlanIndexChanged();

    // completion of the async fetch/reload flows above
    void fetchSubscriptionConfigsFinished(bool success);
    void reloadSubscriptionConfigsFinished(bool success);

    void installServerFromApiFinished(const QString &message);
    void changeApiCountryFinished(const QString &message);
    void reloadServerFromApiFinished(const QString &message);
    void updateServerFromApiFinished();

    void sharedConnectionImported(const QString &message, int serverIndex);
    void connectionShareCreated(const QString &shareUrl, const QString &shareToken);
    void sharesListed(const QJsonArray &shares);

    // every referral property above rides this one signal: the invite screen
    // reads them together and never needs a partial update
    void referralChanged();
    void shareRevoked(const QString &shareToken);

    void vpnKeyExportReady();
    void shortCodeChanged();

private:
    // Which subscriptions still need the v1 plane (see setLegacyFetchAllowed).
    std::function<bool(QString)> m_legacyFetchAllowed;

    // Cache of /v1/nodes/load: address|uuid -> utilisation 0..1 and live peers,
    // both alive for kNodeLoadTtlMs.
    QHash<QString, double> m_nodeLoad;
    QHash<QString, double> m_nodePeers;
    qint64 m_nodeLoadAtMs = 0;
    bool m_nodeLoadInFlight = false;
    static constexpr qint64 kNodeLoadTtlMs = 60000;

    QList<QString> getQrCodes();
    int getQrCodesCount();
    QString getVpnKey();

    ErrorCode executeRequest(const QString &endpoint, const QJsonObject &apiPayload, QByteArray &responseBody, bool isTestPurchase = false);
    // async counterpart of executeRequest (postAsync + QSharedPointer controller,
    // same pattern as SplitPresetsModel::fetchPresets); the callback runs on this thread
    void executeRequestAsync(const QString &endpoint, const QJsonObject &apiPayload, bool isTestPurchase,
                             const std::function<void(ErrorCode, const QByteArray &)> &callback);
    ErrorCode importServiceFromBilling(const QByteArray &responseBody, const bool isTestPurchase);

    bool importServiceForCountry(const QString &serverCountryCode, const ProtocolData &protocolData);

    // m_subscriptionId, or recovered from an already imported gateway server
    QString resolveSubscriptionId() const;

    // async /v1/config refresh of one server; shares all payload/response logic
    // with the synchronous updateServiceFromGateway via the struct below
    void updateServiceFromGatewayAsync(const int serverIndex, const QString &newCountryCode, const QString &newCountryName,
                                       bool reloadServiceConfig, bool silent, const std::function<void(bool)> &callback);



    struct GatewayConfigUpdate
    {
        int serverIndex = -1;
        QString newCountryName;
        bool reloadServiceConfig = false;
        bool silent = false;
        bool isTestPurchase = false;
        bool isConnectEvent = false;
        QString serviceProtocol;
        ProtocolData protocolData;
        QJsonObject serverConfig; // as of request time
        QJsonObject apiConfig;
        QJsonObject authData;
        QJsonObject apiPayload;
    };

    QString m_connectEventEndpoint;
    int m_connectEventPort = 0;

    void prepareGatewayConfigUpdate(const int serverIndex, const QString &newCountryCode, const QString &newCountryName,
                                    bool reloadServiceConfig, bool silent, GatewayConfigUpdate &update);
    bool finishGatewayConfigUpdate(const GatewayConfigUpdate &update, ErrorCode errorCode, const QByteArray &responseBody);

    void fetchSubscriptionConfigsAsync(const QString &subscriptionId, const std::function<void(bool)> &callback,
                                       bool reportErrors = true, bool shared = false);
    // fetches /v1/services + /v1/config for one subscription and hands the raw
    // result to the caller without touching m_subscriptionConfigs — the
    // multi-subscription reload runs these sequentially, one subscription at a time
    void fetchSubscriptionFeed(const QString &subscriptionId,
                               const std::function<void(bool, const QJsonArray &, const QStringList &)> &callback,
                               bool reportErrors, bool shared = false);
    // removes only the records of one subscription that disappeared from its own
    // response, then installs the freshly fetched configs
    void reconcileSubscription(const QString &subscriptionId, const QJsonArray &configs, const QStringList &failures);
    // every distinct FRKN subscription id found on the stored servers
    // (api_config.auth_data.api_key, legacy .id); foreign/share records skipped
    QStringList collectSubscriptionIds() const;
    // matching + install of one fetched config, scoped by subscription_id +
    // connection_uuid + node_id
    bool installSubscriptionConfigObject(const QJsonObject &serverConfig);
    // duplicate-label numbering + protocol sort of m_subscriptionConfigs, emits
    // subscriptionConfigsChanged — the local tail of the async fetch chain
    void finalizeSubscriptionConfigs();

    QList<QString> m_qrCodes;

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
    QString m_vpnKey;
    QString m_shortCode;

    QSharedPointer<ServersModel> m_serversModel;
    QSharedPointer<ApiServicesModel> m_apiServicesModel;
    std::shared_ptr<Settings> m_settings;

    QString m_subscriptionId;
    QString m_selectedServerCountryCode;
    bool m_importAllCountries = false;

    bool m_subscriptionReloadRunning = false;
    bool m_subscriptionReloadNotify = false;
    // Set by cancelSubscriptionReload(): the reload stops at the next step and
    // its result is reported as "not finished" without touching the list.
    std::shared_ptr<std::atomic_bool> m_subscriptionReloadCancelled =
            std::make_shared<std::atomic_bool>(false);

    // catalog version pending persistence: set when checkCatalogVersion saw a
    // new hash and triggered a reload; saved to settings once the reload
    // succeeds so a failed reload is retried on the next poll
    QString m_pendingCatalogVersion;
    QNetworkAccessManager m_networkManager;

    QJsonArray m_subscriptionConfigs;
    QStringList m_subscriptionConfigFailures;

    QVariantList m_subscriptionPlans;
    int m_selectedPlanIndex = 2; // default: 6-month plan
};

#endif // APICONFIGSCONTROLLER_H

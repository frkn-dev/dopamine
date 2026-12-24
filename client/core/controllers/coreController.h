#ifndef CORECONTROLLER_H
#define CORECONTROLLER_H

#include <QObject>
#include <QQmlContext>
#include <QThread>
#include <QTimer>

#include <functional>

#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)
    #include "ui/systemtray_notificationhandler.h"
#endif

#include "ui/controllers/api/apiConfigsController.h"
#include "ui/controllers/api/apiSettingsController.h"
#include "ui/controllers/appSplitTunnelingController.h"
#include "ui/controllers/allowedDnsController.h"
#include "ui/controllers/localSubnetExclusionsController.h"
#include "connectionReportController.h"
#include "ui/controllers/connectionController.h"
#include "ui/controllers/focusController.h"
#include "ui/controllers/healthCheckController.h"
#include "ui/controllers/peersImportController.h"
#include "ui/controllers/serverTestController.h"
#include "ui/controllers/subscriptionsInfoController.h"
#include "ui/controllers/importController.h"
#include "ui/controllers/installController.h"
#include "ui/controllers/keyActivationController.h"
#include "ui/controllers/pageController.h"
#include "ui/controllers/settingsController.h"
#include "ui/controllers/sitesController.h"
#include "ui/controllers/systemController.h"

#include "ui/models/allowed_dns_model.h"
#include "ui/models/containers_model.h"
#include "ui/models/languageModel.h"
#include "ui/models/api/apiAccountInfoModel.h"
#include "ui/models/api/apiCountryModel.h"
#include "ui/models/api/apiDevicesModel.h"
#include "ui/models/api/apiServicesModel.h"
#include "ui/models/appSplitTunnelingModel.h"
#include "ui/models/servers_model.h"
#include "ui/models/sites_model.h"
#include "ui/models/splitPresetsModel.h"

#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)
    #include "ui/notificationhandler.h"
#endif

class CoreController : public QObject
{
    Q_OBJECT

public:
    explicit CoreController(const QSharedPointer<VpnConnection> &vpnConnection, const std::shared_ptr<Settings> &settings,
                            QQmlApplicationEngine *engine, QObject *parent = nullptr);

    QSharedPointer<PageController> pageController() const;
    void setQmlRoot();

    void openConnectionByIndex(int serverIndex);
    void importConfigFromData(const QString &data);

signals:
    void translationsUpdated();
    void websiteUrlChanged(const QString &newUrl);

private:
    void initModels();
    void initControllers();

    /// Resolve a FRKN short code (`k7f2-9mxq-4t`) through the mirror chain,
    /// one host at a time: `shortCodeEndpoints()` is walked until one answers,
    /// a 404 from a live mirror falls back to the legacy subscriber-id flow,
    /// and only when every mirror is dead the user is told so. `hostIndex`
    /// starts at 0.
    void resolveShortCode(const QString &code, int hostIndex);

    void initAndroidController();
    void initAppleController();
    void initSignalHandlers();

    void initNotificationHandler();

    void updateTranslator(const QLocale &locale);

    void initErrorMessagesHandler();

    void initApiCountryModelUpdateHandler();
    void initContainerModelUpdateHandler();
    void initTranslationsUpdatedHandler();
    void initAutoConnectHandler();
    void initAmneziaDnsToggledHandler();
    void initPrepareConfigHandler();
    void initStrictKillSwitchHandler();

    QQmlApplicationEngine *m_engine {}; // TODO use parent child system here?
    std::shared_ptr<Settings> m_settings;
    QSharedPointer<VpnConnection> m_vpnConnection;
    QSharedPointer<QTranslator> m_translator;

#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)
    QScopedPointer<NotificationHandler> m_notificationHandler;
#endif

    QMetaObject::Connection m_reloadConfigErrorOccurredConnection;

    /// Import tail of every subscription-id flow, installed by
    /// initControllers() and used by resolveShortCode(): the short-code walk
    /// ends on a network callback, long after that scope is gone.
    std::function<void(const QString &, bool)> m_fetchSubscriptionConfigs;

    QScopedPointer<ConnectionController> m_connectionController;
    QScopedPointer<FocusController> m_focusController;
    QSharedPointer<PageController> m_pageController; // TODO
    QScopedPointer<InstallController> m_installController;
    QScopedPointer<ImportController> m_importController;
    QScopedPointer<SettingsController> m_settingsController;
    QScopedPointer<SitesController> m_sitesController;
    QScopedPointer<SystemController> m_systemController;
    QScopedPointer<AppSplitTunnelingController> m_appSplitTunnelingController;
    QScopedPointer<AllowedDnsController> m_allowedDnsController;
    QScopedPointer<LocalSubnetExclusionsController> m_localSubnetExclusionsController;

    QScopedPointer<ApiSettingsController> m_apiSettingsController;
    QScopedPointer<ApiConfigsController> m_apiConfigsController;
    QScopedPointer<KeyActivationController> m_keyActivationController;
    QScopedPointer<ConnectionReportController> m_connectionReportController;

    QSharedPointer<ContainersModel> m_containersModel;
    QSharedPointer<ContainersModel> m_defaultServerContainersModel;
    QSharedPointer<ServersModel> m_serversModel;
    QSharedPointer<LanguageModel> m_languageModel;
    QSharedPointer<SitesModel> m_sitesModel;
    QSharedPointer<SplitPresetsModel> m_splitPresetsModel;
    QSharedPointer<HealthCheckController> m_healthCheckController;
    QSharedPointer<ServerTestController> m_serverTestController;
    QSharedPointer<PeersImportController> m_peersImportController;
    // An import is in flight: the shard cards are the thing the user is waiting
    // for, so the first batch that lands ends the screen even when the v1 part
    // of the fetch failed (a v2-only shard legitimately imports nothing).
    bool m_pendingImportNavigation = false;
    // One reload asks EVERY known subscription. A stale id answers 404 while a
    // live one delivers its cards, and reporting that as "Could not load
    // servers" under a mascot flying "Servers loaded" reads as a bug. A 404 is
    // therefore only logged; every other status is held for a moment so the
    // wording can match what actually happened (see the timer in the ctor).
    bool m_cardsLandedInBurst = false;
    int m_pendingCardsFailureStatus = 0;
    QTimer *m_cardsFailureTimer = nullptr;
    // An import that produced neither configs nor cards must say so. The v1
    // fetch and the card fetch are two halves of one import: a v2-only shard
    // legitimately returns nothing on v1, so the verdict waits for the cards
    // (see the timer in the ctor) instead of failing the screen immediately.
    bool m_importProducedNothing = false;
    QTimer *m_importFailureTimer = nullptr;
    QSharedPointer<SubscriptionsInfoController> m_subscriptionsInfoController;
    QSharedPointer<AllowedDnsModel> m_allowedDnsModel;
    QSharedPointer<LocalSubnetExclusionsModel> m_localSubnetExclusionsModel;
    QSharedPointer<AppSplitTunnelingModel> m_appSplitTunnelingModel;

    QSharedPointer<ApiServicesModel> m_apiServicesModel;
    QSharedPointer<ApiCountryModel> m_apiCountryModel;
    QSharedPointer<ApiAccountInfoModel> m_apiAccountInfoModel;
    QSharedPointer<ApiDevicesModel> m_apiDevicesModel;
};

#endif // CORECONTROLLER_H

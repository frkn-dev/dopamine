#include "core/api/apiDefs.h"
#include "coreController.h"

#include <QDirIterator>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QTranslator>
#include <QUrl>
#include <memory>

#include "dopamine_application.h"

#if defined(Q_OS_ANDROID)
    #include "core/installedAppsImageProvider.h"
    #include "platforms/android/android_controller.h"
#endif

#if defined(Q_OS_IOS)
    #include "platforms/ios/ios_controller.h"
    #include <Dopamine-Swift.h>
#endif

namespace
{
    auto oneshot_sub_fetch(ImportController *ic, PageController *pc, CoreController *cc)
    {
        auto singleConn = std::make_shared<QMetaObject::Connection>();
        auto multiConn = std::make_shared<QMetaObject::Connection>();
        auto errorConn = std::make_shared<QMetaObject::Connection>();
        auto dupConn = std::make_shared<QMetaObject::Connection>();

        auto cleanup = [singleConn, multiConn, errorConn, dupConn]() {
            QObject::disconnect(*singleConn);
            QObject::disconnect(*multiConn);
            QObject::disconnect(*errorConn);
            QObject::disconnect(*dupConn);
        };

        *singleConn = cc->connect(ic, &ImportController::qrDecodingFinished, cc, [ic, pc, cleanup]() {
            cleanup();
            ic->queueConfigForConfirmation();
            emit pc->goToPageConfigSource();
        });
        *multiConn = cc->connect(ic, &ImportController::subscriptionConfigsReady, cc, [pc, cleanup](int) {
            cleanup();
            emit pc->goToPageConfigSource();
        });
        *errorConn = cc->connect(ic, &ImportController::subscriptionErrorOccurred, cc, [pc, cleanup](const QString &msg) {
            cleanup();
            emit pc->showErrorMessage(msg);
        });
        *dupConn = cc->connect(ic, &ImportController::subscriptionAllDuplicates, cc, [pc, cleanup]() {
            cleanup();
            emit pc->showNotificationMessage(QObject::tr("All configurations have already been added"));
        });
    }
}

CoreController::CoreController(const QSharedPointer<VpnConnection> &vpnConnection, const std::shared_ptr<Settings> &settings,
                               QQmlApplicationEngine *engine, QObject *parent)
    : QObject(parent), m_vpnConnection(vpnConnection), m_settings(settings), m_engine(engine)
{
    initModels();
    initControllers();
    initSignalHandlers();

    initAndroidController();
    initAppleController();

    initNotificationHandler();

    m_translator.reset(new QTranslator());
    updateTranslator(m_settings->getAppLanguage());
}

void CoreController::initModels()
{
    m_containersModel.reset(new ContainersModel(this));
    m_engine->rootContext()->setContextProperty("ContainersModel", m_containersModel.get());

    m_defaultServerContainersModel.reset(new ContainersModel(this));
    m_engine->rootContext()->setContextProperty("DefaultServerContainersModel", m_defaultServerContainersModel.get());

    m_serversModel.reset(new ServersModel(m_settings, this));
    m_engine->rootContext()->setContextProperty("ServersModel", m_serversModel.get());

    m_languageModel.reset(new LanguageModel(m_settings, this));
    m_engine->rootContext()->setContextProperty("LanguageModel", m_languageModel.get());

    m_sitesModel.reset(new SitesModel(m_settings, this));
    m_engine->rootContext()->setContextProperty("SitesModel", m_sitesModel.get());

    m_allowedDnsModel.reset(new AllowedDnsModel(m_settings, this));
    m_engine->rootContext()->setContextProperty("AllowedDnsModel", m_allowedDnsModel.get());

    m_localSubnetExclusionsModel.reset(new LocalSubnetExclusionsModel(m_settings, this));
    m_engine->rootContext()->setContextProperty("LocalSubnetExclusionsModel", m_localSubnetExclusionsModel.get());

    m_appSplitTunnelingModel.reset(new AppSplitTunnelingModel(m_settings, this));
    m_engine->rootContext()->setContextProperty("AppSplitTunnelingModel", m_appSplitTunnelingModel.get());

    m_apiServicesModel.reset(new ApiServicesModel(this));
    m_engine->rootContext()->setContextProperty("ApiServicesModel", m_apiServicesModel.get());

    m_apiCountryModel.reset(new ApiCountryModel(this));
    m_engine->rootContext()->setContextProperty("ApiCountryModel", m_apiCountryModel.get());

    m_apiAccountInfoModel.reset(new ApiAccountInfoModel(this));
    m_engine->rootContext()->setContextProperty("ApiAccountInfoModel", m_apiAccountInfoModel.get());

    m_apiDevicesModel.reset(new ApiDevicesModel(m_settings, this));
    m_engine->rootContext()->setContextProperty("ApiDevicesModel", m_apiDevicesModel.get());
}

void CoreController::initControllers()
{
    m_connectionController.reset(
            new ConnectionController(m_serversModel, m_containersModel, m_vpnConnection, m_settings));
    m_engine->rootContext()->setContextProperty("ConnectionController", m_connectionController.get());

    m_pageController.reset(new PageController(m_serversModel, m_settings));
    m_engine->rootContext()->setContextProperty("PageController", m_pageController.get());

    m_focusController.reset(new FocusController(m_engine, this));
    m_engine->rootContext()->setContextProperty("FocusController", m_focusController.get());

    m_installController.reset(new InstallController(m_serversModel, m_settings));
    m_engine->rootContext()->setContextProperty("InstallController", m_installController.get());

    m_importController.reset(new ImportController(m_serversModel, m_containersModel, m_settings));
    m_engine->rootContext()->setContextProperty("ImportController", m_importController.get());

    m_settingsController.reset(
            new SettingsController(m_serversModel, m_containersModel, m_languageModel, m_sitesModel, m_appSplitTunnelingModel, m_settings));
    m_engine->rootContext()->setContextProperty("SettingsController", m_settingsController.get());

    m_sitesController.reset(new SitesController(m_settings, m_sitesModel));
    m_engine->rootContext()->setContextProperty("SitesController", m_sitesController.get());

    m_allowedDnsController.reset(new AllowedDnsController(m_settings, m_allowedDnsModel));
    m_engine->rootContext()->setContextProperty("AllowedDnsController", m_allowedDnsController.get());

    m_localSubnetExclusionsController.reset(
        new LocalSubnetExclusionsController(m_settings, m_localSubnetExclusionsModel));
    m_engine->rootContext()->setContextProperty("LocalSubnetExclusionsController",
                                                m_localSubnetExclusionsController.get());

    m_appSplitTunnelingController.reset(new AppSplitTunnelingController(m_settings, m_appSplitTunnelingModel));
    m_engine->rootContext()->setContextProperty("AppSplitTunnelingController", m_appSplitTunnelingController.get());

    m_systemController.reset(new SystemController(m_settings));
    m_engine->rootContext()->setContextProperty("SystemController", m_systemController.get());

    m_apiSettingsController.reset(
            new ApiSettingsController(m_serversModel, m_apiAccountInfoModel, m_apiCountryModel, m_apiDevicesModel, m_settings));
    m_engine->rootContext()->setContextProperty("ApiSettingsController", m_apiSettingsController.get());

    m_apiConfigsController.reset(new ApiConfigsController(m_serversModel, m_apiServicesModel, m_settings));
    m_engine->rootContext()->setContextProperty("ApiConfigsController", m_apiConfigsController.get());
    m_connectionController->setApiConfigsController(m_apiConfigsController.get());

    // Peers plane: cards of the shard become rows of the same list, and the
    // tunnel of a card is built on its first connect (see PeersImportController).
    m_peersImportController.reset(new PeersImportController(m_serversModel, m_settings));
    // A silent failure is indistinguishable from "nothing happened": tell the
    // user why the shard cards are missing instead of leaving the list empty.
    // The user must see that the subscription landed: a silent list is
    // indistinguishable from a broken import.
    connect(m_peersImportController.get(), &PeersImportController::cardsReady, this,
            [this](int count) {
                if (count <= 0) {
                    return;
                }
                // Cards of at least one subscription landed. A failure from
                // another subscription in the same burst is still reported, only
                // with a wording that does not deny the list that is on screen.
                m_cardsLandedInBurst = true;
                if (m_cardsFailureTimer) {
                    m_cardsFailureTimer->stop();
                }
                m_pendingCardsFailureStatus = 0;
                // Cards are the import's result: whatever the v1 half said,
                // the user is not shown an error.
                m_importProducedNothing = false;
                if (m_importFailureTimer) {
                    m_importFailureTimer->stop();
                }
                // Cards are the import's real result: leave the add-subscription
                // screen even if the v1 fetch reported nothing to import.
                if (m_pendingImportNavigation) {
                    m_pendingImportNavigation = false;
                    emit m_pageController->goToPageHome();
                }
                // animated fly-by (pterodactyl + "Servers added: N" banner)
                // replaces the plain text toast for a landed subscription
                emit m_pageController->showServersAddedBanner(count);
            });
    // A reload asks every remembered subscription, and a subscription that no
    // longer exists on the api answers 404 while the live one delivers cards.
    // That is the stale-id case: there is nothing the user can do about it and
    // nothing to say, so it is only logged. Any other failure is a real one and
    // always reaches the user — the wording differs so it never contradicts the
    // "Servers loaded" banner: a landed list plus a failed subscription means
    // "part of the list did not refresh", not "nothing loaded".
    m_cardsFailureTimer = new QTimer(this);
    m_cardsFailureTimer->setSingleShot(true);
    m_cardsFailureTimer->setInterval(1500);
    connect(m_cardsFailureTimer, &QTimer::timeout, this, [this]() {
        const int status = m_pendingCardsFailureStatus;
        m_pendingCardsFailureStatus = 0;
        const bool landed = m_cardsLandedInBurst;
        // The burst is over either way: the flag must not leak into the next one.
        m_cardsLandedInBurst = false;
        if (status == 0) {
            return;
        }
        const QString text = landed
            ? tr("Part of the servers did not refresh (%1)").arg(status)
            : tr("Could not load servers (%1)").arg(status);
        emit m_pageController->showNotificationMessage(text);
    });
    // "Nothing happened" is the worst possible answer to a pasted id. An import
    // that ends with no v1 configs AND no shard cards gets one clear line, with
    // the most common causes named: the plan is not active, the traffic is used
    // up, or the account has no server assigned. The delay covers the card fetch
    // that runs next to the v1 one — a v2-only subscription must not be reported
    // as broken just because its legacy half was empty.
    m_importFailureTimer = new QTimer(this);
    m_importFailureTimer->setSingleShot(true);
    m_importFailureTimer->setInterval(4000);
    connect(m_importFailureTimer, &QTimer::timeout, this, [this]() {
        if (!m_importProducedNothing) {
            return;
        }
        m_importProducedNothing = false;
        m_pendingImportNavigation = false;
        qWarning() << "[CORE] import produced no configs and no cards";
        emit m_pageController->showErrorMessage(
            tr("No servers for this subscription: the plan is not active, its traffic is used up, or no server is assigned to it yet."));
    });
    connect(m_peersImportController.get(), &PeersImportController::cardsFailed, this,
            [this](int httpStatus, const QString &error, const QString &subscriptionId) {
                qWarning() << "[PEERS] cards failed:" << httpStatus << error << subscriptionId;
                // The card fetch failed on its own: its message is the specific
                // one, so the generic "import produced nothing" line is dropped.
                m_importProducedNothing = false;
                if (m_importFailureTimer) {
                    m_importFailureTimer->stop();
                }
                if (httpStatus == 404) {
                    // Stale id: the api has no such subscription. Nothing to retry
                    // and nothing to tell the user; the id is dropped by
                    // Settings::rememberSubscription on the next write.
                    qWarning() << "[PEERS] stale subscription, nothing to report:" << subscriptionId;
                    return;
                }
                m_pendingCardsFailureStatus = httpStatus;
                if (m_cardsFailureTimer) {
                    m_cardsFailureTimer->start();
                } else {
                    emit m_pageController->showNotificationMessage(
                        tr("Could not load servers (%1)").arg(httpStatus));
                    m_pendingCardsFailureStatus = 0;
                }
            });
    m_engine->rootContext()->setContextProperty("PeersImportController", m_peersImportController.get());

    // One plane per subscription: a subscription that already delivered v2
    // cards is never asked on the v1 endpoints again. Before this, every reload
    // walked the legacy per-protocol list for it — on Android that was five
    // `vless` requests to a shard without xray, ~25 s of sequential timeouts and
    // a "reload failed" line on top of a perfectly good server list. v1 stays
    // for subscriptions that have no cards (not migrated yet).
    m_apiConfigsController->setLegacyFetchAllowed([this](const QString &subscriptionId) {
        if (!m_peersImportController) {
            return true;
        }
        // A suspended subscription (spent quota, expired term) has no cards
        // either, but that is not a reason to ask the v1 plane: it answers
        // nothing as well, and the user saw `ErrorCode 1100` instead of the
        // warning that says what actually happened.
        if (m_peersImportController->isSuspended(subscriptionId)) {
            return false;
        }
        return !m_peersImportController->hasV2Cards(subscriptionId);
    });
    m_connectionController->setPeersImportController(m_peersImportController.get());

    // Settings → Subscriptions: ids from the server rows, details from the api.
    m_subscriptionsInfoController.reset(new SubscriptionsInfoController(m_serversModel, m_settings));
    m_engine->rootContext()->setContextProperty("SubscriptionsInfoController",
                                                m_subscriptionsInfoController.get());

    m_connectionReportController.reset(
            new ConnectionReportController(m_serversModel, m_settings));
    m_engine->rootContext()->setContextProperty("ConnectionReportController",
                                                m_connectionReportController.get());

    m_keyActivationController.reset(new KeyActivationController());
    m_engine->rootContext()->setContextProperty("KeyActivationController", m_keyActivationController.get());

    // shared tail of the subscription-id flows (entered UUID, frkn://sub/, activation key):
    // busy on, fetch the configs, import them ALL (no protocol selection screen), go home
    auto fetchSubscriptionConfigs = [this](const QString &subscriptionId, bool shared = false) {
        m_pageController->busyOn();
        m_pendingImportNavigation = true;
        // A fresh import is its own burst: a failure here must be reported even
        // when the previous reload left a "cards landed" flag behind.
        m_cardsLandedInBurst = false;
        if (m_cardsFailureTimer) {
            m_cardsFailureTimer->stop();
        }
        m_pendingCardsFailureStatus = 0;
        // Fresh import: the previous attempt's "nothing landed" verdict must
        // not fire against this one.
        m_importProducedNothing = false;
        if (m_importFailureTimer) {
            m_importFailureTimer->stop();
        }
        // (one-shot connection — reloadSubscriptionConfigs has its own signal)
        auto connection = QSharedPointer<QMetaObject::Connection>::create();
        *connection = connect(m_apiConfigsController.get(), &ApiConfigsController::fetchSubscriptionConfigsFinished, this,
                              [this, connection, subscriptionId](bool success) {
                                  disconnect(*connection);
                                  m_pageController->busyOff();
                                  qDebug() << "[CORE] fetch subscription configs result:" << success;
                                  // Peers cards live next to the imported connections: same
                                  // list, tunnels built on demand instead of fetched configs.
                                  // Refresh them whatever the v1 import did — a shard that
                                  // serves only peer protocols legitimately imports nothing,
                                  // and gating the refresh on `success` kept the cards out.
                                  m_peersImportController->refreshCards(subscriptionId, true);
                                  if (!success) {
                                      // Nothing came from the v1 plane. That is
                                      // normal for a subscription served only by
                                      // shard cards, so the verdict waits for
                                      // them: if they land the import worked, if
                                      // they do not the user is told instead of
                                      // being left on a screen that did nothing.
                                      m_importProducedNothing = true;
                                      if (m_importFailureTimer) {
                                          m_importFailureTimer->start();
                                      }
                                      return;
                                  }
                                  m_importProducedNothing = false;
                                  const int importedCount = m_apiConfigsController->installAllSubscriptionConfigs();
                                  qDebug() << "[CORE] imported all subscription configs:" << importedCount;
                                  if (importedCount > 0) {
                                      emit m_pageController->showNotificationMessage(
                                              tr("Imported %1 configurations").arg(importedCount));
                                      m_pendingImportNavigation = false;
                                      emit m_pageController->goToPageHome();
                                      return;
                                  }
                                  // "Fetched fine, imported nothing" is the same
                                  // empty screen as a failed fetch: wait for the
                                  // cards, and say so if they do not come either.
                                  m_importProducedNothing = true;
                                  if (m_importFailureTimer) {
                                      m_importFailureTimer->start();
                                  }
                              });
        m_apiConfigsController->fetchSubscriptionConfigs(subscriptionId, shared);
    };
    // The short-code resolve finishes on a network callback, outside this
    // scope: keep the continuation where the walker can reach it.
    m_fetchSubscriptionConfigs = fetchSubscriptionConfigs;

    connect(m_importController.get(), &ImportController::frknSubscriptionLinkDetected, this,
            [this, fetchSubscriptionConfigs](const QString &subscriptionId) {
                qDebug() << "[CORE] frkn subscription link detected:" << subscriptionId;
                fetchSubscriptionConfigs(subscriptionId);
            });

    // FRKN short code from the ЛК (k7f2-9mxq-4t): the resolver answers
    // {"subscription_id": ...}, which then takes the regular flow through the
    // mirror chain — see resolveShortCode().
    connect(m_importController.get(), &ImportController::frknShortCodeDetected, this,
            [this](const QString &code) {
                qDebug() << "[CORE] frkn short code detected:" << code;
                resolveShortCode(code, 0);
            });

    // frkn://sub/shared/<uuid> — the same import flow, authenticating by the
    // share token: /v1/services returns every server of the shared region.
    connect(m_importController.get(), &ImportController::frknSharedSubLinkDetected, this,
            [fetchSubscriptionConfigs](const QString &shareToken) {
                qDebug() << "[CORE] frkn shared subscription link detected";
                fetchSubscriptionConfigs(shareToken, true);
            });

    connect(m_importController.get(), &ImportController::frknActivationKeyDetected, this,
            [this](const QString &code) {
                qDebug() << "[CORE] frkn activation key detected";
                m_pageController->busyOn();
                m_keyActivationController->validateKey(code);
            });

    connect(m_keyActivationController.get(), &KeyActivationController::keyAlreadyLinked, this,
            [this, fetchSubscriptionConfigs](const QString &subscriptionId) {
                // validateKey armed one busy ref; fetchSubscriptionConfigs arms its
                // own. Close ours first or the counter stays at 1 and the spinner
                // hangs on screen after the servers have loaded.
                m_pageController->busyOff();
                fetchSubscriptionConfigs(subscriptionId);
            });

    connect(m_keyActivationController.get(), &KeyActivationController::keyActivated, this,
            [this, fetchSubscriptionConfigs](const QString &subscriptionId) {
                // Same balance as keyAlreadyLinked above.
                m_pageController->busyOff();
                fetchSubscriptionConfigs(subscriptionId);
            });

    connect(m_keyActivationController.get(), &KeyActivationController::keyErrorOccurred, this,
            [this](const QString &message) {
                m_pageController->busyOff();
                emit m_pageController->showErrorMessage(message);
            });

    connect(m_importController.get(), &ImportController::frknShareLinkDetected, this,
            [this](const QString &shareToken) {
                qDebug() << "[CORE] frkn share link detected";
                m_pageController->busyOn();
                m_apiConfigsController->importSharedConnection(shareToken);
                m_pageController->busyOff();
            });

    m_splitPresetsModel.reset(new SplitPresetsModel(m_settings, m_serversModel, this));
    m_engine->rootContext()->setContextProperty("SplitPresetsModel", m_splitPresetsModel.get());

    m_healthCheckController.reset(new HealthCheckController(m_serversModel, this));
    m_engine->rootContext()->setContextProperty("HealthCheckController", m_healthCheckController.get());
    m_connectionController->setHealthCheckController(m_healthCheckController.get());
    m_connectionReportController->setHealthCheckController(m_healthCheckController.get());

    m_serverTestController.reset(new ServerTestController(m_serversModel, m_settings, this));
    m_engine->rootContext()->setContextProperty("ServerTestController", m_serverTestController.get());
    // The speed test provisions a protocol the user picks but the pool has no
    // config for yet: that request goes through the peers plane, which owns the
    // prepare call and the per-card config cache.
    m_serverTestController->setPeersImportController(m_peersImportController.get());
    connect(m_apiConfigsController.get(), &ApiConfigsController::reloadSubscriptionConfigsFinished, this,
            [this](bool success) {
                if (!success) {
                    return;
                }
                // New reload cycle: nothing has landed yet, so a failure that
                // follows must not be suppressed by the previous cycle's success.
                m_cardsLandedInBurst = false;
                if (m_cardsFailureTimer) {
                    m_cardsFailureTimer->stop();
                }
                m_pendingCardsFailureStatus = 0;
                // The startup / periodic reload is the moment the cards of the
                // shard are re-read: a revoked grant must drop its row even when
                // the user never opens the subscription screen.
                // Guarded prune: only our own gateway rows, only for the
                // subscriptions that actually answered, and never on an empty
                // answer. A retired v1 connection (v2 migration) leaves the list;
                // a manual config or another provider's server cannot match.
                m_apiConfigsController->pruneAbsentRowsForFetched();
                const QString subscriptionId = m_apiConfigsController->getSubscriptionId();
                if (!subscriptionId.isEmpty()) {
                    m_peersImportController->refreshCards(subscriptionId);
                }
                // Every subscription that has peer rows is re-read too, not only
                // the one the v1 configs resolve to. A second imported
                // subscription (or a v2-only one) used to keep whatever row an
                // older build wrote — one card, no protocol variants — with no
                // way to switch the pool's protocol.
                for (const QString &id : m_serversModel->availableSubscriptions()) {
                    if (id != subscriptionId) {
                        m_peersImportController->refreshCards(id);
                    }
                }
                if (m_connectionController->isConnected() || m_connectionController->isConnectionInProgress()) {
                    return;
                }
                m_healthCheckController->startProbe(true);
            });

    // probes are only meaningful with the VPN off — once a tunnel comes up, in-flight
    // probes die (their traffic routes into the tunnel) and stale "offline" badges
    // would linger next to the very server we are connected to
    connect(m_vpnConnection.get(), &VpnConnection::connectionStateChanged, this, [this](Vpn::ConnectionState state) {
        if (state == Vpn::ConnectionState::Connecting || state == Vpn::ConnectionState::Connected) {
            m_healthCheckController->stopProbe();
            m_serversModel->clearHealthResults();
        }

        // Пробы на живом туннеле запрещены: они идут через VPN и дают ложные
        // «нода недоступна». При отключении старые вердикты стираем — они могли
        // быть получены через туннель и врать при следующем выборе адреса.
        if (m_healthCheckController) {
            const bool connected = state == Vpn::ConnectionState::Connected;
            m_healthCheckController->setTunnelActive(connected);
            if (connected) {
                m_healthCheckController->stopProbe();
            } else if (state == Vpn::ConnectionState::Disconnected && m_serversModel) {
                m_serversModel->clearHealthResults();
            }
        }

        // Same rule for the server test: a pass started while the tunnel is up
        // measures the exit path instead of the user's path to the node.
        if (m_serverTestController) {
            m_serverTestController->setTunnelActive(state == Vpn::ConnectionState::Connecting
                                                    || state == Vpn::ConnectionState::Connected);
        }

        // Автосбор телеметрии сессии: пока туннель поднят, клиент раз в минуту
        // пишет RTT до текущего сервера — это метрика качества канала.
        if (m_connectionReportController) {
            m_connectionReportController->setConnected(state == Vpn::ConnectionState::Connected);
            // Провал подключения = повод отправить отчёт без действий юзера.
            const bool userRequested = m_connectionController
                    ? m_connectionController->userDisconnectRequested()
                    : false;
            m_connectionReportController->handleConnectionState(static_cast<int>(state),
                                                               static_cast<int>(m_vpnConnection->lastError()),
                                                               userRequested);
        }
    });
}

// Walk the short-code mirrors in order: a 200 with a subscription id ends the
// walk, a 404 from a live mirror means the text was a legacy subscriber id
// after all, and a timeout / refused connection / 5xx means THIS mirror is
// unusable while the next one may not be. Only when the last one fails is the
// user told, and told the truth — "the resolver answered nothing", not "your
// code is invalid". A hardcoded s.frkn.org made a blocked zone read exactly
// like an invalid code, for the whole country at once.
void CoreController::resolveShortCode(const QString &code, int hostIndex)
{
    if (hostIndex == 0) {
        m_pageController->busyOn();
    }

    const QStringList hosts = apiDefs::shortCodeEndpoints();
    if (hostIndex >= hosts.size()) {
        qWarning() << "[FRKN] short code resolve failed: every mirror is down";
        m_pageController->busyOff();
        emit m_pageController->showErrorMessage(
                tr("Could not check the subscription code: no server answered. "
                   "Check your connection and try again."));
        return;
    }

    QNetworkRequest request;
    request.setUrl(QUrl(hosts.at(hostIndex) + QStringLiteral("s/") + code));
    request.setRawHeader("Accept", "application/json");
    // browsers get a 302 to the subscription page; we want the JSON payload
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    // Per host, not per call: a dead zone must hand over to the next mirror in
    // seconds instead of holding the import spinner for the api-wide 45 s.
    request.setTransferTimeout(apiDefs::shortCodeTimeoutMsecs);

    QNetworkReply *reply = amnApp->networkManager()->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, code, hostIndex]() {
        reply->deleteLater();

        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        QString subscriptionId;
        if (reply->error() == QNetworkReply::NoError && status == 200) {
            subscriptionId = QJsonDocument::fromJson(reply->readAll())
                                     .object()
                                     .value(QStringLiteral("subscription_id"))
                                     .toString();
        }
        if (!subscriptionId.isEmpty()) {
            // The resolve armed one busy ref; the fetch arms its own. Dropping
            // ours here keeps the counter balanced, otherwise the spinner stayed
            // on screen until the watchdog cut it.
            m_pageController->busyOff();
            if (m_fetchSubscriptionConfigs) {
                m_fetchSubscriptionConfigs(subscriptionId, false);
            }
            return;
        }
        if (status == 404) {
            // not a short code after all — legacy subscriber-id flow; its result
            // signals drive the page, busy stays on
            m_importController->fetchApiPath(QStringLiteral("/sub?id=") + QUrl::toPercentEncoding(code));
            return;
        }

        qWarning() << "[FRKN] short code resolve mirror failed:"
                   << apiDefs::shortCodeEndpoints().value(hostIndex) << reply->errorString()
                   << "status:" << status;
        resolveShortCode(code, hostIndex + 1);
    });
}

void CoreController::initAndroidController()
{
#ifdef Q_OS_ANDROID
    if (!AndroidController::initLogging()) {
        qFatal("Android logging initialization failed");
    }
    AndroidController::instance()->setSaveLogs(m_settings->isSaveLogs());
    connect(m_settings.get(), &Settings::saveLogsChanged, AndroidController::instance(), &AndroidController::setSaveLogs);

    AndroidController::instance()->setScreenshotsEnabled(m_settings->isScreenshotsEnabled());
    connect(m_settings.get(), &Settings::screenshotsEnabledChanged, AndroidController::instance(), &AndroidController::setScreenshotsEnabled);

    connect(m_settings.get(), &Settings::serverRemoved, AndroidController::instance(), &AndroidController::resetLastServer);

    connect(m_settings.get(), &Settings::settingsCleared, []() { AndroidController::instance()->resetLastServer(-1); });

    connect(AndroidController::instance(), &AndroidController::initConnectionState, this, [this](Vpn::ConnectionState state) {
        m_connectionController->onConnectionStateChanged(state);
        if (m_vpnConnection)
            m_vpnConnection->restoreConnection();
    });

    connect(AndroidController::instance(), &AndroidController::shakeDetected, m_pageController.get(), &PageController::shakeDetected);
    if (!AndroidController::instance()->initialize()) {
        qFatal("Android controller initialization failed");
    }

    connect(AndroidController::instance(), &AndroidController::importConfigFromOutside, this, [this](QString data) {
        emit m_pageController->goToPageHome();
        if (m_importController->extractConfigFromData(data)) {
            emit m_pageController->goToPageViewConfig();
        } else {
            oneshot_sub_fetch(m_importController.get(), m_pageController.get(), this);
        }
    });

    m_engine->addImageProvider(QLatin1String("installedAppImage"), new InstalledAppsImageProvider);
#endif
}

void CoreController::initAppleController()
{
#ifdef Q_OS_IOS
    IosController::Instance()->initialize();
    connect(IosController::Instance(), &IosController::importConfigFromOutside, this, [this](QString data) {
        emit m_pageController->goToPageHome();
        if (m_importController->extractConfigFromData(data)) {
            emit m_pageController->goToPageViewConfig();
        } else {
            oneshot_sub_fetch(m_importController.get(), m_pageController.get(), this);
        }
    });

    connect(IosController::Instance(), &IosController::shakeDetected, m_pageController.get(), &PageController::shakeDetected);

    connect(IosController::Instance(), &IosController::importBackupFromOutside, this, [this](QString filePath) {
        emit m_pageController->goToPageHome();
        m_pageController->goToPageSettingsBackup();
        emit m_settingsController->importBackupFromOutside(filePath);
    });

    QTimer::singleShot(0, this, [this]() { Dopamine::toggleScreenshots(m_settings->isScreenshotsEnabled()); });

    connect(m_settings.get(), &Settings::screenshotsEnabledChanged, [](bool enabled) { Dopamine::toggleScreenshots(enabled); });
#endif
}

void CoreController::initSignalHandlers()
{
    initErrorMessagesHandler();

    initApiCountryModelUpdateHandler();
    initContainerModelUpdateHandler();
    initTranslationsUpdatedHandler();
    initAutoConnectHandler();
    initAmneziaDnsToggledHandler();
    initPrepareConfigHandler();
    initStrictKillSwitchHandler();
}

void CoreController::initNotificationHandler()
{
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)
    m_notificationHandler.reset(NotificationHandler::create(nullptr));

    connect(m_vpnConnection.get(), &VpnConnection::connectionStateChanged, m_notificationHandler.get(),
            &NotificationHandler::setConnectionState);

    connect(m_notificationHandler.get(), &NotificationHandler::raiseRequested, m_pageController.get(), &PageController::raiseMainWindow);
    connect(m_notificationHandler.get(), &NotificationHandler::connectRequested, m_connectionController.get(),
            static_cast<void (ConnectionController::*)()>(&ConnectionController::openConnection));
    connect(m_notificationHandler.get(), &NotificationHandler::disconnectRequested, m_connectionController.get(),
            &ConnectionController::closeConnection);
    connect(this, &CoreController::translationsUpdated, m_notificationHandler.get(), &NotificationHandler::onTranslationsUpdated);

    auto* trayHandler = qobject_cast<SystemTrayNotificationHandler*>(m_notificationHandler.get());
    connect(this, &CoreController::websiteUrlChanged, trayHandler, &SystemTrayNotificationHandler::updateWebsiteUrl);

    // keep the tray menu's info item in sync with the currently selected server
    auto pushServerName = [this, trayHandler]() {
        trayHandler->setServerName(
                m_serversModel->data(m_serversModel->getDefaultServerIndex(), ServersModel::Roles::NameRole).toString());
    };
    connect(m_connectionController.get(), &ConnectionController::connectionStateChanged, trayHandler, pushServerName);
    connect(m_serversModel.get(), &ServersModel::defaultServerIndexChanged, trayHandler, pushServerName);
    pushServerName();
#endif
}

void CoreController::updateTranslator(const QLocale &locale)
{
    if (!m_translator->isEmpty()) {
        QCoreApplication::removeTranslator(m_translator.get());
    }

    QStringList availableTranslations;
    QDirIterator it(":/translations", QStringList("dopamine_*.qm"), QDir::Files);
    while (it.hasNext()) {
        availableTranslations << it.next();
    }

    // This code allow to load translation for the language only, without country code
    const QString lang = locale.name().split("_").first();
    const QString translationFilePrefix = QString(":/translations/dopamine_") + lang;
    QString strFileName = QString(":/translations/dopamine_%1.qm").arg(locale.name());
    for (const QString &translation : availableTranslations) {
        if (translation.contains(translationFilePrefix)) {
            strFileName = translation;
            break;
        }
    }

    if (m_translator->load(strFileName)) {
        if (QCoreApplication::installTranslator(m_translator.get())) {
            m_settings->setAppLanguage(locale);
        }
    } else {
        m_settings->setAppLanguage(QLocale::English);
    }

    m_engine->retranslate();

    emit translationsUpdated();
    emit websiteUrlChanged(m_languageModel->getCurrentSiteUrl());
}

void CoreController::initErrorMessagesHandler()
{
    connect(m_connectionController.get(), &ConnectionController::connectionErrorOccurred, this, [this](ErrorCode errorCode) {
        emit m_pageController->showErrorMessage(errorCode);
        emit m_vpnConnection->connectionStateChanged(Vpn::ConnectionState::Disconnected);
    });

    // Auto-select spent its attempts without a tunnel: tell the user to pick a
    // server by hand. The sentence is already translated on the controller side,
    // so it goes through the string overload — no ErrorCode link, because the
    // failure is not one server's.
    connect(m_connectionController.get(), &ConnectionController::autoSelectionGaveUp, this,
            [this](const QString &message) { emit m_pageController->showErrorMessage(message); });

    connect(m_apiConfigsController.get(), &ApiConfigsController::errorOccurred, m_pageController.get(),
            qOverload<ErrorCode>(&PageController::showErrorMessage));
}

void CoreController::setQmlRoot()
{
    m_systemController->setQmlRoot(m_engine->rootObjects().value(0));
}

void CoreController::initApiCountryModelUpdateHandler()
{
    connect(m_serversModel.get(), &ServersModel::updateApiCountryModel, this, [this]() {
        m_apiCountryModel->updateModel(m_serversModel->getProcessedServerData("apiAvailableCountries").toJsonArray(),
                                       m_serversModel->getProcessedServerData("apiServerCountryCode").toString());
    });
}

void CoreController::initContainerModelUpdateHandler()
{
    connect(m_serversModel.get(), &ServersModel::containersUpdated, m_containersModel.get(), &ContainersModel::updateModel);
    connect(m_serversModel.get(), &ServersModel::defaultServerContainersUpdated, m_defaultServerContainersModel.get(),
            &ContainersModel::updateModel);
    connect(m_serversModel.get(), &ServersModel::gatewayStacksExpanded, this, [this]() {
        m_splitPresetsModel->fetchPresets();
    });
    // warm the account_info cache on start, so opening the server card
    // doesn't do an API round-trip (served from cache for the next hour).
    // Skip while no default server is selected yet (first import in progress):
    // hasServersFromGatewayApiChanged fires again as soon as one appears.
    auto warmAccountInfoCache = [this]() {
        const int defaultIndex = m_serversModel->getDefaultServerIndex();
        if (m_serversModel->hasServersFromGatewayApi() && defaultIndex >= 0) {
            // processedIndex трогаем ТОЛЬКО если текущая строка не из API:
            // иначе открытая карточка перерисовывалась на сервер по умолчанию
            // (EU → PL1 сам собой).
            const int processedIndex = m_serversModel->getProcessedServerIndex();
            if (processedIndex < 0 || !m_serversModel->serverHasUsableConfig(processedIndex)) {
                m_serversModel->setProcessedServerIndex(defaultIndex);
            }
            m_apiSettingsController->getAccountInfo(true);
        }
    };
    connect(m_serversModel.get(), &ServersModel::hasServersFromGatewayApiChanged, this, warmAccountInfoCache);
    QTimer::singleShot(0, this, warmAccountInfoCache);
    m_serversModel->resetModel();
    // resetModel уже восстановил выбор юзера (Conf.selectedServerIndex)
    // the presets catalog is public — fetch on every app start
    m_splitPresetsModel->fetchPresets();
    auto refreshSubscription = [this]() {
        // cheap version poll; the heavy feed reload happens only when the
        // server-side catalog hash changed. Safe while connected: it refreshes
        // the stored list, the live tunnel keeps its own config.
        m_apiConfigsController->checkCatalogVersion();
    };
    QTimer::singleShot(0, this, refreshSubscription);
    auto *subscriptionRefreshTimer = new QTimer(this);
    subscriptionRefreshTimer->setInterval(30 * 60 * 1000);
    connect(subscriptionRefreshTimer, &QTimer::timeout, this, refreshSubscription);
    subscriptionRefreshTimer->start();
}

void CoreController::initTranslationsUpdatedHandler()
{
    connect(m_languageModel.get(), &LanguageModel::updateTranslations, this, &CoreController::updateTranslator);
    connect(this, &CoreController::translationsUpdated, m_languageModel.get(), &LanguageModel::translationsUpdated);
    connect(this, &CoreController::translationsUpdated, m_connectionController.get(), &ConnectionController::onTranslationsUpdated);
    // re-read pool-based server names (NameRole) after a UI language change
    connect(this, &CoreController::translationsUpdated, m_serversModel.get(), &ServersModel::onTranslationsUpdated);
}

void CoreController::initAutoConnectHandler()
{
    if (m_settingsController->isAutoConnectEnabled() && m_serversModel->getDefaultServerIndex() >= 0) {
        QTimer::singleShot(1000, this, [this]() { m_connectionController->openConnection(); });
    }
}

void CoreController::initAmneziaDnsToggledHandler()
{
    connect(m_settingsController.get(), &SettingsController::amneziaDnsToggled, m_serversModel.get(), &ServersModel::toggleAmneziaDns);
}

void CoreController::initPrepareConfigHandler()
{
    connect(m_connectionController.get(), &ConnectionController::prepareConfig, this, [this]() {
        emit m_vpnConnection->connectionStateChanged(Vpn::ConnectionState::Preparing);

        // auto-select picks the server itself — validating the UI-selected default
        // server here would block auto mode whenever that server was never connected
        if (m_settings->isAutoServerSelection()) {
            m_connectionController->openConnection();
            return;
        }

        // Конфиг, который уже подключался, не «портится» сам: проверять его
        // на каждом коннекте — лишний сетевой round-trip на критическом пути
        // (именно он висел в «Preparing» на плохой сети). Валидируем только
        // когда строка ещё ни разу не поднималась.
        const int row = m_serversModel->getProcessedServerIndex();
        if (row >= 0 && m_serversModel->serverHasUsableConfig(row)) {
            m_connectionController->openConnection();
            return;
        }

        // A peers row has no config until its own tunnel is created on the first
        // connect (PeersImportController::ensureTunnelForRow). The gateway
        // validation below would stop it with "no VPN configuration on this
        // server" before the connect ever reaches that lazy creation.
        if (row >= 0 && !m_serversModel->peerCardId(row).isEmpty()) {
            m_connectionController->openConnection();
            return;
        }

        if (!m_apiConfigsController->isConfigValid()) {
            emit m_vpnConnection->connectionStateChanged(Vpn::ConnectionState::Disconnected);
            return;
        }

        m_installController->validateConfig();
    });

    connect(m_installController.get(), &InstallController::configValidated, this, [this](bool isValid) {
        if (!isValid) {
            emit m_vpnConnection->connectionStateChanged(Vpn::ConnectionState::Disconnected);
            return;
        }

        m_connectionController->openConnection();
    });
}

void CoreController::initStrictKillSwitchHandler()
{
    connect(m_settingsController.get(), &SettingsController::strictKillSwitchEnabledChanged, m_vpnConnection.get(),
            &VpnConnection::onKillSwitchModeChanged);
}

QSharedPointer<PageController> CoreController::pageController() const
{
    return m_pageController;
}

void CoreController::openConnectionByIndex(int serverIndex)
{
    if (m_serversModel) {
        m_serversModel->setProcessedServerIndex(serverIndex);
        m_serversModel->setDefaultServerIndex(serverIndex);
    }
    m_connectionController->toggleConnection();
}

void CoreController::importConfigFromData(const QString &data)
{
    if (!m_importController)
        return;

    if (m_importController->extractConfigFromData(data)) {
        m_importController->queueConfigForConfirmation();
        emit m_pageController->goToPageConfigSource();
    } else {
        oneshot_sub_fetch(m_importController.get(), m_pageController.get(), this);
    }
}

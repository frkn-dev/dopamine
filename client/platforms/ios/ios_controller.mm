#include "ios_controller.h"
#import <UserNotifications/UserNotifications.h>

#include <QDebug>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QThread>
#include <QEventLoop>

#include <openssl/evp.h>
#include <openssl/rand.h>

#include "../protocols/vpnprotocol.h"
#include "core/api/apiUtils.h"
#import "ios_controller_wrapper.h"
#import "StoreKitController.h"

static QPair<QString, QString> generateWireGuardKeyPair()
{
    constexpr size_t X25519_KEY_LENGTH = 32;
    unsigned char priv[X25519_KEY_LENGTH];
    if (RAND_priv_bytes(priv, X25519_KEY_LENGTH) <= 0)
        return {};

    EVP_PKEY *pKey = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, nullptr, priv, X25519_KEY_LENGTH);
    if (!pKey)
        return {};

    size_t keySize = X25519_KEY_LENGTH;
    unsigned char pub[X25519_KEY_LENGTH];
    EVP_PKEY_get_raw_public_key(pKey, pub, &keySize);
    EVP_PKEY_free(pKey);

    return {
        QByteArray::fromRawData(reinterpret_cast<char *>(priv), keySize).toBase64(),
        QByteArray::fromRawData(reinterpret_cast<char *>(pub), keySize).toBase64()
    };
}

static QString x25519PublicKeyFromPrivate(const QString &privateKeyBase64)
{
    constexpr int X25519_KEY_LENGTH = 32;
    const QByteArray priv = QByteArray::fromBase64(privateKeyBase64.toUtf8());
    if (priv.size() != X25519_KEY_LENGTH)
        return {};

    EVP_PKEY *pKey = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, nullptr,
                                                  reinterpret_cast<const unsigned char *>(priv.constData()),
                                                  X25519_KEY_LENGTH);
    if (!pKey)
        return {};

    unsigned char pub[X25519_KEY_LENGTH];
    size_t keySize = X25519_KEY_LENGTH;
    QString result;
    if (EVP_PKEY_get_raw_public_key(pKey, pub, &keySize) > 0 && keySize == static_cast<size_t>(X25519_KEY_LENGTH)) {
        result = QByteArray(reinterpret_cast<char *>(pub), static_cast<int>(keySize)).toBase64();
    }
    EVP_PKEY_free(pKey);
    return result;
}

// Parse a wg-quick/AWG INI-style config into a key-value map. This is used as a fallback
// when the JSON fields in last_config are missing or inconsistent, especially for API configs.
static QMap<QString, QString> parseWgQuickConfig(const QString &iniConfig)
{
    QMap<QString, QString> result;
    const auto lines = iniConfig.split('\n');
    for (const QString &line : lines) {
        const int eqIndex = line.indexOf('=');
        if (eqIndex <= 0)
            continue;
        QString key = line.left(eqIndex).trimmed();
        QString value = line.mid(eqIndex + 1).trimmed();
        if (!key.isEmpty() && !value.isEmpty()) {
            result[key] = value;
        }
    }
    return result;
}

const char* Action::start = "start";
const char* Action::restart = "restart";
const char* Action::stop = "stop";
const char* Action::getTunnelId = "getTunnelId";
const char* Action::getStatus = "status";

const char* MessageKey::action = "action";
const char* MessageKey::tunnelId = "tunnelId";
const char* MessageKey::config = "config";
const char* MessageKey::errorCode = "errorCode";
const char* MessageKey::host = "host";
const char* MessageKey::port = "port";
const char* MessageKey::isOnDemand = "is-on-demand";
const char* MessageKey::SplitTunnelType = "SplitTunnelType";
const char* MessageKey::SplitTunnelSites = "SplitTunnelSites";

#if !MACOS_NE
static UIViewController* getViewController() {
    UIApplication *application = [UIApplication sharedApplication];

    if (@available(iOS 13.0, *)) {
        for (UIScene *scene in application.connectedScenes) {
            if (scene.activationState != UISceneActivationStateForegroundActive) {
                continue;
            }

            if (![scene isKindOfClass:[UIWindowScene class]]) {
                continue;
            }

            UIWindowScene *windowScene = (UIWindowScene *)scene;

            for (UIWindow *window in windowScene.windows) {
                if (window.isKeyWindow && window.rootViewController) {
                    return window.rootViewController;
                }
            }

            for (UIWindow *window in windowScene.windows) {
                if (!window.isHidden && window.rootViewController) {
                    return window.rootViewController;
                }
            }
        }
    }

    for (UIWindow *window in application.windows) {
        if (window.isKeyWindow && window.rootViewController) {
            return window.rootViewController;
        }
    }

    for (UIWindow *window in application.windows) {
        if (window.rootViewController) {
            return window.rootViewController;
        }
    }

    return nil;
}
#endif

Vpn::ConnectionState iosStatusToState(NEVPNStatus status) {
  switch (status) {
    case NEVPNStatusInvalid:
        return Vpn::ConnectionState::Unknown;
    case NEVPNStatusDisconnected:
        return Vpn::ConnectionState::Disconnected;
    case NEVPNStatusConnecting:
        return Vpn::ConnectionState::Connecting;
    case NEVPNStatusConnected:
        return Vpn::ConnectionState::Connected;
    case NEVPNStatusReasserting:
        return Vpn::ConnectionState::Connecting;
    case NEVPNStatusDisconnecting:
        return Vpn::ConnectionState::Disconnecting;
    default:
        return Vpn::ConnectionState::Unknown;
}
}

namespace {
constexpr int kHandshakeTimeoutMs = 3000;
constexpr int kStatusRequestTimeoutMs = 5000;
// Подтверждением рукопожатия достаточно первых принятых байт: ответ WG/AWG —
// ~148 байт. Прежний порог 4096 ждал «настоящего» трафика, из-за чего UI висел
// в Connecting ещё 5-6 секунд после того, как туннель уже работал.
constexpr uint64_t kHandshakeRxThreshold = 64;
bool isWireGuardBasedProto(frkn::Proto proto) {
    return proto == frkn::Proto::WireGuard || proto == frkn::Proto::Awg;
}

uint64_t uint64FromResponse(NSDictionary *response, NSString *key, uint64_t fallback = 0) {
    id value = response[key];
    if (!value || value == [NSNull null]) {
        return fallback;
    }
    if ([value isKindOfClass:[NSNumber class]]) {
        return [(NSNumber *)value unsignedLongLongValue];
    }
    if ([value isKindOfClass:[NSString class]]) {
        const char *str = [(NSString *)value UTF8String];
        if (str && *str) {
            return strtoull(str, nullptr, 10);
        }
    }
    return fallback;
}

long long int64FromResponse(NSDictionary *response, NSString *key, long long fallback = 0) {
    id value = response[key];
    if (!value || value == [NSNull null]) {
        return fallback;
    }
    if ([value isKindOfClass:[NSNumber class]]) {
        return [(NSNumber *)value longLongValue];
    }
    if ([value isKindOfClass:[NSString class]]) {
        const char *str = [(NSString *)value UTF8String];
        if (str && *str) {
            return strtoll(str, nullptr, 10);
        }
    }
    return fallback;
}
}

namespace {
IosController* s_instance = nullptr;

// ARC is OFF for this target (no -fobjc-arc in the compile flags), so an ObjC
// pointer kept in a C++ member is a plain raw pointer. The manager handed over
// by `loadAllFromPreferences` lives in that completion's autorelease pool and is
// gone at the next drain, while the async continuation in connectVpn() still
// messages `m_currentTunnel.connection` — that is the SIGSEGV in objc_msgSend
// (and the `doesNotRecognizeSelector` SIGABRT twin) seen in the device crash
// reports, always inside the connectVpn block.
//
// Both helpers below own the invariant: the slot holds a +1 reference.
void retainTunnel(NETunnelProviderManager*& slot, NETunnelProviderManager* value)
{
    if (slot == value) {
        return;
    }
    NETunnelProviderManager* previous = slot;
    slot = [value retain];
    [previous release];
}

// For a value we already own (+1): `[[NETunnelProviderManager alloc] init]`.
void ownTunnel(NETunnelProviderManager*& slot, NETunnelProviderManager* value)
{
    NETunnelProviderManager* previous = slot;
    slot = value;
    [previous release];
}
}

IosController::IosController() : QObject()
{
    s_instance = this;
    // Диагностический маркер: по нему видно, что на устройстве запущен именно
    // этот билд (временная отладка долгих коннектов).
    [[NSUserDefaults standardUserDefaults] setObject:@"dbg-2" forKey:@"DbgBuild"];
    [[NSUserDefaults standardUserDefaults] synchronize];
    // __bridge_retained: в заголовке поле хранится как void*, поэтому ARC его
    // не удерживает. Без retain обёртка освобождалась, а асинхронный блок в
    // connectVpn() продолжал слать ей сообщения (removeObserver/addObserver) —
    // отсюда SIGSEGV в objc_msgSend при быстром переключении серверов.
    m_iosControllerWrapper = (__bridge_retained void *)[[IosControllerWrapper alloc] initWithCppController:this];

    // Initialize StoreKitController early to start observing the payment queue
    [StoreKitController sharedInstance];

    [[NSNotificationCenter defaultCenter]
        removeObserver: (__bridge NSObject *)m_iosControllerWrapper];
    [[NSNotificationCenter defaultCenter]
        addObserver: (__bridge NSObject *)m_iosControllerWrapper selector:@selector(vpnStatusDidChange:) name:NEVPNStatusDidChangeNotification object:nil];
    [[NSNotificationCenter defaultCenter]
        addObserver: (__bridge NSObject *)m_iosControllerWrapper selector:@selector(vpnConfigurationDidChange:) name:NEVPNConfigurationChangeNotification object:nil];

}

void IosController::emitConnectionStateIfChanged(Vpn::ConnectionState state)
{
    if (m_lastEmittedState == state) {
        return;
    }
    m_lastEmittedState = state;
    emit connectionStateChanged(state);
}

void IosController::postLocalNotification(const QString &title, const QString &body)
{
    // The completion handler runs later, on the notification service's own
    // queue, after this function has returned. Capturing `title`/`body` (the
    // QString references) into the block left them dangling and the first
    // `toNSString()` crashed the app with EXC_BAD_ACCESS in
    // +[NSString stringWithCharacters:length:] — first time an alert fired
    // (after an import that raised a warning, so the card refresh died with
    // the process and the list stayed on the v1 rows). Hold owned copies the
    // block can read safely.
    const QString notificationTitle = title;
    const QString notificationBody = body;
    UNUserNotificationCenter *center = [UNUserNotificationCenter currentNotificationCenter];
    [center requestAuthorizationWithOptions:(UNAuthorizationOptionAlert | UNAuthorizationOptionSound)
                          completionHandler:^(BOOL granted, NSError *error) {
        if (!granted) {
            qDebug() << "IosController::postLocalNotification : not authorized" << error.localizedDescription;
            return;
        }
        UNMutableNotificationContent *content = [[UNMutableNotificationContent alloc] init];
        content.title = notificationTitle.toNSString();
        content.body = notificationBody.toNSString();
        content.sound = [UNNotificationSound defaultSound];
        UNNotificationRequest *request = [UNNotificationRequest requestWithIdentifier:@"frkn.subscriptionAlert"
                                                                             content:content
                                                                             trigger:nil];
        [center addNotificationRequest:request withCompletionHandler:^(NSError *addError) {
            if (addError) {
                qDebug() << "IosController::postLocalNotification : add failed" << addError.localizedDescription;
            }
        }];
    }];
}

IosController* IosController::Instance() {
    if (!s_instance) {
        s_instance = new IosController();
    }

    return s_instance;
}

bool IosController::initialize()
{
    __block bool ok = true;
    [NETunnelProviderManager loadAllFromPreferencesWithCompletionHandler:^(NSArray<NETunnelProviderManager *> * _Nullable managers, NSError * _Nullable error) {
        @try {
            if (error) {
                qDebug() << "IosController::initialize : Error:" << [error.localizedDescription UTF8String];
                emit connectionStateChanged(Vpn::ConnectionState::Error);
                ok = false;
                return;
            }

            NSInteger managerCount = managers.count;
            qDebug() << "IosController::initialize : We have received managers:" << (long)managerCount;


            for (NETunnelProviderManager *manager in managers) {
                qDebug() << "IosController::initialize : VPNC: " << manager.localizedDescription;

                // accept transient states too, not just Connected: on relaunch during
                // Reasserting/Connecting the tunnel was previously missed entirely and
                // status polling (bitrate, stats) stayed dead until a manual reconnect
                const NEVPNStatus status = manager.connection.status;
                if (status == NEVPNStatusConnected || status == NEVPNStatusReasserting
                    || status == NEVPNStatusConnecting) {
                    retainTunnel(m_currentTunnel, manager);
                    qDebug() << "IosController::initialize : VPN tunnel present with" << manager.localizedDescription
                             << "status" << (long)status;
                    emit connectionStateChanged(status == NEVPNStatusConnecting ? Vpn::ConnectionState::Connecting
                                                                                : Vpn::ConnectionState::Connected);
                    break;
                }
            }
        }
        @catch (NSException *exception) {
            qDebug() << "IosController::setTunnel : exception" << QString::fromNSString(exception.reason);
            ok = false;
        }
    }];

    return ok;
}

bool IosController::connectVpn(frkn::Proto proto, const QJsonObject& configuration)
{
    m_proto = proto;
    m_rawConfig = configuration;
    m_serverAddress = configuration.value(config_key::hostName).toString().toNSString();

    // A new connect invalidates any handshake state from a previous tunnel —
    // otherwise switching between WG-based servers would skip handshake
    // verification (and its failure handling) on the new server entirely.
    m_handshakeAwaiting = false;
    m_handshakeConfirmed = false;
    m_handshakeRetries = 0;
    m_handshakeTimer.invalidate();
    m_statusRequestInFlight = false;

    // One system VPN profile for the whole app: other clients show a single
    // entry in Settings → VPN, while we used to spawn a profile per
    // server/protocol/address. The manager is reconfigured on every connect —
    // the NE extension handles all protocols through the same bundle id.
    NSString *tunnelName = @"Dopamine";

    qDebug() << "IosController::connectVpn" << QString::fromNSString(tunnelName);

    retainTunnel(m_currentTunnel, nil);

    __block bool isNewTunnelCreated = false;

    // The NE preference load/save is slow (up to several seconds), so the whole
    // continuation runs async: observer re-registration and the per-protocol
    // setup happen only after the manager is configured and any previous tunnel
    // has fully stopped (see the completion handler below). Blocking the caller
    // on a semaphore here used to freeze the UI for the whole duration.
    // NETunnelProviderManager and the setup* methods must run on the main queue.
    void (^proceed)(void) = ^{
        [[NSNotificationCenter defaultCenter]
            removeObserver:(__bridge NSObject *)m_iosControllerWrapper];

        [[NSNotificationCenter defaultCenter]
            addObserver:(__bridge NSObject *)m_iosControllerWrapper
                selector:@selector(vpnStatusDidChange:)
                name:NEVPNStatusDidChangeNotification
                object:m_currentTunnel.connection];

        if (proto == frkn::Proto::WireGuard) {
            setupWireGuard();
            return;
        }
        if (proto == frkn::Proto::Awg) {
            setupAwg();
            return;
        }
        if (proto == frkn::Proto::Xray) {
            setupXray();
            return;
        }
        if (proto == frkn::Proto::SSXray) {
            setupSSXray();
            return;
        }
    };

    [NETunnelProviderManager loadAllFromPreferencesWithCompletionHandler:^(NSArray<NETunnelProviderManager *> * _Nullable managers, NSError * _Nullable error) {
        @try {
            if (error) {
                qDebug() << "IosController::connectVpn : VPNC: loadAllFromPreferences error:" << [error.localizedDescription UTF8String];
                emit connectionStateChanged(Vpn::ConnectionState::Error);
                return;
            }

            NSInteger managerCount = managers.count;
            qDebug() << "IosController::connectVpn : We have received managers:" << (long)managerCount;

            for (NETunnelProviderManager *manager in managers) {
                if ([manager.localizedDescription isEqualToString:tunnelName]) {
                    retainTunnel(m_currentTunnel, manager);
                    qDebug() << "IosController::connectVpn : Using the shared tunnel:" << manager.localizedDescription;
                    break;
                }
            }

            if (!m_currentTunnel) {
                isNewTunnelCreated = true;
                ownTunnel(m_currentTunnel, [[NETunnelProviderManager alloc] init]);
                m_currentTunnel.localizedDescription = tunnelName;
                qDebug() << "IosController::connectVpn : Creating the shared tunnel" << m_currentTunnel.localizedDescription;
            }

            // Switching servers while connected: explicitly stop any other active
            // tunnel. Relying on the system to supersede the old session proved
            // unreliable — the previous tunnel could stay up and keep the traffic
            // while the UI already reported the new server as connected.
            NSMutableArray<NETunnelProviderManager *> *stoppedManagers = [NSMutableArray array];
            for (NETunnelProviderManager *manager in managers) {
                if (manager != m_currentTunnel
                    && manager.connection.status != NEVPNStatusDisconnected
                    && manager.connection.status != NEVPNStatusDisconnecting
                    && manager.connection.status != NEVPNStatusInvalid) {
                    qDebug() << "IosController::connectVpn : Stopping previously active tunnel:" << manager.localizedDescription;
                    [manager.connection stopVPNTunnel];
                    [stoppedManagers addObject:manager];
                }
            }

            // Legacy per-server profiles from older versions: stop them above,
            // drop them here so Settings → VPN shows just the single "Dopamine"
            for (NETunnelProviderManager *manager in managers) {
                if (manager != m_currentTunnel && isOurManager(manager)) {
                    qDebug() << "IosController::connectVpn : Removing legacy tunnel profile:" << manager.localizedDescription;
                    [manager removeFromPreferencesWithCompletionHandler:nil];
                }
            }

            // The stop above is async — if the new tunnel starts while the old
            // provider is still alive, both end up with their own utun and the
            // old one may win the routes (UI says new server, traffic exits the
            // old one). Wait until every manager we stopped is fully Disconnected.
            //
            // IMPORTANT: this completion handler may run on the MAIN queue, so
            // the wait must not block here (it froze the whole UI for the full
            // 5s — and since the status notification is also delivered on the
            // main thread, the wait could never finish early anyway). Poll from
            // a background queue instead, then proceed on the main queue.
            if (stoppedManagers.count > 0) {
                dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
                    const qint64 deadline = QDateTime::currentMSecsSinceEpoch() + 5000;
                    BOOL allStopped = NO;
                    while (QDateTime::currentMSecsSinceEpoch() < deadline) {
                        allStopped = YES;
                        for (NETunnelProviderManager *manager in stoppedManagers) {
                            if (manager.connection.status != NEVPNStatusDisconnected
                                && manager.connection.status != NEVPNStatusInvalid) {
                                allStopped = NO;
                                break;
                            }
                        }
                        if (allStopped) {
                            break;
                        }
                        [NSThread sleepForTimeInterval:0.1];
                    }
                    if (!allStopped) {
                        qWarning() << "IosController::connectVpn : timed out waiting for the previous tunnel to stop";
                    }
                    dispatch_async(dispatch_get_main_queue(), proceed);
                });
            } else {
                dispatch_async(dispatch_get_main_queue(), proceed);
            }

        }
        @catch (NSException *exception) {
            qDebug() << "IosController::connectVpn : exception" << QString::fromNSString(exception.reason);
            retainTunnel(m_currentTunnel, nil);
        }
    }];

    // Async by design: the continuation above reports failures through
    // connectionStateChanged(Vpn::ConnectionState::Error) instead of a return value.
    return true;
}

void IosController::disconnectVpn()
{
    stopDNSProxy();

    if (!m_currentTunnel) {
        return;
    }

    if ([m_currentTunnel.connection isKindOfClass:[NETunnelProviderSession class]]) {
        [(NETunnelProviderSession *)m_currentTunnel.connection stopTunnel];
    }
}

void IosController::startDNSProxy()
{
    if (@available(iOS 14.0, *)) {
        // Hand the preset domain list to the extension: the two providers are
        // separate processes and NEDNSProxyProvider exposes no configuration.
        NSUserDefaults *defaults = [[NSUserDefaults alloc] initWithSuiteName:@"group.org.frkn.dopamine"];
        if (defaults) {
            const QJsonArray domains = m_rawConfig[config_key::splitTunnelDomains].toArray();
            NSMutableArray<NSString *> *names = [NSMutableArray array];
            for (const auto &value : domains) {
                const QString entry = value.toString().trimmed();
                if (!entry.isEmpty()) {
                    [names addObject:entry.toNSString()];
                }
            }
            [defaults setObject:names forKey:@"dnsProxyDomains"];
            const QString side = m_rawConfig[config_key::splitTunnelDomainsSide].toString();
            [defaults setObject:side.toNSString() forKey:@"dnsProxyDomainsSide"];

            // Also write a file: the extension is long-lived and does not restart
            // on every reconnect, so it re-reads this on each query. UserDefaults
            // is cached per process and would keep the first (empty) list.
            NSURL *container = [[NSFileManager defaultManager]
                containerURLForSecurityApplicationGroupIdentifier:@"group.org.frkn.dopamine"];
            if (container) {
                NSDictionary *payload = @{
                    @"domains": names,
                    @"side": side.toNSString()
                };
                NSData *json = [NSJSONSerialization dataWithJSONObject:payload options:0 error:nil];
                if (json) {
                    [json writeToURL:[container URLByAppendingPathComponent:@"dnsPresets.json"]
                         atomically:YES];
                }
            }

            qDebug().nospace() << "IosController::startDNSProxy : preset domains=" << names.count
                               << " side=" << side;
        }

        NEDNSProxyManager *manager = NEDNSProxyManager.sharedManager;

        [manager loadFromPreferencesWithCompletionHandler:^(NSError *loadError) {
            if (loadError) {
                qDebug().nospace() << "IosController::startDNSProxy : load error " << loadError.localizedDescription.UTF8String;
                return;
            }

            NEDNSProxyProviderProtocol *proto = [[NEDNSProxyProviderProtocol alloc] init];
            proto.providerBundleIdentifier = [NSString stringWithUTF8String:DNS_PROXY_BUNDLEID];
            manager.providerProtocol = proto;
            manager.localizedDescription = @"Dopamine DNS";
            manager.enabled = YES;

            [manager saveToPreferencesWithCompletionHandler:^(NSError *saveError) {
                if (saveError) {
                    qDebug().nospace() << "IosController::startDNSProxy : save error " << saveError.localizedDescription.UTF8String;
                    return;
                }

                // A DNS proxy needs no explicit start: saving with enabled=YES is
                // what makes the system load the extension. Re-read it so the
                // reported state reflects what the system actually did.
                [manager loadFromPreferencesWithCompletionHandler:^(NSError *reloadError) {
                    if (reloadError) {
                        qDebug().nospace() << "IosController::startDNSProxy : reload error " << reloadError.localizedDescription.UTF8String;
                        return;
                    }
                    qDebug().nospace() << "IosController::startDNSProxy : enabled="
                                       << (manager.isEnabled ? "yes" : "no");
                }];
            }];
        }];
    }
}

void IosController::stopDNSProxy()
{
    if (@available(iOS 14.0, *)) {
        NEDNSProxyManager *manager = NEDNSProxyManager.sharedManager;

        if (!manager.isEnabled) {
            return;
        }

        manager.enabled = NO;
        [manager saveToPreferencesWithCompletionHandler:^(NSError *saveError) {
            if (saveError) {
                qDebug().nospace() << "IosController::stopDNSProxy : save error " << saveError.localizedDescription.UTF8String;
                return;
            }
            qDebug() << "IosController::stopDNSProxy : disabled";
        }];
    }
}


void IosController::clearStatusRequest()
{
    m_statusRequestInFlight = false;
}

bool IosController::isTunnelUp() const
{
    if (!m_currentTunnel) {
        return false;
    }
    const NEVPNStatus status = m_currentTunnel.connection.status;
    return status == NEVPNStatusConnected || status == NEVPNStatusReasserting;
}

bool IosController::resumeStatusPolling()
{
    if (!isTunnelUp()) {
        return false;
    }
    m_handshakeConfirmed = true;
    m_handshakeAwaiting = false;
    m_handshakeRetries = 0;
    m_statusRequestInFlight = false;
    return true;
}

void IosController::checkStatus()
{
    if (!m_currentTunnel) {
        return;
    }

    const NEVPNStatus tunnelStatus = m_currentTunnel.connection.status;
    if (tunnelStatus != NEVPNStatusConnected && tunnelStatus != NEVPNStatusReasserting) {
        return;
    }

    if (m_statusRequestInFlight.exchange(true)) {
        // a reply to a request issued before the app was suspended may never
        // arrive — one wedged flag used to kill the speed meter (and the WG
        // handshake watchdog) until a reconnect. Expire stale in-flight marks.
        const bool stale = !m_statusRequestTimer.isValid()
                || m_statusRequestTimer.elapsed() > kStatusRequestTimeoutMs;
        if (!stale) {
            return;
        }
        m_statusRequestInFlight.store(false);
        if (m_statusRequestInFlight.exchange(true)) {
            return;
        }
    }
    m_statusRequestTimer.start();

    NSString *actionKey = [NSString stringWithUTF8String:MessageKey::action];
    NSString *actionValue = [NSString stringWithUTF8String:Action::getStatus];
    NSString *tunnelIdKey = [NSString stringWithUTF8String:MessageKey::tunnelId];
    NSString *tunnelIdValue = !m_tunnelId.isEmpty() ? m_tunnelId.toNSString() : @"";

    NSDictionary* message = @{actionKey: actionValue, tunnelIdKey: tunnelIdValue};
    dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
    sendVpnExtensionMessage(message, [&](NSDictionary* response){
        if (!response) {
            QMetaObject::invokeMethod(this, [this]() {
                m_statusRequestInFlight = false;
            }, Qt::QueuedConnection);
            return;
        }

        const uint64_t txBytes = uint64FromResponse(response, @"tx_bytes");
        const uint64_t rxBytes = uint64FromResponse(response, @"rx_bytes");
        const long long last_handshake_time_sec = int64FromResponse(response, @"last_handshake_time_sec");

        QMetaObject::invokeMethod(this, [this, txBytes, rxBytes, last_handshake_time_sec]() {
            if (isWireGuardBasedProto(m_proto) && m_handshakeAwaiting) {
                // Only server-side evidence counts: a completed handshake or actual
                // received bytes. Our own tx is NOT proof — with AWG junk packets
                // and system traffic it crosses any threshold even when the server
                // is dead, which used to produce a false "Connected".
                const bool hasFreshHandshake = (last_handshake_time_sec > 0) ||
                        (rxBytes >= kHandshakeRxThreshold);

                if (hasFreshHandshake) {
                    m_handshakeConfirmed = true;
                    m_handshakeAwaiting = false;
                    m_handshakeRetries = 0;
                    m_handshakeTimer.invalidate();
                    qDebug() << "IosController::checkStatus : handshake confirmed";
                    emitConnectionStateIfChanged(Vpn::ConnectionState::Connected);
                } else if (m_handshakeTimer.isValid() &&
                           m_handshakeTimer.elapsed() > kHandshakeTimeoutMs) {
                    m_handshakeTimer.restart();
                    if (m_handshakeRetries < 1) {
                        // one grace period — UDP handshakes can be lost on flaky links
                        m_handshakeRetries++;
                        qDebug() << "IosController::checkStatus : handshake timed out, retrying";
                        emitConnectionStateIfChanged(Vpn::ConnectionState::Reconnecting);
                    } else {
                        qWarning() << "IosController::checkStatus : WG handshake failed, stopping the tunnel";
                        m_handshakeAwaiting = false;
                        m_handshakeConfirmed = false;
                        m_handshakeRetries = 0;
                        m_handshakeTimer.invalidate();
                        [m_currentTunnel.connection stopVPNTunnel];
                        emitConnectionStateIfChanged(Vpn::ConnectionState::Error);
                    }
                }
            }

            if (rxBytes >= m_rxBytes && txBytes >= m_txBytes) {
                emit bytesChanged(rxBytes - m_rxBytes, txBytes - m_txBytes);
            }
            m_rxBytes = rxBytes;
            m_txBytes = txBytes;
            m_statusRequestInFlight = false;
        }, Qt::QueuedConnection);
    });
    });
}

void IosController::vpnStatusDidChange(void *pNotification)
{
    NETunnelProviderSession *session = (NETunnelProviderSession *)pNotification;

    // Ignore status events from sessions of OTHER managers. When switching
    // servers (or advancing auto-selection) we stop the previous tunnel, and its
    // teardown Disconnecting/Disconnected used to leak into the state machine
    // mid-connect — read as "the new attempt failed", it made auto-selection
    // instantly skip every candidate. Only the tunnel we are currently
    // configuring gets to drive the state.
    if (!session || !m_currentTunnel || session != m_currentTunnel.connection) {
        return;
    }

    {
        qDebug() << "IosController::vpnStatusDidChange" << iosStatusToState(session.status) << session;

        if (session.status == NEVPNStatusDisconnected) {
            if (@available(iOS 16.0, *)) {
                [session fetchLastDisconnectErrorWithCompletionHandler:^(NSError * _Nullable error) {
                    if (error != nil) {
                        qDebug() << "Disconnect error" << error.domain << error.code << error.localizedDescription;

                        if ([error.domain isEqualToString:NEVPNConnectionErrorDomain]) {
                            switch (error.code) {
                                case NEVPNConnectionErrorOverslept:
                                    qDebug() << "Disconnect error info" << "The VPN connection was terminated because the system slept for an extended period of time.";
                                    break;
                                case NEVPNConnectionErrorNoNetworkAvailable:
                                    qDebug() << "Disconnect error info" << "The VPN connection could not be established because the system is not connected to a network.";
                                    break;
                                case NEVPNConnectionErrorUnrecoverableNetworkChange:
                                    qDebug() << "Disconnect error info" << "The VPN connection was terminated because the network conditions changed in such a way that the VPN connection could not be maintained.";
                                    break;
                                case NEVPNConnectionErrorConfigurationFailed:
                                    qDebug() << "Disconnect error info" << "The VPN connection could not be established because the configuration is invalid. ";
                                    break;
                                case NEVPNConnectionErrorServerAddressResolutionFailed:
                                    qDebug() << "Disconnect error info" << "The address of the VPN server could not be determined.";
                                    break;
                                case NEVPNConnectionErrorServerNotResponding:
                                    qDebug() << "Disconnect error info" << "Network communication with the VPN server has failed.";
                                    break;
                                case NEVPNConnectionErrorServerDead:
                                    qDebug() << "Disconnect error info" << "The VPN server is no longer functioning.";
                                    break;
                                case NEVPNConnectionErrorAuthenticationFailed:
                                    qDebug() << "Disconnect error info" << "The user credentials were rejected by the VPN server.";
                                    break;
                                case NEVPNConnectionErrorClientCertificateInvalid:
                                    qDebug() << "Disconnect error info" << "The client certificate is invalid.";
                                    break;
                                case NEVPNConnectionErrorClientCertificateNotYetValid:
                                    qDebug() << "Disconnect error info" << "The client certificate will not be valid until some future point in time.";
                                    break;
                                case NEVPNConnectionErrorClientCertificateExpired:
                                    qDebug() << "Disconnect error info" << "The validity period of the client certificate has passed.";
                                    break;
                                case NEVPNConnectionErrorPluginFailed:
                                    qDebug() << "Disconnect error info" << "The VPN plugin died unexpectedly.";
                                    break;
                                case NEVPNConnectionErrorConfigurationNotFound:
                                    qDebug() << "Disconnect error info" << "The VPN configuration could not be found.";
                                    break;
                                case NEVPNConnectionErrorPluginDisabled:
                                    qDebug() << "Disconnect error info" << "The VPN plugin could not be found or needed to be updated.";
                                    break;
                                case NEVPNConnectionErrorNegotiationFailed:
                                    qDebug() << "Disconnect error info" << "The VPN protocol negotiation failed.";
                                    break;
                                case NEVPNConnectionErrorServerDisconnected:
                                    qDebug() << "Disconnect error info" << "The VPN server terminated the connection.";
                                    break;
                                case NEVPNConnectionErrorServerCertificateInvalid:
                                    qDebug() << "Disconnect error info" << "The server certificate is invalid.";
                                    break;
                                case NEVPNConnectionErrorServerCertificateNotYetValid:
                                    qDebug() << "Disconnect error info" << "The server certificate will not be valid until some future point in time.";
                                    break;
                                case NEVPNConnectionErrorServerCertificateExpired:
                                    qDebug() << "Disconnect error info" << "The validity period of the server certificate has passed.";
                                    break;
                                default:
                                    qDebug() << "Disconnect error info" << "Unknown code.";
                                    break;
                            }
                        }

                        NSError *underlyingError = error.userInfo[@"NSUnderlyingError"];
                        if (underlyingError != nil) {
                            qDebug() << "Disconnect underlying error" << underlyingError.domain << underlyingError.code << underlyingError.localizedDescription;

                            if ([underlyingError.domain isEqualToString:@"NEAgentErrorDomain"]) {
                                switch (underlyingError.code) {
                                    case 1:
                                        qDebug() << "Disconnect underlying error" << "General. Use sysdiagnose.";
                                        break;
                                    case 2:
                                        qDebug() << "Disconnect underlying error" << "Plug-in unavailable. Use sysdiagnose.";
                                        break;
                                    default:
                                        qDebug() << "Disconnect underlying error" << "Unknown code. Use sysdiagnose.";
                                        break;
                                }
                            }
                        }
                    }
                }];
            } else {
                qDebug() << "Disconnect error is unavailable on iOS < 16.0";
            }
        }

        Vpn::ConnectionState nextState = iosStatusToState(session.status);
        if (session.status == NEVPNStatusConnected && isWireGuardBasedProto(m_proto)) {
            // NE «Connected» значит «процесс туннеля запущен», а не «данные ходят»:
            // на LTE без рукопожатия мы показывали Connected при нулевом трафике.
            // Подтверждаем Connected рукопожатием (rx>0 или last_handshake), но
            // ждём коротко — 3 с: не пришло, значит адрес мёртв, и клиент быстро
            // переходит к следующему.
            if (!m_handshakeConfirmed) {
                nextState = Vpn::ConnectionState::Connecting;
                if (!m_handshakeAwaiting) {
                    m_handshakeAwaiting = true;
                    m_handshakeRetries = 0;
                    m_handshakeTimer.restart();
                }
            }
        } else if (session.status == NEVPNStatusDisconnected || session.status == NEVPNStatusInvalid) {
            m_handshakeAwaiting = false;
            m_handshakeConfirmed = false;
            m_handshakeRetries = 0;
            m_handshakeTimer.invalidate();
            m_statusRequestInFlight = false;
        }
        emitConnectionStateIfChanged(nextState);
    }
}

void IosController::vpnConfigurationDidChange(void *pNotification)
{
    qDebug() << "IosController::vpnConfigurationDidChange" << pNotification;
}

bool IosController::setupWireGuard()
{
    QJsonObject config = m_rawConfig[ProtocolProps::key_proto_config_data(frkn::Proto::WireGuard)].toObject();

    {
        QString wgHost = config[config_key::hostName].toString();
        QString wgPort = config[config_key::port].toVariant().toString();
        if (!wgHost.isEmpty()) {
            m_serverAddress = (wgPort.isEmpty() ? wgHost : QString("%1:%2").arg(wgHost, wgPort)).toNSString();
        }
    }

    QJsonObject wgConfig {};
    wgConfig.insert(config_key::dns1, m_rawConfig[config_key::dns1]);
    wgConfig.insert(config_key::dns2, m_rawConfig[config_key::dns2]);

    if (config.contains(config_key::mtu)) {
        wgConfig.insert(config_key::mtu, config[config_key::mtu]);
    } else {
        wgConfig.insert(config_key::mtu, protocols::wireguard::defaultMtu);
    }

    wgConfig.insert(config_key::hostName, config[config_key::hostName]);
    wgConfig.insert(config_key::port, config[config_key::port]);
    wgConfig.insert(config_key::client_ip, config[config_key::client_ip]);

    QString clientPrivKey = config[config_key::client_priv_key].toString();
    QString clientPubKey = config[config_key::client_pub_key].toString();
    if (clientPrivKey == "$WIREGUARD_CLIENT_PRIVATE_KEY" || clientPrivKey.isEmpty()) {
        auto keys = generateWireGuardKeyPair();
        clientPrivKey = keys.first;
        clientPubKey = keys.second;
    } else if (clientPubKey.isEmpty()) {
        clientPubKey = x25519PublicKeyFromPrivate(clientPrivKey);
    }
    wgConfig.insert(config_key::client_priv_key, clientPrivKey);
    wgConfig.insert(config_key::client_pub_key, clientPubKey);

    wgConfig.insert(config_key::server_pub_key, config[config_key::server_pub_key]);
    wgConfig.insert(config_key::psk_key, config[config_key::psk_key]);
    wgConfig.insert(config_key::splitTunnelType, m_rawConfig[config_key::splitTunnelType]);

    QJsonArray splitTunnelSites = m_rawConfig[config_key::splitTunnelSites].toArray();

    for(int index = 0; index < splitTunnelSites.count(); index++) {
        splitTunnelSites[index] = splitTunnelSites[index].toString().remove(" ");
    }

    wgConfig.insert(config_key::splitTunnelSites, splitTunnelSites);

    QJsonArray splitTunnelIncludeSites = m_rawConfig[config_key::splitTunnelIncludeSites].toArray();
    for (int index = 0; index < splitTunnelIncludeSites.count(); index++) {
        splitTunnelIncludeSites[index] = splitTunnelIncludeSites[index].toString().remove(" ");
    }
    wgConfig.insert(config_key::splitTunnelIncludeSites, splitTunnelIncludeSites);

    QJsonArray splitTunnelExcludeSites = m_rawConfig[config_key::splitTunnelExcludeSites].toArray();
    for (int index = 0; index < splitTunnelExcludeSites.count(); index++) {
        splitTunnelExcludeSites[index] = splitTunnelExcludeSites[index].toString().remove(" ");
    }
    wgConfig.insert(config_key::splitTunnelExcludeSites, splitTunnelExcludeSites);

    // Local subnets that always bypass the tunnel (Settings -> Local subnets):
    // the entries are already normalized upstream, so they are forwarded as
    // they are and applied whatever the split tunneling mode says.
    wgConfig.insert(config_key::localSubnetExclusions,
                    m_rawConfig[config_key::localSubnetExclusions].toArray());

    if (config.contains(config_key::allowed_ips) && config[config_key::allowed_ips].isArray()) {
        wgConfig.insert(config_key::allowed_ips, config[config_key::allowed_ips]);
    } else {
        // IPv4-only full tunnel — our nodes provide no IPv6 (see
        // VpnConfigurationsController::createVpnConfiguration)
        QJsonArray allowed_ips { "0.0.0.0/0" };
        wgConfig.insert(config_key::allowed_ips, allowed_ips);
    }

    if (config.contains(config_key::persistent_keep_alive)) {
        wgConfig.insert(config_key::persistent_keep_alive, config[config_key::persistent_keep_alive]);
    } else {
        wgConfig.insert(config_key::persistent_keep_alive, "25");
    }

    if (config.contains(config_key::isObfuscationEnabled) && config.value(config_key::isObfuscationEnabled).toBool()) {
        wgConfig.insert(config_key::initPacketMagicHeader, config[config_key::initPacketMagicHeader]);
        wgConfig.insert(config_key::responsePacketMagicHeader, config[config_key::responsePacketMagicHeader]);
        wgConfig.insert(config_key::underloadPacketMagicHeader, config[config_key::underloadPacketMagicHeader]);
        wgConfig.insert(config_key::transportPacketMagicHeader, config[config_key::transportPacketMagicHeader]);

        wgConfig.insert(config_key::initPacketJunkSize, config[config_key::initPacketJunkSize]);
        wgConfig.insert(config_key::responsePacketJunkSize, config[config_key::responsePacketJunkSize]);
        wgConfig.insert(config_key::cookieReplyPacketJunkSize, config[config_key::cookieReplyPacketJunkSize]);
        wgConfig.insert(config_key::transportPacketJunkSize, config[config_key::transportPacketJunkSize]);

        wgConfig.insert(config_key::junkPacketCount, config[config_key::junkPacketCount]);
        wgConfig.insert(config_key::junkPacketMinSize, config[config_key::junkPacketMinSize]);
        wgConfig.insert(config_key::junkPacketMaxSize, config[config_key::junkPacketMaxSize]);
    }

    QJsonDocument wgConfigDoc(wgConfig);
    QString wgConfigDocStr(wgConfigDoc.toJson(QJsonDocument::Compact));

    qDebug() << "IosController::setupWireGuard final config:" << wgConfigDocStr;

    return startWireGuard(wgConfigDocStr);
}

bool IosController::setupXray()
{
    QJsonObject config = m_rawConfig[ProtocolProps::key_proto_config_data(frkn::Proto::Xray)].toObject();
    QString xrayConfigStr = config.value(config_key::config).toString();
    if (xrayConfigStr.isEmpty()) {
        // API/third-party form: config_data is the config object itself ({"outbounds": [...]})
        xrayConfigStr = QString(QJsonDocument(config).toJson(QJsonDocument::Compact));
    }

    // Translate Hysteria2 outbounds to the schema of the current amnezia-xray-core:
    // the backend sends the legacy form (protocol "hysteria2", settings.servers[],
    // network "udp"), which the new core rejects with "unknown transport protocol: udp"
    // (xray then fails to start at all and the tunnel passes no traffic).
    {
        QJsonDocument cfgDoc = QJsonDocument::fromJson(xrayConfigStr.toUtf8());
        if (cfgDoc.isObject()) {
            QJsonObject cfgObj = cfgDoc.object();
            QJsonArray outbounds = cfgObj.value(QStringLiteral("outbounds")).toArray();
            bool changed = false;
            for (int i = 0; i < outbounds.size(); ++i) {
                const QJsonObject translated = apiUtils::translateLegacyHysteria2Outbound(outbounds.at(i).toObject());
                if (translated != outbounds.at(i).toObject()) {
                    outbounds[i] = translated;
                    changed = true;
                }
            }
            if (changed) {
                cfgObj[QStringLiteral("outbounds")] = outbounds;
                xrayConfigStr = QString(QJsonDocument(cfgObj).toJson(QJsonDocument::Compact));
                qDebug() << "IosController::setupXray translated hysteria2 outbound to the new core schema (alpn h3)";
            }
        }
    }

    QJsonObject finalConfig;
    finalConfig.insert(config_key::dns1, m_rawConfig[config_key::dns1].toString());
    finalConfig.insert(config_key::dns2, m_rawConfig[config_key::dns2].toString());
    finalConfig.insert(config_key::splitTunnelType, m_rawConfig[config_key::splitTunnelType]);

    QJsonArray splitTunnelSites = m_rawConfig[config_key::splitTunnelSites].toArray();

    for (int index = 0; index < splitTunnelSites.count(); index++) {
        splitTunnelSites[index] = splitTunnelSites[index].toString().remove(" ");
    }

    finalConfig.insert(config_key::splitTunnelSites, splitTunnelSites);

    QJsonArray splitTunnelIncludeSites = m_rawConfig[config_key::splitTunnelIncludeSites].toArray();
    for (int index = 0; index < splitTunnelIncludeSites.count(); index++) {
        splitTunnelIncludeSites[index] = splitTunnelIncludeSites[index].toString().remove(" ");
    }
    finalConfig.insert(config_key::splitTunnelIncludeSites, splitTunnelIncludeSites);

    QJsonArray splitTunnelExcludeSites = m_rawConfig[config_key::splitTunnelExcludeSites].toArray();
    for (int index = 0; index < splitTunnelExcludeSites.count(); index++) {
        splitTunnelExcludeSites[index] = splitTunnelExcludeSites[index].toString().remove(" ");
    }
    finalConfig.insert(config_key::splitTunnelExcludeSites, splitTunnelExcludeSites);

    // Local subnets that always bypass the tunnel (Settings -> Local subnets).
    finalConfig.insert(config_key::localSubnetExclusions,
                       m_rawConfig[config_key::localSubnetExclusions].toArray());

    finalConfig.insert(config_key::config, xrayConfigStr);

    QJsonDocument finalConfigDoc(finalConfig);
    QString finalConfigStr(finalConfigDoc.toJson(QJsonDocument::Compact));

    qDebug() << "IosController::setupXray final config:" << finalConfigStr;

    return startXray(finalConfigStr);
}

bool IosController::setupSSXray()
{
    QJsonObject config = m_rawConfig[ProtocolProps::key_proto_config_data(frkn::Proto::SSXray)].toObject();
    QString ssXrayConfigStr = config.value(config_key::config).toString();
    if (ssXrayConfigStr.isEmpty()) {
        ssXrayConfigStr = QString(QJsonDocument(config).toJson(QJsonDocument::Compact));
    }

    QJsonObject finalConfig;
    finalConfig.insert(config_key::dns1, m_rawConfig[config_key::dns1].toString());
    finalConfig.insert(config_key::dns2, m_rawConfig[config_key::dns2].toString());
    finalConfig.insert(config_key::config, ssXrayConfigStr);

    QJsonDocument finalConfigDoc(finalConfig);
    QString finalConfigStr(finalConfigDoc.toJson(QJsonDocument::Compact));

    return startXray(finalConfigStr);
}

bool IosController::setupAwg()
{
    QJsonObject config = m_rawConfig[ProtocolProps::key_proto_config_data(frkn::Proto::Awg)].toObject();

    // For both regular and API configs the wg-quick/AWG INI string inside config.config is
    // the authoritative source of truth. Parse it and use its values, falling back to JSON
    // fields only when the INI does not contain a setting.
    const QString rawIniConfig = config[config_key::config].toString();
    const QMap<QString, QString> iniValues = parseWgQuickConfig(rawIniConfig);
    qDebug() << "IosController::setupAwg raw INI config present:" << !rawIniConfig.isEmpty()
             << "parsed keys:" << iniValues.keys();

    auto fillFromIni = [&](const char *jsonKey, const QString &iniKey) {
        const QString key(jsonKey);
        if (iniValues.contains(iniKey)) {
            const QString value = iniValues.value(iniKey);
            if (!value.startsWith("$")) {
                config[key] = value;
            }
        }
    };

    fillFromIni(config_key::client_priv_key, "PrivateKey");
    fillFromIni(config_key::client_ip, "Address");
    fillFromIni(config_key::mtu, "MTU");
    fillFromIni(config_key::server_pub_key, "PublicKey");
    fillFromIni(config_key::psk_key, "PresharedKey");
    fillFromIni(config_key::persistent_keep_alive, "PersistentKeepalive");
    fillFromIni(config_key::junkPacketCount, "Jc");
    fillFromIni(config_key::junkPacketMinSize, "Jmin");
    fillFromIni(config_key::junkPacketMaxSize, "Jmax");
    fillFromIni(config_key::initPacketJunkSize, "S1");
    fillFromIni(config_key::responsePacketJunkSize, "S2");
    fillFromIni(config_key::cookieReplyPacketJunkSize, "S3");
    fillFromIni(config_key::transportPacketJunkSize, "S4");
    fillFromIni(config_key::initPacketMagicHeader, "H1");
    fillFromIni(config_key::responsePacketMagicHeader, "H2");
    fillFromIni(config_key::underloadPacketMagicHeader, "H3");
    fillFromIni(config_key::transportPacketMagicHeader, "H4");
    fillFromIni(config_key::specialJunk1, "I1");
    fillFromIni(config_key::specialJunk2, "I2");
    fillFromIni(config_key::specialJunk3, "I3");
    fillFromIni(config_key::specialJunk4, "I4");
    fillFromIni(config_key::specialJunk5, "I5");
    fillFromIni(config_key::headerProtectionKey, "HeaderProtectionKey");
    fillFromIni(config_key::contentPaddingAddition, "ContentPaddingAddition");
    fillFromIni(config_key::rekeyAfterTime, "RekeyAfterTime");
    fillFromIni(config_key::rekeyTimeout, "RekeyTimeout");
    fillFromIni(config_key::rejectAfterTime, "RejectAfterTime");
    fillFromIni(config_key::keepaliveTimeout, "KeepaliveTimeout");
    fillFromIni(config_key::maxHandshakeAttempts, "MaxHandshakeAttempts");

    {
        QString awgHost = config[config_key::hostName].toString();
        QString awgPort = config[config_key::port].toVariant().toString();

        // Prefer the endpoint from the wg-quick/AWG INI; it is the authoritative source.
        const QString endpoint = iniValues.value("Endpoint");
        if (!endpoint.isEmpty()) {
            const int colonIndex = endpoint.lastIndexOf(':');
            if (colonIndex > 0 && colonIndex < endpoint.length() - 1) {
                awgHost = endpoint.left(colonIndex);
                awgPort = endpoint.mid(colonIndex + 1);
            } else {
                awgHost = endpoint;
                awgPort.clear();
            }
        }

        if (!awgHost.isEmpty()) {
            m_serverAddress = (awgPort.isEmpty() ? awgHost : QString("%1:%2").arg(awgHost, awgPort)).toNSString();
        }

        if (!awgPort.isEmpty()) {
            config[config_key::port] = awgPort.toInt();
        }
        if (!awgHost.isEmpty()) {
            config[config_key::hostName] = awgHost;
        }
    }

    QJsonObject wgConfig {};
    wgConfig.insert(config_key::dns1, m_rawConfig[config_key::dns1]);
    wgConfig.insert(config_key::dns2, m_rawConfig[config_key::dns2]);

    if (config.contains(config_key::mtu)) {
        wgConfig.insert(config_key::mtu, config[config_key::mtu]);
    } else {
        wgConfig.insert(config_key::mtu, protocols::awg::defaultMtu);
    }

    wgConfig.insert(config_key::hostName, config[config_key::hostName]);
    int awgConfigPort = config[config_key::port].toVariant().toString().toInt();
    if (awgConfigPort <= 0) {
        awgConfigPort = QString(protocols::awg::defaultPort).toInt();
    }
    wgConfig.insert(config_key::port, awgConfigPort);
    wgConfig.insert(config_key::client_ip, config[config_key::client_ip]);

    QString clientPrivKey = config[config_key::client_priv_key].toString();
    QString clientPubKey = config[config_key::client_pub_key].toString();
    if (clientPrivKey == "$WIREGUARD_CLIENT_PRIVATE_KEY" || clientPrivKey.isEmpty()) {
        auto keys = generateWireGuardKeyPair();
        clientPrivKey = keys.first;
        clientPubKey = keys.second;
    } else {
        // Always derive the public key from the private key so the pair is consistent.
        // This matters for API configs where last_config may contain a stale/placeholder public key.
        clientPubKey = x25519PublicKeyFromPrivate(clientPrivKey);
    }
    wgConfig.insert(config_key::client_priv_key, clientPrivKey);
    wgConfig.insert(config_key::client_pub_key, clientPubKey);

    wgConfig.insert(config_key::server_pub_key, config[config_key::server_pub_key]);
    wgConfig.insert(config_key::psk_key, config[config_key::psk_key]);
    wgConfig.insert(config_key::splitTunnelType, m_rawConfig[config_key::splitTunnelType]);

    QJsonArray splitTunnelSites = m_rawConfig[config_key::splitTunnelSites].toArray();

    for(int index = 0; index < splitTunnelSites.count(); index++) {
        splitTunnelSites[index] = splitTunnelSites[index].toString().remove(" ");
    }

    wgConfig.insert(config_key::splitTunnelSites, splitTunnelSites);

    QJsonArray splitTunnelIncludeSites = m_rawConfig[config_key::splitTunnelIncludeSites].toArray();
    for (int index = 0; index < splitTunnelIncludeSites.count(); index++) {
        splitTunnelIncludeSites[index] = splitTunnelIncludeSites[index].toString().remove(" ");
    }
    wgConfig.insert(config_key::splitTunnelIncludeSites, splitTunnelIncludeSites);

    QJsonArray splitTunnelExcludeSites = m_rawConfig[config_key::splitTunnelExcludeSites].toArray();
    for (int index = 0; index < splitTunnelExcludeSites.count(); index++) {
        splitTunnelExcludeSites[index] = splitTunnelExcludeSites[index].toString().remove(" ");
    }
    wgConfig.insert(config_key::splitTunnelExcludeSites, splitTunnelExcludeSites);

    // Local subnets that always bypass the tunnel (Settings -> Local subnets),
    // see IosController::setupWireGuard().
    wgConfig.insert(config_key::localSubnetExclusions,
                    m_rawConfig[config_key::localSubnetExclusions].toArray());

    // IPv4-only tunnel: without an IPv6 interface address, v6 allowed IPs
    // (::/0 in the API INI) only blackhole IPv6-preferred apps — drop them
    // (same rule as VpnConfigurationsController::createVpnConfiguration)
    const bool wgHasIpv6Address = config[config_key::client_ip].toString().contains(':');
    auto filterIpv6AllowedIps = [wgHasIpv6Address](QJsonArray ips) {
        if (!wgHasIpv6Address) {
            for (int i = ips.size() - 1; i >= 0; --i) {
                if (ips.at(i).toString().contains(':')) {
                    ips.removeAt(i);
                }
            }
        }
        if (ips.isEmpty()) {
            ips = QJsonArray { "0.0.0.0/0" };
        }
        return ips;
    };

    if (config.contains(config_key::allowed_ips) && config[config_key::allowed_ips].isArray()) {
        wgConfig.insert(config_key::allowed_ips, filterIpv6AllowedIps(config[config_key::allowed_ips].toArray()));
    } else if (iniValues.contains("AllowedIPs")) {
        QJsonArray allowed_ips;
        for (const QString &ip : iniValues.value("AllowedIPs").split(',', Qt::SkipEmptyParts)) {
            allowed_ips.append(ip.trimmed());
        }
        wgConfig.insert(config_key::allowed_ips, filterIpv6AllowedIps(allowed_ips));
    } else {
        wgConfig.insert(config_key::allowed_ips, QJsonArray { "0.0.0.0/0" });
    }

    if (config.contains(config_key::persistent_keep_alive)) {
        wgConfig.insert(config_key::persistent_keep_alive, config[config_key::persistent_keep_alive]);
    } else {
        wgConfig.insert(config_key::persistent_keep_alive, "25");
    }

    wgConfig.insert(config_key::initPacketMagicHeader, config[config_key::initPacketMagicHeader]);
    wgConfig.insert(config_key::responsePacketMagicHeader, config[config_key::responsePacketMagicHeader]);
    wgConfig.insert(config_key::underloadPacketMagicHeader, config[config_key::underloadPacketMagicHeader]);
    wgConfig.insert(config_key::transportPacketMagicHeader, config[config_key::transportPacketMagicHeader]);

    wgConfig.insert(config_key::initPacketJunkSize, config[config_key::initPacketJunkSize]);
    wgConfig.insert(config_key::responsePacketJunkSize, config[config_key::responsePacketJunkSize]);
    wgConfig.insert(config_key::cookieReplyPacketJunkSize, config[config_key::cookieReplyPacketJunkSize]);
    wgConfig.insert(config_key::transportPacketJunkSize, config[config_key::transportPacketJunkSize]);

    wgConfig.insert(config_key::junkPacketCount, config[config_key::junkPacketCount]);
    wgConfig.insert(config_key::junkPacketMinSize, config[config_key::junkPacketMinSize]);
    wgConfig.insert(config_key::junkPacketMaxSize, config[config_key::junkPacketMaxSize]);

    wgConfig.insert(config_key::specialJunk1, config[config_key::specialJunk1]);
    wgConfig.insert(config_key::specialJunk2, config[config_key::specialJunk2]);
    wgConfig.insert(config_key::specialJunk3, config[config_key::specialJunk3]);
    wgConfig.insert(config_key::specialJunk4, config[config_key::specialJunk4]);
    wgConfig.insert(config_key::specialJunk5, config[config_key::specialJunk5]);

    wgConfig.insert(config_key::randomTrailers, config[config_key::randomTrailers]);
    wgConfig.insert(config_key::disableCookies, config[config_key::disableCookies]);

    wgConfig.insert(config_key::headerProtectionKey, config[config_key::headerProtectionKey]);
    wgConfig.insert(config_key::contentPaddingAddition, config[config_key::contentPaddingAddition]);
    wgConfig.insert(config_key::rekeyAfterTime, config[config_key::rekeyAfterTime]);
    wgConfig.insert(config_key::rekeyTimeout, config[config_key::rekeyTimeout]);
    wgConfig.insert(config_key::rejectAfterTime, config[config_key::rejectAfterTime]);
    wgConfig.insert(config_key::keepaliveTimeout, config[config_key::keepaliveTimeout]);
    wgConfig.insert(config_key::maxHandshakeAttempts, config[config_key::maxHandshakeAttempts]);

    QJsonDocument wgConfigDoc(wgConfig);
    QString wgConfigDocStr(wgConfigDoc.toJson(QJsonDocument::Compact));

    qDebug() << "IosController::setupAwg final config:" << wgConfigDocStr;

    return startWireGuard(wgConfigDocStr);
}

bool IosController::startWireGuard(const QString &config)
{
    qDebug() << "IosController::startWireGuard";

    NETunnelProviderProtocol *tunnelProtocol = [[NETunnelProviderProtocol alloc] init];
    tunnelProtocol.providerBundleIdentifier = [NSString stringWithUTF8String:VPN_NE_BUNDLEID];
    tunnelProtocol.providerConfiguration = @{@"wireguard": [[NSString stringWithUTF8String:config.toStdString().c_str()] dataUsingEncoding:NSUTF8StringEncoding]};
    tunnelProtocol.serverAddress = m_serverAddress;

    m_currentTunnel.protocolConfiguration = tunnelProtocol;

    startTunnel();
}

bool IosController::startXray(const QString &config)
{
    qDebug() << "IosController::startXray";

    NETunnelProviderProtocol *tunnelProtocol = [[NETunnelProviderProtocol alloc] init];
    tunnelProtocol.providerBundleIdentifier = [NSString stringWithUTF8String:VPN_NE_BUNDLEID];
    tunnelProtocol.providerConfiguration = @{@"xray": [[NSString stringWithUTF8String:config.toStdString().c_str()] dataUsingEncoding:NSUTF8StringEncoding]};
    tunnelProtocol.serverAddress = m_serverAddress;

    m_currentTunnel.protocolConfiguration = tunnelProtocol;

    startTunnel();
}

void IosController::startTunnel()
{
    m_rxBytes = 0;
    m_txBytes = 0;

    [m_currentTunnel setEnabled:YES];

    // If the tunnel is alive it keeps running with the OLD providerConfiguration:
    // startVPNTunnelWithOptions on an active session does not restart the
    // extension — it spawns a SECOND provider instance, and then two utun
    // interfaces race for the routes (old server keeps the traffic while the
    // UI reports the new one). So a server switch on a connected tunnel must
    // stop it first and start again once Disconnected arrives.
    // NOTE: stopVPNTunnel, not stopTunnel — the latter is a no-op on a session.
    // NEVPNStatusInvalid means the manager was just created and never saved —
    // its session cannot be "active", go straight to save+start (otherwise
    // stopVPNTunnel is a no-op and no Disconnected notification ever arrives).
    if (m_currentTunnel.connection.status != NEVPNStatusDisconnected
        && m_currentTunnel.connection.status != NEVPNStatusInvalid) {
        qDebug() << "IosController::startTunnel: tunnel is active, restarting with the new config";

        // Ждём Disconnected ДВУМЯ способами: уведомлением и опросом статуса.
        // Раньше ждали только уведомление, и если туннель в этот момент уже был
        // в Disconnecting (событие пришло до регистрации наблюдателя), оно не
        // приходило вовсе — через 5 с отдавалась ошибка, и переключение на другой
        // сервер «не с первого раза». Пользователю приходилось вручную
        // Disconnect → Connect.
        __block BOOL restartStarted = NO;

        void (^startWhenStopped)(void) = ^{
            if (restartStarted) {
                return;
            }
            restartStarted = YES;
            dispatch_async(dispatch_get_main_queue(), ^{
                saveAndStartTunnel();
            });
        };

        __block id observer = [[NSNotificationCenter defaultCenter]
                addObserverForName:NEVPNStatusDidChangeNotification
                            object:m_currentTunnel.connection
                             queue:nil
                        usingBlock:^(NSNotification *note) {
            Q_UNUSED(note);
            if (restartStarted) {
                return;
            }
            const NEVPNStatus status = m_currentTunnel.connection.status;
            if (status == NEVPNStatusDisconnected || status == NEVPNStatusInvalid) {
                [[NSNotificationCenter defaultCenter] removeObserver:observer];
                startWhenStopped();
            }
        }];

        [m_currentTunnel.connection stopVPNTunnel];

        // Опрос — страховка от пропущенного уведомления. Ждём до 15 с, дальше
        // честно отдаём ошибку, а не стартуем вторым инстансом.
        dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
            const qint64 deadline = QDateTime::currentMSecsSinceEpoch() + 15000;
            while (QDateTime::currentMSecsSinceEpoch() < deadline) {
                if (restartStarted) {
                    return;
                }
                const NEVPNStatus status = m_currentTunnel.connection.status;
                if (status == NEVPNStatusDisconnected || status == NEVPNStatusInvalid) {
                    [[NSNotificationCenter defaultCenter] removeObserver:observer];
                    startWhenStopped();
                    return;
                }
                [NSThread sleepForTimeInterval:0.1];
            }
            if (!restartStarted) {
                restartStarted = YES;
                [[NSNotificationCenter defaultCenter] removeObserver:observer];
                qWarning() << "IosController::startTunnel: old tunnel did not stop in time, aborting restart";
                dispatch_async(dispatch_get_main_queue(), ^{
                    emit connectionStateChanged(Vpn::ConnectionState::Error);
                });
            }
        });
        return;
    }

    saveAndStartTunnel();
}

void IosController::saveAndStartTunnel()
{
    NSString *protocolName = @"Unknown";

    NETunnelProviderProtocol *tunnelProtocol = (NETunnelProviderProtocol *)m_currentTunnel.protocolConfiguration;
    if (tunnelProtocol.providerConfiguration[@"wireguard"] != nil) {
        protocolName = @"WireGuard";
    }

    [m_currentTunnel saveToPreferencesWithCompletionHandler:^(NSError *saveError) {
        dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{

            if (saveError) {
                qDebug().nospace() << "IosController::startTunnel" << protocolName << ": Connect " << protocolName << " Tunnel Save Error" << saveError.localizedDescription.UTF8String;
                emit connectionStateChanged(Vpn::ConnectionState::Error);
                return;
            }

            [m_currentTunnel loadFromPreferencesWithCompletionHandler:^(NSError *loadError) {
                    if (loadError) {
                        qDebug().nospace() << "IosController::startTunnel :" << m_currentTunnel.localizedDescription << protocolName << ": Connect " << protocolName << " Tunnel Load Error" << loadError.localizedDescription.UTF8String;
                        emit connectionStateChanged(Vpn::ConnectionState::Error);
                        return;
                    }

                    NSError *startError = nil;
                    qDebug() << iosStatusToState(m_currentTunnel.connection.status);

                    BOOL started = [m_currentTunnel.connection startVPNTunnelWithOptions:nil andReturnError:&startError];

                    if (!started || startError) {
                        qDebug().nospace() << "IosController::startTunnel :" << m_currentTunnel.localizedDescription << protocolName << " : Connect " << protocolName << " Tunnel Start Error"
                            << (startError ? startError.localizedDescription.UTF8String : "");
                        emit connectionStateChanged(Vpn::ConnectionState::Error);
                    } else {
                        qDebug().nospace() << "IosController::startTunnel :" << m_currentTunnel.localizedDescription << protocolName << " : Starting the tunnel succeeded";

                        // Phase 1: bring the DNS proxy up next to the tunnel so we
                        // can observe whether iOS keeps both providers alive.
                        this->startDNSProxy();
                    }
            }];
        });
    }];
}

bool IosController::isOurManager(NETunnelProviderManager* manager) {
    NETunnelProviderProtocol* tunnelProto = (NETunnelProviderProtocol*)manager.protocolConfiguration;

    if (!tunnelProto) {
        qDebug() << "Ignoring manager because the proto is invalid";
        return false;
    }

    if (!tunnelProto.providerBundleIdentifier) {
        qDebug() << "Ignoring manager because the bundle identifier is null";
        return false;
    }

    if (![tunnelProto.providerBundleIdentifier isEqualToString:[NSString stringWithUTF8String:VPN_NE_BUNDLEID]]) {
        qDebug() << "Ignoring manager because the bundle identifier doesn't match";
        return false;
    }

    qDebug() << "Found the manager with the correct bundle identifier:" << QString::fromNSString(tunnelProto.providerBundleIdentifier);

    return true;
}

void IosController::sendVpnExtensionMessage(NSDictionary* message, std::function<void(NSDictionary*)> callback)
{
    if (!m_currentTunnel) {
        qDebug() << "Cannot set an extension callback without a tunnel manager";
        if (callback) {
            callback(nil);
        }
        return;
    }

    NSError *error = nil;
    NSData *data = [NSJSONSerialization dataWithJSONObject:message options:0 error:&error];

    if (!data || error) {
        qDebug() << "Failed to serialize message to VpnExtension as JSON. Error:"
                 << [error.localizedDescription UTF8String];
        if (callback) {
            callback(nil);
        }
        return;
    }

    void (^completionHandler)(NSData *) = ^(NSData *responseData) {
        if (!responseData) {
            if (callback) callback(nil);
            return;
        }

        NSError *deserializeError = nil;
        NSDictionary *response = [NSJSONSerialization JSONObjectWithData:responseData options:0 error:&deserializeError];

        if (response && [response isKindOfClass:[NSDictionary class]]) {
            if (callback) callback(response);
            return;
        } else if (deserializeError) {
            qDebug() << "Failed to deserialize the VpnExtension response";
        }

        if (callback) callback(nil);
    };

    NETunnelProviderSession *session = (NETunnelProviderSession *)m_currentTunnel.connection;

    NSError *sendError = nil;

    if ([session respondsToSelector:@selector(sendProviderMessage:returnError:responseHandler:)]) {
        [session sendProviderMessage:data returnError:&sendError responseHandler:completionHandler];
    } else {
        qDebug() << "Method sendProviderMessage:responseHandler:error: does not exist";
        if (callback) {
            callback(nil);
        }
        return;
    }

    if (sendError) {
        qDebug() << "Failed to send message to VpnExtension. Error:"
                 << [sendError.localizedDescription UTF8String];
        if (callback) {
            callback(nil);
        }
    }

}

bool IosController::shareText(const QStringList& filesToSend) {
    NSMutableArray *sharingItems = [NSMutableArray new];

    for (int i = 0; i < filesToSend.size(); i++) {
        // Accept both a plain path and a file:// URL: initFileURLWithPath: on a
        // URL string yields a wrong path, and a nil item then crashes the share
        // sheet on addObject:.
        NSString *item = filesToSend[i].toNSString();
        NSURL *fileUrl = nil;
        if ([item hasPrefix:@"file://"]) {
            NSString *path = [NSURL URLWithString:item].path;
            if (path.length > 0) {
                fileUrl = [NSURL fileURLWithPath:path];
            }
        } else if (item.length > 0) {
            fileUrl = [NSURL fileURLWithPath:item];
        }
        if (fileUrl) {
            [sharingItems addObject:fileUrl];
        }
    }
    if (sharingItems.count == 0) {
        return false;
    }
#if !MACOS_NE
    UIViewController *qtController = getViewController();
    // Presenting on top of an already presented controller raises an ObjC
    // exception that terminates the app.
    if (!qtController || qtController.presentedViewController) return false;

    UIActivityViewController *activityController = [[UIActivityViewController alloc] initWithActivityItems:sharingItems applicationActivities:nil];
#endif
    __block bool isAccepted = false;
#if !MACOS_NE
    [activityController setCompletionWithItemsHandler:^(NSString *activityType, BOOL completed, NSArray *returnedItems, NSError *activityError) {
        isAccepted = completed;
        emit finished();
    }];

    [qtController presentViewController:activityController animated:YES completion:nil];
    UIPopoverPresentationController *popController = activityController.popoverPresentationController;
    if (popController) {
        popController.sourceView = qtController.view;
        popController.sourceRect = CGRectMake(100, 100, 100, 100);
    }

#endif
    QEventLoop wait;
    QObject::connect(this, &IosController::finished, &wait, &QEventLoop::quit);
    wait.exec();

    return isAccepted;
}

QString IosController::openFile() {
#if !MACOS_NE
    UIDocumentPickerViewController *documentPicker = [[UIDocumentPickerViewController alloc] initWithDocumentTypes:@[@"public.item"] inMode:UIDocumentPickerModeOpen];

    DocumentPickerDelegate *documentPickerDelegate = [[DocumentPickerDelegate alloc] init];
    documentPicker.delegate = documentPickerDelegate;

    UIViewController *qtController = getViewController();
    if (!qtController) return;

    [qtController presentViewController:documentPicker animated:YES completion:nil];

#endif
    __block QString filePath;
#if !MACOS_NE
    documentPickerDelegate.documentPickerClosedCallback = ^(NSString *path) {
        if (path) {
            filePath = QString::fromUtf8(path.UTF8String);
        } else {
            filePath = QString();
        }
        emit finished();
    };
#endif
    QEventLoop wait;
    QObject::connect(this, &IosController::finished, &wait, &QEventLoop::quit);
    wait.exec();

    return filePath;
}

void IosController::purchaseProduct(const QString &productId,
                                   std::function<void(bool success,
                                                      const QString &transactionId,
                                                      const QString &purchasedProductId,
                                                      const QString &originalTransactionId,
                                                      const QString &errorString)> &&callback)
{
    qInfo().noquote() << "[IAP][IosController] purchaseProduct called" << productId;
    if (@available(iOS 15.0, macOS 12.0, *)) {
        StoreKitController *controller = [StoreKitController sharedInstance];
        __block auto cb = std::move(callback);
        [controller purchaseProduct:productId.toNSString() completion:^(BOOL s,
                                                                        NSString * _Nullable transactionId,
                                                                        NSString * _Nullable prodId,
                                                                        NSString * _Nullable originalTxId,
                                                                        NSError * _Nullable error) {
            const QString txId = QString::fromUtf8((transactionId ?: @"").UTF8String);
            const QString pId  = QString::fromUtf8((prodId        ?: @"").UTF8String);
            const QString origTxId = QString::fromUtf8((originalTxId ?: @"").UTF8String);
            const QString err  = QString::fromUtf8((error.localizedDescription ?: @"").UTF8String);

            qInfo().noquote() << "[IAP][IosController] purchase completion" << "success=" << s
                              << "transactionId=" << txId << "originalTransactionId=" << origTxId
                              << "productId=" << pId << "error=" << err;

            if (cb) {
                cb(s, txId, pId, origTxId, err);
            }
        }];
    } else {
        if (callback) {
            callback(false, QString(), QString(), QString(), "StoreKit 2 requires iOS 15.0 or later");
        }
    }
}

void IosController::restorePurchases(std::function<void(bool success,
                                                       const QList<QVariantMap> &transactions,
                                                       const QString &errorString)> &&callback)
{
    if (@available(iOS 15.0, macOS 12.0, *)) {
        StoreKitController *controller = [StoreKitController sharedInstance];
        __block auto cb = std::move(callback);
        [controller restorePurchasesWithCompletion:^(BOOL s,
                                                     NSArray<NSDictionary *> * _Nullable restoredTransactions,
                                                     NSError * _Nullable error) {
            QString err;
            if (error) {
                err = QString::fromUtf8(error.localizedDescription.UTF8String);
            }
            QList<QVariantMap> transactions;
            for (NSDictionary *dict in restoredTransactions ?: @[]) {
                QVariantMap transaction;
                NSString *transactionId = dict[@"transactionId"];
                NSString *productId = dict[@"productId"];
                NSString *originalTransactionId = dict[@"originalTransactionId"];

                if (transactionId) {
                    transaction.insert(QStringLiteral("transactionId"), QString::fromUtf8(transactionId.UTF8String));
                }
                if (productId) {
                    transaction.insert(QStringLiteral("productId"), QString::fromUtf8(productId.UTF8String));
                }
                if (originalTransactionId) {
                    transaction.insert(QStringLiteral("originalTransactionId"),
                                       QString::fromUtf8(originalTransactionId.UTF8String));
                }
                transactions.push_back(transaction);
            }
            if (cb) {
                cb(s, transactions, err);
            }
        }];
    } else {
        if (callback) {
            callback(false, QList<QVariantMap>(), "StoreKit 2 requires iOS 15.0 or later");
        }
    }
}

void IosController::fetchProducts(const QStringList &productIds,
                                  std::function<void(const QList<QVariantMap> &products,
                                                     const QStringList &invalidIds,
                                                     const QString &errorString)> &&callback)
{
    if (@available(iOS 15.0, macOS 12.0, *)) {
        StoreKitController *controller = [StoreKitController sharedInstance];
        NSMutableSet<NSString *> *ids = [NSMutableSet setWithCapacity:productIds.size()];
        for (const auto &pid : productIds) {
            [ids addObject:pid.toNSString()];
        }
        __block auto cb = std::move(callback);

        [controller fetchProductsWithIdentifiers:ids
                                      completion:^(NSArray<NSDictionary *> * _Nonnull products,
                                                   NSArray<NSString *> * _Nonnull invalidIdentifiers,
                                                   NSError * _Nullable error) {
            QList<QVariantMap> outProducts;
            for (NSDictionary *p in products) {
                QVariantMap m;
                m["productId"] = QString::fromUtf8([p[@"productId"] UTF8String]);
                m["title"] = QString::fromUtf8([p[@"title"] UTF8String]);
                m["description"] = QString::fromUtf8([p[@"description"] UTF8String]);
                m["price"] = QString::fromUtf8([p[@"price"] UTF8String]);
                m["currencyCode"] = QString::fromUtf8([p[@"currencyCode"] UTF8String]);
                outProducts.push_back(m);
            }

            QStringList invalid;
            for (NSString *inv in invalidIdentifiers) {
                invalid.push_back(QString::fromUtf8(inv.UTF8String));
            }

            QString err;
            if (error) {
                err = QString::fromUtf8(error.localizedDescription.UTF8String);
            }

            if (cb) {
                cb(outProducts, invalid, err);
            }
        }];
    } else {
        if (callback) {
            callback(QList<QVariantMap>(), QStringList(), "StoreKit 2 requires iOS 15.0 or later");
        }
    }
}

void IosController::requestInetAccess() {
    NSURL *url = [NSURL URLWithString:@"http://captive.apple.com/generate_204"];
    if (!url) {
        qDebug() << "IosController::requestInetAccess URL error";
        return;
    }

    NSURLSession *session = [NSURLSession sharedSession];
    NSURLSessionDataTask *task = [session dataTaskWithURL:url completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
        if (error) {
            qDebug() << "IosController::requestInetAccess error:" << error.localizedDescription;
        } else {
            NSHTTPURLResponse *httpResponse = (NSHTTPURLResponse *)response;
            QString responseBody = QString::fromUtf8((const char*)data.bytes, data.length);
        }
    }];
    [task resume];
}

bool IosController::isTestFlight() {
    NSURL *receiptURL = [[NSBundle mainBundle] appStoreReceiptURL];
    return receiptURL && [[receiptURL lastPathComponent] isEqualToString:@"sandboxReceipt"];
}

#ifndef APIDEFS_H
#define APIDEFS_H

#include <QMutex>
#include <QMutexLocker>
#include <QString>
#include <QStringList>

namespace apiDefs
{
    enum ConfigType {
        AmneziaFreeV2 = 0,
        AmneziaFreeV3,
        AmneziaPremiumV1,
        AmneziaPremiumV2,
        SelfHosted,
        ExternalPremium
    };

    enum ConfigSource {
        Telegram = 1,
        AmneziaGateway
    };

    namespace key
    {
        constexpr QLatin1String configVersion("config_version");
        constexpr QLatin1String apiEndpoint("api_endpoint");
        constexpr QLatin1String apiKey("api_key");
        constexpr QLatin1String description("description");
        constexpr QLatin1String name("name");
        constexpr QLatin1String protocol("protocol");

        constexpr QLatin1String apiConfig("api_config");
        constexpr QLatin1String stackType("stack_type");
        constexpr QLatin1String serviceType("service_type");
        constexpr QLatin1String cliVersion("cli_version");
        constexpr QLatin1String supportedProtocols("supported_protocols");

        constexpr QLatin1String vpnKey("vpn_key");
        constexpr QLatin1String config("config");
        constexpr QLatin1String configs("configs");

        constexpr QLatin1String installationUuid("installation_uuid");
        constexpr QLatin1String workerLastUpdated("worker_last_updated");
        constexpr QLatin1String lastDownloaded("last_downloaded");
        constexpr QLatin1String sourceType("source_type");

        constexpr QLatin1String serverCountryCode("server_country_code");
        constexpr QLatin1String serverCountryName("server_country_name");

        constexpr QLatin1String osVersion("os_version");
        constexpr QLatin1String appLanguage("app_language");

        constexpr QLatin1String availableCountries("available_countries");
        constexpr QLatin1String activeDeviceCount("active_device_count");
        constexpr QLatin1String maxDeviceCount("max_device_count");
        constexpr QLatin1String subscriptionEndDate("subscription_end_date");
        constexpr QLatin1String issuedConfigs("issued_configs");
        constexpr QLatin1String subscriptionDescription("subscription_description");

        constexpr QLatin1String supportInfo("support_info");
        constexpr QLatin1String email("email");
        constexpr QLatin1String billingEmail("billing_email");
        constexpr QLatin1String website("website");
        constexpr QLatin1String websiteName("website_name");
        constexpr QLatin1String telegram("telegram");

        constexpr QLatin1String id("id");
        constexpr QLatin1String orderId("order_id");
        constexpr QLatin1String migrationCode("migration_code");

        constexpr QLatin1String transactionId("transaction_id");
        constexpr QLatin1String isTestPurchase("is_test_purchase");

        constexpr QLatin1String userCountryCode("user_country_code");

        constexpr QLatin1String serviceInfo("service_info");
        constexpr QLatin1String isAdVisible("is_ad_visible");
        constexpr QLatin1String adHeader("ad_header");
        constexpr QLatin1String adDescription("ad_description");
        constexpr QLatin1String adEndpoint("ad_endpoint");
    }

    const int requestTimeoutMsecs = 45 * 1000;
    const int proxyHealthTimeoutMsecs = 8 * 1000;

    /// Emergency endpoints from `frkn://e/` links, most recent first.
    ///
    /// They are prepended to the chain because that is the whole point of the
    /// link: the declared mirrors below do not answer for this user, and every
    /// dead host costs a full per-host timeout. The list is process-wide and is
    /// refreshed from settings on start and on every import.
    inline QMutex &emergencyMutex()
    {
        static QMutex mutex;
        return mutex;
    }

    inline QStringList &emergencyEndpointsSlot()
    {
        static QStringList slot;
        return slot;
    }

    inline void setEmergencyEndpoints(const QStringList &endpoints)
    {
        QMutexLocker lock(&emergencyMutex());
        emergencyEndpointsSlot() = endpoints;
    }

    inline QStringList emergencyEndpoints()
    {
        QMutexLocker lock(&emergencyMutex());
        return emergencyEndpointsSlot();
    }

    /// Entry points to the api backend, in the order they must be tried.
    ///
    /// Every request walks this list: the first host that answers wins, and the
    /// next one is used only when the previous timed out or was unreachable.
    /// Order matters — emergency endpoints go first (see above), then the
    /// declared mirrors from the most preferred to the last resort, and
    /// `api.frkn.org` stays at the end so the canonical name is only used when
    /// nothing else responds.
    /// The declared mirrors only, without emergency entries: a successful call
    /// through one of these means the block is over for this device.
    inline QStringList declaredEndpoints()
    {
        return {
            QStringLiteral("https://api.frkn.app/"),
            QStringLiteral("https://api.fuckrkn1.org/"),
            QStringLiteral("https://api.fuckrkn1.xyz/"),
            QStringLiteral("https://api.frkn.org/"),
        };
    }

    inline QStringList gatewayEndpoints()
    {
        QStringList chain = emergencyEndpoints();
        const QStringList declared = {
            QStringLiteral("https://api.frkn.app/"),
            QStringLiteral("https://api.fuckrkn1.org/"),
            QStringLiteral("https://api.fuckrkn1.xyz/"),
            QStringLiteral("https://api.frkn.org/"),
        };
        for (const QString &endpoint : declared) {
            if (!chain.contains(endpoint)) {
                chain.append(endpoint);
            }
        }
        return chain;
    }

    /// Short-code resolver hosts, in the order they must be tried.
    ///
    /// Same reason the api has a mirror chain: the `frkn.org` zone can go dark
    /// for a whole country, and this resolve used to be a single hardcoded
    /// `https://s.frkn.org/` call, so a blocked zone came back to the user as
    /// "this code is not supported".
    ///
    /// `s.frkn.app` is the mirror of the same mrkting route with its own
    /// certificate. The two `api.fuckrkn1.*` names carry the same `/s/` route
    /// (nginx snippet `api-app-locations.conf`), which is what gives the
    /// resolver a leg outside the frkn zones without a second DNS record: the
    /// client already trusts those hosts, so a country-wide frkn block does not
    /// take the short-code import with it.
    inline QStringList shortCodeEndpoints()
    {
        return {
            QStringLiteral("https://s.frkn.app/"),
            QStringLiteral("https://api.fuckrkn1.org/"),
            QStringLiteral("https://api.fuckrkn1.xyz/"),
            QStringLiteral("https://s.frkn.org/"),
        };
    }

    /// Per-host budget for the short-code resolve. Short on purpose: a dead
    /// mirror has to hand over to the next one while the user still waits, not
    /// hang for the whole 45 s api timeout and then show nothing.
    const int shortCodeTimeoutMsecs = 10 * 1000;

    /// Per-host budget while walking `gatewayEndpoints()`.
    ///
    /// The caller's budget describes a whole request, but the chain is walked one
    /// host at a time and a blocked host is not a slow host: it swallows the SYN
    /// until the timer fires. At the 45 s request budget a blocked preferred
    /// mirror cost 45 s on EVERY request (each call site builds its own
    /// GatewayController, so the switch was never remembered), and one peer
    /// connect makes several requests — measured: 44.9 s on the blocked host,
    /// 0.3 s on the next one. 10 s still covers a bad mobile round trip.
    const int apiHostTimeoutMsecs = 10 * 1000;

    /// The mirror that answered last in THIS process.
    ///
    /// Process-scoped on purpose: persisting it would pin a user to a host that
    /// may be the blocked one tomorrow, and the declared order must stay the
    /// source of truth after a restart. It is only a head start for the next
    /// request.
    inline QMutex &lastGoodEndpointMutex()
    {
        static QMutex mutex;
        return mutex;
    }

    inline QString &lastGoodEndpointSlot()
    {
        static QString slot;
        return slot;
    }

    inline QString lastGoodEndpoint()
    {
        QMutexLocker lock(&lastGoodEndpointMutex());
        return lastGoodEndpointSlot();
    }

    inline void rememberGoodEndpoint(const QString &endpoint)
    {
        if (endpoint.isEmpty()) {
            return;
        }
        QMutexLocker lock(&lastGoodEndpointMutex());
        lastGoodEndpointSlot() = endpoint;
    }

    /// Base URL for callers that build their own request instead of going through
    /// GatewayController: the preferred mirror, without a trailing slash.
    ///
    /// Every hardcoded `https://api.frkn.org/...` in the client now builds on this,
    /// so a mirror change is a one-line edit here and no call site silently keeps
    /// talking to the last host of the chain.
    inline QString apiBase()
    {
        QString base = gatewayEndpoints().value(0);
        if (base.endsWith(QLatin1Char('/'))) {
            base.chop(1);
        }
        return base;
    }
}

#endif // APIDEFS_H

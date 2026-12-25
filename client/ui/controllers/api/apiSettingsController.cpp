#include "core/api/apiServiceTypes.h"
#include "apiSettingsController.h"

#include "core/api/apiUtils.h"
#include "core/controllers/gatewayController.h"
#include "core/api/apiDefs.h"
#include "platforms/ios/ios_controller.h"
#include "version.h"

namespace
{
    namespace configKey
    {
        constexpr char userCountryCode[] = "user_country_code";
        constexpr char serverCountryCode[] = "server_country_code";
        constexpr char serviceType[] = "service_type";
        constexpr char serviceInfo[] = "service_info";

        constexpr char apiConfig[] = "api_config";
        constexpr char authData[] = "auth_data";
    }

    const int requestTimeoutMsecs = 12 * 1000; // 12 secs
}

ApiSettingsController::ApiSettingsController(const QSharedPointer<ServersModel> &serversModel,
                                             const QSharedPointer<ApiAccountInfoModel> &apiAccountInfoModel,
                                             const QSharedPointer<ApiCountryModel> &apiCountryModel,
                                             const QSharedPointer<ApiDevicesModel> &apiDevicesModel,
                                             const std::shared_ptr<Settings> &settings, QObject *parent)
    : QObject(parent),
      m_serversModel(serversModel),
      m_apiAccountInfoModel(apiAccountInfoModel),
      m_apiCountryModel(apiCountryModel),
      m_apiDevicesModel(apiDevicesModel),
      m_settings(settings)
{
}

ApiSettingsController::~ApiSettingsController()
{
}

bool ApiSettingsController::getAccountInfo(bool reload, bool forceRefresh)
{
    Q_UNUSED(reload);
    Q_UNUSED(forceRefresh);
    // v2-only client: the subscription account info used to come from the v1
    // /v1/account_info endpoint — for a card row that endpoint answers 400
    // `auth_data.id is required` (or nothing) and the call was pure noise.
    // What the server card shows is derived locally from the row.
    const int processedIndex = m_serversModel->getProcessedServerIndex();
    const QJsonObject serverConfig = m_serversModel->getServerConfig(processedIndex);
    const QJsonObject apiConfig = serverConfig.value(configKey::apiConfig).toObject();

    QJsonObject localAccountInfo;
    localAccountInfo[apiDefs::key::availableCountries] = apiConfig.value(apiDefs::key::availableCountries).toArray();
    localAccountInfo[apiDefs::key::supportedProtocols] = apiConfig.value(apiDefs::key::supportedProtocols).toArray();

    const QString serviceType = apiConfig.value(configKey::serviceType).toString();
    if (apiServiceTypes::isFree(serviceType)) {
        localAccountInfo[apiDefs::key::subscriptionDescription] = "FRKN Free subscription";
    } else if (apiServiceTypes::isPremium(serviceType)) {
        localAccountInfo[apiDefs::key::subscriptionDescription] = "FRKN subscription";
    } else if (serviceType == "external-premium") {
        localAccountInfo[apiDefs::key::subscriptionDescription] = "External Premium subscription";
    } else {
        localAccountInfo[apiDefs::key::subscriptionDescription] = serviceType;
    }

    m_apiAccountInfoModel->updateModel(localAccountInfo, serverConfig);
    updateApiCountryModel();
    return true;
}

void ApiSettingsController::updateApiCountryModel()
{
    m_apiCountryModel->updateModel(m_apiAccountInfoModel->getAvailableCountries(), "");
    m_apiCountryModel->updateIssuedConfigsInfo(m_apiAccountInfoModel->getIssuedConfigsInfo());
}

void ApiSettingsController::updateApiDevicesModel()
{
    m_apiDevicesModel->updateModel(m_apiAccountInfoModel->getIssuedConfigsInfo());
}

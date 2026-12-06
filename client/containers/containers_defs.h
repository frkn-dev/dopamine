#ifndef CONTAINERS_DEFS_H
#define CONTAINERS_DEFS_H

#include <QObject>
#include <QQmlEngine>

#include "../protocols/protocols_defs.h"

using namespace frkn;

namespace frkn
{

    namespace ContainerEnumNS
    {
        Q_NAMESPACE
        enum DockerContainer {
            None = 0,
            Awg,
            Awg2,
            WireGuard,
            Xray,
            SSXray,

            // non-vpn
            TorWebSite,
            Dns,
            Sftp,
            Socks5Proxy
        };
        Q_ENUM_NS(DockerContainer)
    } // namespace ContainerEnumNS

    using namespace ContainerEnumNS;
    using namespace ProtocolEnumNS;

    class ContainerProps : public QObject
    {
        Q_OBJECT

    public:
        Q_INVOKABLE static frkn::DockerContainer containerFromString(const QString &container);
        Q_INVOKABLE static QString containerToString(frkn::DockerContainer container);
        Q_INVOKABLE static QString containerTypeToString(frkn::DockerContainer c);
        Q_INVOKABLE static QString containerTypeToProtocolString(frkn::DockerContainer c);

        Q_INVOKABLE static QList<frkn::DockerContainer> allContainers();

        Q_INVOKABLE static QMap<frkn::DockerContainer, QString> containerHumanNames();
        Q_INVOKABLE static QMap<frkn::DockerContainer, QString> containerDescriptions();
        Q_INVOKABLE static QMap<frkn::DockerContainer, QString> containerDetailedDescriptions();

        // these protocols will be displayed in container settings
        Q_INVOKABLE static QVector<frkn::Proto> protocolsForContainer(frkn::DockerContainer container);

        Q_INVOKABLE static frkn::ServiceType containerService(frkn::DockerContainer c);

        // binding between Docker container and main protocol of given container
        // it may be changed fot future containers :)
        Q_INVOKABLE static frkn::Proto defaultProtocol(frkn::DockerContainer c);

        Q_INVOKABLE static bool isSupportedByCurrentPlatform(frkn::DockerContainer c);
        Q_INVOKABLE static QStringList fixedPortsForContainer(frkn::DockerContainer c);

        static bool isEasySetupContainer(frkn::DockerContainer container);
        static QString easySetupHeader(frkn::DockerContainer container);
        static QString easySetupDescription(frkn::DockerContainer container);
        static int easySetupOrder(frkn::DockerContainer container);

        static bool isShareable(frkn::DockerContainer container);

        static bool isAwgContainer(frkn::DockerContainer container);


        static QJsonObject getProtocolConfigFromContainer(const frkn::Proto protocol, const QJsonObject &containerConfig);

        static int installPageOrder(frkn::DockerContainer container);
    };

    static void declareQmlContainerEnum()
    {
        qmlRegisterUncreatableMetaObject(ContainerEnumNS::staticMetaObject, "ContainerEnum", 1, 0, "ContainerEnum",
                                         "Error: only enums");
    }

} // namespace frkn

QDebug operator<<(QDebug debug, const frkn::DockerContainer &c);

#endif // CONTAINERS_DEFS_H

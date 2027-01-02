#include "dopamine_application.h"

#include <QClipboard>
#include <QMutex>
#include <QMutexLocker>
#include <QThread>
#include <QFontDatabase>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMimeData>
#include <QQuickItem>
#include <QQuickStyle>
#include <QResource>
#include <QStandardPaths>
#include <QTextDocument>
#include <QTimer>
#include <QTranslator>
#include <QEvent>
#include <QDir>
#include <QSettings>
#include <QFileOpenEvent>

#include "logger.h"
#include "ui/controllers/pageController.h"
#include "ui/models/installedAppsModel.h"
#include "version.h"

#include "platforms/ios/QRCodeReaderBase.h"

#include "protocols/qml_register_protocols.h"
#include <QtQuick/QQuickWindow>  // for QQuickWindow
#include <QWindow>              // for qobject_cast<QWindow*>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifdef interface
#undef interface
#endif
#endif

bool DopamineApplication::m_forceQuit = false;

DopamineApplication::DopamineApplication(int &argc, char *argv[]) : AMNEZIA_BASE_CLASS(argc, argv),
      m_optAutostart({QStringLiteral("a"), QStringLiteral("autostart")}, QStringLiteral("System autostart")),
      m_optCleanup  ({QStringLiteral("c"), QStringLiteral("cleanup")}, QStringLiteral("Cleanup logs")),
      m_optConnect  ({QStringLiteral("connect")}, QStringLiteral("Connect to server by index on startup"), QStringLiteral("index")),
      m_optImport   ({QStringLiteral("import")}, QStringLiteral("Import configuration from data string"), QStringLiteral("data"))
{
    setDesktopFileName(QStringLiteral(APPLICATION_NAME));
    setQuitOnLastWindowClosed(false);

#ifdef Q_OS_WIN
    PROCESS_POWER_THROTTLING_STATE powerState{};
    powerState.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    powerState.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
#ifdef PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
    powerState.ControlMask |= PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
#endif
    powerState.StateMask = 0;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &powerState, sizeof(powerState));
#endif

    // Fix config file permissions
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    {
        QSettings s(ORGANIZATION_NAME, APPLICATION_NAME);
        s.setValue("permFixed", true);
    }

    QString configLoc1 = QStandardPaths::standardLocations(QStandardPaths::ConfigLocation).first() + "/" + ORGANIZATION_NAME + "/"
            + APPLICATION_NAME + ".conf";
    QFile::setPermissions(configLoc1, QFileDevice::ReadOwner | QFileDevice::WriteOwner);

    QString configLoc2 = QStandardPaths::standardLocations(QStandardPaths::ConfigLocation).first() + "/" + ORGANIZATION_NAME + "/"
            + APPLICATION_NAME + "/" + APPLICATION_NAME + ".conf";
    QFile::setPermissions(configLoc2, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif

    m_settings = std::shared_ptr<Settings>(new Settings);
    m_nam = new QNetworkAccessManager(this);
}

DopamineApplication::~DopamineApplication()
{
#ifdef AMNEZIA_DESKTOP
    if (m_vpnConnection && m_vpnConnectionThread.isRunning()) {
        QMetaObject::invokeMethod(m_vpnConnection.get(), "disconnectSlots", Qt::BlockingQueuedConnection);
        
        QMetaObject::invokeMethod(m_vpnConnection.get(), "disconnectFromVpn", Qt::BlockingQueuedConnection);
    }
#endif

    m_vpnConnectionThread.requestInterruption();
    m_vpnConnectionThread.quit();

    if (!m_vpnConnectionThread.wait(3000)) {
        m_vpnConnectionThread.terminate();
        m_vpnConnectionThread.wait(500);
    }

    if (m_engine) {
        delete m_engine;
    }
}

#ifdef Q_OS_ANDROID
namespace {
    static void clearQtCaches()
    {
        const QString cacheRoot = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        if (!cacheRoot.isEmpty()) {
            QDir(cacheRoot + "/QtShaderCache").removeRecursively();
            QDir(cacheRoot + "/qmlcache").removeRecursively();
        }
    }
}
#endif

void DopamineApplication::init()
{
    m_engine = new QQmlApplicationEngine;

    const QUrl url(QStringLiteral("qrc:/ui/qml/main2.qml"));
    QObject::connect(
        m_engine, &QQmlApplicationEngine::objectCreated, this,
        [this, url](QObject *obj, const QUrl &objUrl) {
            if (!obj && url == objUrl) {
                QCoreApplication::exit(-1);
                return;
            }
            // install filter on main window
            if (auto win = qobject_cast<QQuickWindow*>(obj)) {
                win->installEventFilter(this);
                win->show();
            }
        },
        Qt::QueuedConnection);

    m_engine->rootContext()->setContextProperty("Debug", &Logger::Instance());

#ifdef MACOS_NE
    m_engine->rootContext()->setContextProperty("IsMacOsNeBuild", true);
#else
    m_engine->rootContext()->setContextProperty("IsMacOsNeBuild", false);
#endif

    m_vpnConnection.reset(new VpnConnection(m_settings));
    m_vpnConnection->moveToThread(&m_vpnConnectionThread);
    m_vpnConnectionThread.start();

    m_coreController.reset(new CoreController(m_vpnConnection, m_settings, m_engine));

    m_engine->addImportPath("qrc:/ui/qml/Modules/");

    if (m_parser.isSet(m_optImport)) {
        const QString data = m_parser.value(m_optImport);
        if (!data.isEmpty()) {
            if (m_coreController) {
                m_coreController->importConfigFromData(data);
            }
        }
    } else {
        // Handle URL passed as positional argument (e.g. frkn://... from OS)
        const QStringList posArgs = m_parser.positionalArguments();
        for (const QString &arg : posArgs) {
            if (arg.startsWith("frkn://") || arg.startsWith("https://") || arg.startsWith("http://")) {
                if (m_coreController) {
                    m_coreController->importConfigFromData(arg);
                }
                break;
            }
        }
    }

    m_engine->load(url);

    m_coreController->setQmlRoot();

    bool enabled = m_settings->isSaveLogs();
#ifndef Q_OS_ANDROID
    if (enabled) {
        if (!Logger::init(false)) {
            qWarning() << "Initialization of debug subsystem failed";
        }
    }
#endif
    Logger::setServiceLogsEnabled(enabled);

#ifdef Q_OS_WIN //TODO
    if (m_parser.isSet(m_optAutostart))
        m_coreController->pageController()->showOnStartup();
    else
        emit m_coreController->pageController()->raiseMainWindow();
#else
    m_coreController->pageController()->showOnStartup();
#endif

// Android TextArea clipboard workaround
// Text from TextArea always has "text/html" mime-type:
// /qt/6.6.1/Src/qtdeclarative/src/quick/items/qquicktextcontrol.cpp:1865
// Next, html is created for this mime-type:
// /qt/6.6.1/Src/qtdeclarative/src/quick/items/qquicktextcontrol.cpp:1885
// And this html goes to the Androids clipboard, i.e. text from TextArea is always copied as richText:
// /qt/6.6.1/Src/qtbase/src/plugins/platforms/android/androidjniclipboard.cpp:46
// So we catch all the copies to the clipboard and clear them from "text/html"
#ifdef Q_OS_ANDROID
    connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, []() {
        auto clipboard = QGuiApplication::clipboard();
        if (clipboard->mimeData()->hasHtml()) {
            clipboard->setText(clipboard->text());
        }
    });
#endif

    if (m_parser.isSet(m_optConnect)) {
        bool ok = false;
        int idx = m_parser.value(m_optConnect).toInt(&ok);
        if (ok) {
            QTimer::singleShot(0, this, [this, idx]() {
                if (m_coreController) {
                    m_coreController->openConnectionByIndex(idx);
                }
            });
        }
    }
}

void DopamineApplication::registerTypes()
{
    qRegisterMetaType<ServerCredentials>("ServerCredentials");

    qRegisterMetaType<DockerContainer>("DockerContainer");
    qRegisterMetaType<TransportProto>("TransportProto");
    qRegisterMetaType<Proto>("Proto");
    qRegisterMetaType<ServiceType>("ServiceType");

    declareQmlProtocolEnum();
    declareQmlContainerEnum();

    qmlRegisterType<QRCodeReader>("QRCodeReader", 1, 0, "QRCodeReader");

    m_containerProps.reset(new ContainerProps());
    qmlRegisterSingletonInstance("ContainerProps", 1, 0, "ContainerProps", m_containerProps.get());

    m_protocolProps.reset(new ProtocolProps());
    qmlRegisterSingletonInstance("ProtocolProps", 1, 0, "ProtocolProps", m_protocolProps.get());

    qmlRegisterSingletonType(QUrl("qrc:/ui/qml/Filters/ContainersModelFilters.qml"), "ContainersModelFilters", 1, 0,
                             "ContainersModelFilters");

    qmlRegisterType<InstalledAppsModel>("InstalledAppsModel", 1, 0, "InstalledAppsModel");

    Vpn::declareQmlVpnConnectionStateEnum();
    PageLoader::declareQmlPageEnum();
    frkn::error_code_ns::declareQmlErrorCode();
}

void DopamineApplication::loadFonts()
{
    QQuickStyle::setStyle("Basic");

    QFontDatabase::addApplicationFont(":/fonts/IBMPlexMono-Regular.ttf");
    QFontDatabase::addApplicationFont(":/fonts/IBMPlexMono-Medium.ttf");
    QFontDatabase::addApplicationFont(":/fonts/IBMPlexMono-SemiBold.ttf");
    QFontDatabase::addApplicationFont(":/fonts/IBMPlexMono-Bold.ttf");
}

bool DopamineApplication::parseCommands()
{
    m_parser.setApplicationDescription(APPLICATION_NAME);
    m_parser.addHelpOption();
    m_parser.addVersionOption();

    m_parser.addOption(m_optAutostart);
    m_parser.addOption(m_optCleanup);
    m_parser.addOption(m_optConnect);
    m_parser.addOption(m_optImport);
    
    m_parser.process(*this);

    if (m_parser.isSet(m_optCleanup)) {
        Logger::cleanUp();
        QTimer::singleShot(100, this, [this] { quit(); });
        exec();
        return false;
    }
    return true;
}

#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && !defined(MACOS_NE)
void DopamineApplication::startLocalServer() {
    const QString serverName("DopamineVPNInstance");
    QLocalServer::removeServer(serverName);

    QLocalServer *server = new QLocalServer(this);
    server->listen(serverName);

    QObject::connect(server, &QLocalServer::newConnection, this, [server, this]() {
        if (!server)
            return;
        QLocalSocket *clientConnection = server->nextPendingConnection();
        if (!clientConnection)
            return;

        connect(clientConnection, &QLocalSocket::readyRead, this, [clientConnection, this]() {
            QByteArray data = clientConnection->readAll();
            clientConnection->deleteLater();
            QString importData = QString::fromUtf8(data).trimmed();
            if (!importData.isEmpty() && m_coreController) {
                emit m_coreController->pageController()->raiseMainWindow();
                m_coreController->importConfigFromData(importData);
            } else if (m_coreController) {
                emit m_coreController->pageController()->raiseMainWindow();
            }
        });

        // If no data arrives within 500ms, just raise the window
        QTimer::singleShot(500, clientConnection, [clientConnection, this]() {
            if (clientConnection->bytesAvailable() == 0) {
                clientConnection->deleteLater();
                if (m_coreController) {
                    emit m_coreController->pageController()->raiseMainWindow();
                }
            }
        });
    });
}
#endif

bool DopamineApplication::event(QEvent *event)
{
#if defined(Q_OS_MACOS)
    if (event->type() == QEvent::FileOpen) {
        auto *openEvent = static_cast<QFileOpenEvent *>(event);
        QUrl url = openEvent->url();
        if (url.isValid() && url.scheme() == "frkn") {
            QString urlStr = url.toString();
            // Keep the new frkn://sub/<uuid> and frkn://conn/<token> deep links intact so
            // ImportController can route them through the AGW flows. Other frkn:// links
            // are still treated as https:// aliases for backward compatibility.
            if (!urlStr.startsWith("frkn://sub/") && !urlStr.startsWith("frkn://conn/")) {
                urlStr.replace(0, 7, "https://");
            }
            if (m_coreController) {
                emit m_coreController->pageController()->raiseMainWindow();
                m_coreController->importConfigFromData(urlStr);
            }
            return true;
        }
        QString filePath = openEvent->file();
        if (!filePath.isEmpty() && m_coreController) {
            emit m_coreController->pageController()->raiseMainWindow();
            m_coreController->importConfigFromData(filePath);
            return true;
        }
    }
#endif
    return AMNEZIA_BASE_CLASS::event(event);
}

bool DopamineApplication::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::Close) {
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
        quit();
#else
        if (m_forceQuit) {
            return false;
        }
        event->ignore();
        QTimer::singleShot(0, this, [this] {
            if (m_forceQuit)
                return;
            if (m_coreController && m_coreController->pageController())
                m_coreController->pageController()->hideMainWindow();
        });
#endif
        return true;
    }
    return QObject::eventFilter(watched, event);
}

void DopamineApplication::forceQuit()
{
    m_forceQuit = true;
    quit();
}

QQmlApplicationEngine *DopamineApplication::qmlEngine() const
{
    return m_engine;
}

QNetworkAccessManager *DopamineApplication::networkManager()
{
    // QNetworkAccessManager is not thread-safe, and it creates its internal
    // socket and timer objects as children of whatever thread issued the
    // request. One manager shared by the GUI thread and the QtConcurrent
    // workers that fetch subscription data therefore produced, on every worker
    // call:
    //
    //   QObject: Cannot create children for a parent that is in a different thread.
    //   (Parent is QNetworkAccessManager(...), parent's thread is QThread(...),
    //    current thread is QThreadPoolThread(...))
    //
    // ...and then failed that request at random. That is the "Ошибка при
    // получении конфигурации из API" on a subscription that answered fine a
    // second earlier: the same call worked or did not depending on which thread
    // picked it up and whether the shared manager was busy.
    //
    // Each worker thread gets its own manager. The GUI thread keeps the one
    // built in the constructor, so nothing that already ran on it changes.
    if (QThread::currentThread() == thread()) {
        return m_nam;
    }
    QMutexLocker locker(&m_workerNamMutex);
    QNetworkAccessManager *&nam = m_workerNams[QThread::currentThread()];
    if (!nam) {
        // Deliberately parentless: parenting it to the application would
        // recreate the very cross-thread parent this exists to avoid.
        nam = new QNetworkAccessManager;
    }
    return nam;
}

QClipboard *DopamineApplication::getClipboard()
{
    return this->clipboard();
}

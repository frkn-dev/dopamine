/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include "localsocketcontroller.h"

#include <stdint.h>

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QLocalSocket>
#include <QObject>
#include <QStandardPaths>
#include <QTimer>

#include "leakdetector.h"
#include "logger.h"
#include "daemon/daemonerrors.h"

#include "protocols/protocols_defs.h"

// How many times do we try to reconnect.
constexpr int MAX_CONNECTION_RETRY = 10;

// How long do we wait between one try and the next one.
constexpr int CONNECTION_RETRY_TIMER_MSEC = 500;

namespace {
Logger logger("LocalSocketController");
}

LocalSocketController::LocalSocketController() {
  MZ_COUNT_CTOR(LocalSocketController);

  m_socket = new QLocalSocket(this);
  connect(m_socket, &QLocalSocket::connected, this,
          &LocalSocketController::daemonConnected);
  connect(m_socket, &QLocalSocket::disconnected, this,
          [&] { errorOccurred(QLocalSocket::PeerClosedError); });
  connect(m_socket, &QLocalSocket::errorOccurred, this,
          &LocalSocketController::errorOccurred);
  connect(m_socket, &QLocalSocket::readyRead, this,
          &LocalSocketController::readData);

  m_initializingTimer.setSingleShot(true);
  connect(&m_initializingTimer, &QTimer::timeout, this,
          &LocalSocketController::initializeInternal);
}

LocalSocketController::~LocalSocketController() {
  MZ_COUNT_DTOR(LocalSocketController);
}

void LocalSocketController::errorOccurred(
    QLocalSocket::LocalSocketError error) {
  logger.error() << "Error occurred:" << error;

  if (m_daemonState == eInitializing) {
    if (m_initializingRetry++ < MAX_CONNECTION_RETRY) {
      m_initializingTimer.start(CONNECTION_RETRY_TIMER_MSEC);
      return;
    }

    emit initialized(false, false, QDateTime());
  }

  qCritical() << "ControllerError";
  disconnectInternal();
}

void LocalSocketController::disconnectInternal() {
  // We're still eReady as the Deamon is alive
  // and can make a new connection.
  m_daemonState = eReady;
  m_initializingRetry = 0;
  m_initializingTimer.stop();
  emit disconnected();
}

void LocalSocketController::initialize(const Device* device, const Keys* keys) {
  logger.debug() << "Initializing";

  Q_UNUSED(device);
  Q_UNUSED(keys);

  Q_ASSERT(m_daemonState == eUnknown);
  m_initializingRetry = 0;

  initializeInternal();
}

void LocalSocketController::initializeInternal() {
  m_daemonState = eInitializing;

#ifdef MZ_WINDOWS
  QString path = "\\\\.\\pipe\\frkn";
#else
  QString path = "/var/run/frkn/daemon.socket";
  if (!QFileInfo::exists(path)) {
    path = "/tmp/frkn.socket";
  }
#endif

  logger.debug() << "Connecting to:" << path;
  m_socket->connectToServer(path);
}

void LocalSocketController::daemonConnected() {
  logger.debug() << "Daemon connected";
  Q_ASSERT(m_daemonState == eInitializing);
  checkStatus();
}

void LocalSocketController::activate(const QJsonObject &rawConfig) {
  QString protocolName = rawConfig.value("protocol").toString();

  int splitTunnelType = rawConfig.value("splitTunnelType").toInt();
  QJsonArray splitTunnelSites = rawConfig.value("splitTunnelSites").toArray();

  // Service presets arrive as two extra sets built in client/vpnconnection.cpp:
  // a checked preset always lands on the opposite side of the default route.
  // The iOS network extension applies both sets; the desktop tunnel used to read
  // only the manual list, so a checked preset did nothing on macOS.
  QJsonArray presetIncludeSites =
      rawConfig.value(frkn::config_key::splitTunnelIncludeSites).toArray();
  QJsonArray presetExcludeSites =
      rawConfig.value(frkn::config_key::splitTunnelExcludeSites).toArray();

  int appSplitTunnelType = rawConfig.value(frkn::config_key::appSplitTunnelType).toInt();
  QJsonArray splitTunnelApps = rawConfig.value(frkn::config_key::splitTunnelApps).toArray();
  QJsonArray allowedDns = rawConfig.value(frkn::config_key::allowedDnsServers).toArray();

  QJsonObject wgConfig = rawConfig.value(protocolName + "_config_data").toObject();

  QJsonObject json;
  json.insert("type", "activate");
  //  json.insert("hopindex", QJsonValue((double)hop.m_hopindex));
  json.insert("privateKey", wgConfig.value(frkn::config_key::client_priv_key));
  json.insert("deviceIpv4Address", wgConfig.value(frkn::config_key::client_ip));
  m_deviceIpv4 = wgConfig.value(frkn::config_key::client_ip).toString();

  // set up IPv6 unique-local-address, ULA, with "fd00::/8" prefix, not globally routable.
  // this will be default IPv6 gateway, OS recognizes that IPv6 link is local and switches to IPv4.
  // Otherwise some OSes (Linux) try IPv6 forever and hang.
  // https://en.wikipedia.org/wiki/Unique_local_address (RFC 4193)
  // https://man7.org/linux/man-pages/man5/gai.conf.5.html

  // simply "dead::1" is globally-routable, don't use it
  json.insert("deviceIpv6Address", "fd58:baa6:dead::1");

  json.insert("serverPublicKey", wgConfig.value(frkn::config_key::server_pub_key));
  json.insert("serverPskKey", wgConfig.value(frkn::config_key::psk_key));
  json.insert("serverIpv4AddrIn", wgConfig.value(frkn::config_key::hostName));
  //  json.insert("serverIpv6AddrIn", QJsonValue(hop.m_server.ipv6AddrIn()));
  json.insert("deviceMTU", wgConfig.value(frkn::config_key::mtu));

  json.insert("serverPort", wgConfig.value(frkn::config_key::port).toInt());
  json.insert("serverIpv4Gateway", wgConfig.value(frkn::config_key::hostName));
  //  json.insert("serverIpv6Gateway", QJsonValue(hop.m_server.ipv6Gateway()));

  json.insert("primaryDnsServer", rawConfig.value(frkn::config_key::dns1));

  // We don't use secondary DNS if primary DNS is AmneziaDNS
  if (!rawConfig.value(frkn::config_key::dns1).toString().
    contains(frkn::protocols::dns::amneziaDnsIp)) {
    json.insert("secondaryDnsServer", rawConfig.value(frkn::config_key::dns2));
  }

  QJsonArray jsAllowedIPAddesses;

  QJsonArray plainAllowedIP = wgConfig.value(frkn::config_key::allowed_ips).toArray();
  QJsonArray defaultAllowedIP = { "0.0.0.0/0", "::/0" };

  if (plainAllowedIP != defaultAllowedIP && !plainAllowedIP.isEmpty()) {
    // Use AllowedIP list from WG config because of higher priority
    for (auto v : plainAllowedIP) {
      QString ipRange = v.toString();
      if (ipRange.split('/').size() > 1){
          QJsonObject range;
          range.insert("address", ipRange.split('/')[0]);
          range.insert("range", atoi(ipRange.split('/')[1].toLocal8Bit()));
          range.insert("isIpv6", false);
          jsAllowedIPAddesses.append(range);
      } else {
          QJsonObject range;
          range.insert("address",ipRange);
          range.insert("range", 32);
          range.insert("isIpv6", false);
          jsAllowedIPAddesses.append(range);
      }
    }
  } else {

    // Use APP split tunnel
      if (splitTunnelType == 0 || splitTunnelType == 2) {
          QJsonObject range_ipv4;
          range_ipv4.insert("address", "0.0.0.0");
          range_ipv4.insert("range", 0);
          range_ipv4.insert("isIpv6", false);
          jsAllowedIPAddesses.append(range_ipv4);

          QJsonObject range_ipv6;
          range_ipv6.insert("address", "::");
          range_ipv6.insert("range", 0);
          range_ipv6.insert("isIpv6", true);
          jsAllowedIPAddesses.append(range_ipv6);
      }

      // One builder for both the manual list and the preset includes: they are
      // the same shape (an address or a CIDR) and must not drift apart.
      auto appendAllowedV4 = [&jsAllowedIPAddesses](const QString &ipRange) {
          const QStringList parts = ipRange.split('/');
          QJsonObject range;
          range.insert("address", parts.value(0));
          range.insert("range", parts.size() > 1 ? parts.at(1).toInt() : 32);
          range.insert("isIpv6", false);
          jsAllowedIPAddesses.append(range);
      };

      if (splitTunnelType == 1) {
          for (const auto &v : splitTunnelSites) {
              appendAllowedV4(v.toString());
          }
          // Preset domains are resolved and collapsed into CIDRs by
          // vpnconnection; here they are already ranges.
          for (const auto &v : presetIncludeSites) {
              appendAllowedV4(v.toString());
          }
      }
  }

  json.insert("allowedIPAddressRanges", jsAllowedIPAddesses);

  QJsonArray jsExcludedAddresses;
  jsExcludedAddresses.append(wgConfig.value(frkn::config_key::hostName));
  if (splitTunnelType == 2) {
    for (auto v : splitTunnelSites) {
          QString ipRange = v.toString();
          jsExcludedAddresses.append(ipRange);
      }
    // Checked presets under "all except" are exactly the ranges to route
    // around the tunnel, the same way the manual list is excluded.
    for (const auto &v : presetExcludeSites) {
        jsExcludedAddresses.append(v.toString());
    }
  }

  // Local subnet exclusions are not a split-tunneling direction: they are
  // routed around the tunnel (and through the kill switch) on every
  // connection, whatever the site/app split tunneling says, so they are
  // appended here unconditionally. The daemon normalizes/validates them
  // again before touching the routing table.
  for (auto v : rawConfig.value(frkn::config_key::localSubnetExclusions).toArray()) {
    const QString subnet = v.toString();
    if (!subnet.isEmpty()) {
      jsExcludedAddresses.append(subnet);
    }
  }

  json.insert("excludedAddresses", jsExcludedAddresses);

  // Desktop daemons (Windows WFP split-tunnel driver) support app EXCLUSIONS
  // only: "apps from the list bypass the VPN" (Settings::VpnAllExceptApps).
  // The include mode ("only listed apps via VPN") is Android-only; if it ever
  // leaks through here (restored backup, stale settings) the list semantics
  // would silently invert — drop it instead.
  if (appSplitTunnelType == 2 /* Settings::VpnAllExceptApps */) {
    json.insert("vpnDisabledApps", splitTunnelApps);
  } else if (!splitTunnelApps.isEmpty()) {
    logger.warning() << "App split tunneling route mode" << appSplitTunnelType
                     << "is not supported on desktop, ignoring the app list";
  }

  json.insert("allowedDnsServers", allowedDns);

  json.insert(frkn::config_key::killSwitchOption, rawConfig.value(frkn::config_key::killSwitchOption));
  json.insert(frkn::config_key::routeLanThroughVpn, rawConfig.value(frkn::config_key::routeLanThroughVpn));

  if (protocolName == frkn::config_key::awg) {
    json.insert(frkn::config_key::junkPacketCount, wgConfig.value(frkn::config_key::junkPacketCount));
    json.insert(frkn::config_key::junkPacketMinSize, wgConfig.value(frkn::config_key::junkPacketMinSize));
    json.insert(frkn::config_key::junkPacketMaxSize, wgConfig.value(frkn::config_key::junkPacketMaxSize));
    json.insert(frkn::config_key::initPacketJunkSize, wgConfig.value(frkn::config_key::initPacketJunkSize));
    json.insert(frkn::config_key::responsePacketJunkSize, wgConfig.value(frkn::config_key::responsePacketJunkSize));
    json.insert(frkn::config_key::cookieReplyPacketJunkSize, wgConfig.value(frkn::config_key::cookieReplyPacketJunkSize));
    json.insert(frkn::config_key::transportPacketJunkSize, wgConfig.value(frkn::config_key::transportPacketJunkSize));
    json.insert(frkn::config_key::initPacketMagicHeader, wgConfig.value(frkn::config_key::initPacketMagicHeader));
    json.insert(frkn::config_key::responsePacketMagicHeader, wgConfig.value(frkn::config_key::responsePacketMagicHeader));
    json.insert(frkn::config_key::underloadPacketMagicHeader, wgConfig.value(frkn::config_key::underloadPacketMagicHeader));
    json.insert(frkn::config_key::transportPacketMagicHeader, wgConfig.value(frkn::config_key::transportPacketMagicHeader));
    json.insert(frkn::config_key::specialJunk1, wgConfig.value(frkn::config_key::specialJunk1));
    json.insert(frkn::config_key::specialJunk2, wgConfig.value(frkn::config_key::specialJunk2));
    json.insert(frkn::config_key::specialJunk3, wgConfig.value(frkn::config_key::specialJunk3));
    json.insert(frkn::config_key::specialJunk4, wgConfig.value(frkn::config_key::specialJunk4));
    json.insert(frkn::config_key::specialJunk5, wgConfig.value(frkn::config_key::specialJunk5));
    json.insert(frkn::config_key::randomTrailers, wgConfig.value(frkn::config_key::randomTrailers));
    json.insert(frkn::config_key::disableCookies, wgConfig.value(frkn::config_key::disableCookies));
    json.insert(frkn::config_key::headerProtectionKey, wgConfig.value(frkn::config_key::headerProtectionKey));
    json.insert(frkn::config_key::contentPaddingAddition, wgConfig.value(frkn::config_key::contentPaddingAddition));
    json.insert(frkn::config_key::rekeyAfterTime, wgConfig.value(frkn::config_key::rekeyAfterTime));
    json.insert(frkn::config_key::rekeyTimeout, wgConfig.value(frkn::config_key::rekeyTimeout));
    json.insert(frkn::config_key::rejectAfterTime, wgConfig.value(frkn::config_key::rejectAfterTime));
    json.insert(frkn::config_key::keepaliveTimeout, wgConfig.value(frkn::config_key::keepaliveTimeout));
    json.insert(frkn::config_key::maxHandshakeAttempts, wgConfig.value(frkn::config_key::maxHandshakeAttempts));
  } else if (!wgConfig.value(frkn::config_key::junkPacketCount).isUndefined()
             && !wgConfig.value(frkn::config_key::junkPacketMinSize).isUndefined()
             && !wgConfig.value(frkn::config_key::junkPacketMaxSize).isUndefined()
             && !wgConfig.value(frkn::config_key::initPacketJunkSize).isUndefined()
             && !wgConfig.value(frkn::config_key::responsePacketJunkSize).isUndefined()
             && !wgConfig.value(frkn::config_key::cookieReplyPacketJunkSize).isUndefined()
             && !wgConfig.value(frkn::config_key::transportPacketJunkSize).isUndefined()
             && !wgConfig.value(frkn::config_key::initPacketMagicHeader).isUndefined()
             && !wgConfig.value(frkn::config_key::responsePacketMagicHeader).isUndefined()
             && !wgConfig.value(frkn::config_key::underloadPacketMagicHeader).isUndefined()
             && !wgConfig.value(frkn::config_key::transportPacketMagicHeader).isUndefined()) {
    json.insert(frkn::config_key::junkPacketCount, wgConfig.value(frkn::config_key::junkPacketCount));
    json.insert(frkn::config_key::junkPacketMinSize, wgConfig.value(frkn::config_key::junkPacketMinSize));
    json.insert(frkn::config_key::junkPacketMaxSize, wgConfig.value(frkn::config_key::junkPacketMaxSize));
    json.insert(frkn::config_key::initPacketJunkSize, wgConfig.value(frkn::config_key::initPacketJunkSize));
    json.insert(frkn::config_key::responsePacketJunkSize, wgConfig.value(frkn::config_key::responsePacketJunkSize));
    json.insert(frkn::config_key::cookieReplyPacketJunkSize, wgConfig.value(frkn::config_key::cookieReplyPacketJunkSize));
    json.insert(frkn::config_key::transportPacketJunkSize, wgConfig.value(frkn::config_key::transportPacketJunkSize));
    json.insert(frkn::config_key::initPacketMagicHeader, wgConfig.value(frkn::config_key::initPacketMagicHeader));
    json.insert(frkn::config_key::responsePacketMagicHeader, wgConfig.value(frkn::config_key::responsePacketMagicHeader));
    json.insert(frkn::config_key::underloadPacketMagicHeader, wgConfig.value(frkn::config_key::underloadPacketMagicHeader));
    json.insert(frkn::config_key::transportPacketMagicHeader, wgConfig.value(frkn::config_key::transportPacketMagicHeader));
    json.insert(frkn::config_key::specialJunk1, wgConfig.value(frkn::config_key::specialJunk1));
    json.insert(frkn::config_key::specialJunk2, wgConfig.value(frkn::config_key::specialJunk2));
    json.insert(frkn::config_key::specialJunk3, wgConfig.value(frkn::config_key::specialJunk3));
    json.insert(frkn::config_key::specialJunk4, wgConfig.value(frkn::config_key::specialJunk4));
    json.insert(frkn::config_key::specialJunk5, wgConfig.value(frkn::config_key::specialJunk5));
    json.insert(frkn::config_key::randomTrailers, wgConfig.value(frkn::config_key::randomTrailers));
    json.insert(frkn::config_key::disableCookies, wgConfig.value(frkn::config_key::disableCookies));
    json.insert(frkn::config_key::headerProtectionKey, wgConfig.value(frkn::config_key::headerProtectionKey));
    json.insert(frkn::config_key::contentPaddingAddition, wgConfig.value(frkn::config_key::contentPaddingAddition));
    json.insert(frkn::config_key::rekeyAfterTime, wgConfig.value(frkn::config_key::rekeyAfterTime));
    json.insert(frkn::config_key::rekeyTimeout, wgConfig.value(frkn::config_key::rekeyTimeout));
    json.insert(frkn::config_key::rejectAfterTime, wgConfig.value(frkn::config_key::rejectAfterTime));
    json.insert(frkn::config_key::keepaliveTimeout, wgConfig.value(frkn::config_key::keepaliveTimeout));
    json.insert(frkn::config_key::maxHandshakeAttempts, wgConfig.value(frkn::config_key::maxHandshakeAttempts));
  }

  write(json);
}

void LocalSocketController::deactivate() {
  logger.debug() << "Deactivating";

  if (m_daemonState != eReady) {
    logger.debug() << "No disconnect, controller is not ready";
    emit disconnected();
    return;
  }

  QJsonObject json;
  json.insert("type", "deactivate");
  write(json);
  emit disconnected();
}

void LocalSocketController::checkStatus() {
  logger.debug() << "Check status";

  if (m_daemonState == eReady || m_daemonState == eInitializing) {
    Q_ASSERT(m_socket);

    QJsonObject json;
    json.insert("type", "status");
    write(json);
  }
}

void LocalSocketController::getBackendLogs(
    std::function<void(const QString&)>&& a_callback) {
  logger.debug() << "Backend logs";

  if (m_logCallback) {
    m_logCallback("");
    m_logCallback = nullptr;
  }

  if (m_daemonState != eReady) {
    std::function<void(const QString&)> callback = a_callback;
    callback("");
    return;
  }

  m_logCallback = std::move(a_callback);

  QJsonObject json;
  json.insert("type", "logs");
  write(json);
}

void LocalSocketController::cleanupBackendLogs() {
  logger.debug() << "Cleanup logs";

  if (m_logCallback) {
    m_logCallback("");
    m_logCallback = nullptr;
  }

  if (m_daemonState != eReady) {
    return;
  }

  QJsonObject json;
  json.insert("type", "cleanlogs");
  write(json);
}

void LocalSocketController::readData() {
  logger.debug() << "Reading";

  Q_ASSERT(m_socket);
  Q_ASSERT(m_daemonState == eInitializing || m_daemonState == eReady);
  QByteArray input = m_socket->readAll();
  m_buffer.append(input);

  while (true) {
    int pos = m_buffer.indexOf("\n");
    if (pos == -1) {
      break;
    }

    QByteArray line = m_buffer.left(pos);
    m_buffer.remove(0, pos + 1);

    QByteArray command(line);
    command = command.trimmed();

    if (command.isEmpty()) {
      continue;
    }

    parseCommand(command);
  }
}

void LocalSocketController::parseCommand(const QByteArray& command) {
  QJsonDocument json = QJsonDocument::fromJson(command);
  if (!json.isObject()) {
    logger.error() << "Invalid JSON - object expected";
    return;
  }

  QJsonObject obj = json.object();
  QJsonValue typeValue = obj.value("type");
  if (!typeValue.isString()) {
    logger.error() << "Invalid JSON - no type";
    return;
  }
  QString type = typeValue.toString();

  logger.debug() << "Parse command:" << type;

  if (m_daemonState == eInitializing && type == "status") {
    m_daemonState = eReady;

    QJsonValue connected = obj.value("connected");
    if (!connected.isBool()) {
      logger.error() << "Invalid JSON for status - connected expected";
      return;
    }

    QDateTime datetime;
    if (connected.toBool()) {
      QJsonValue date = obj.value("date");
      if (!date.isString()) {
        logger.error() << "Invalid JSON for status - date expected";
        return;
      }

      datetime = QDateTime::fromString(date.toString());
      if (!datetime.isValid()) {
        logger.error() << "Invalid JSON for status - date is invalid";
        return;
      }
    }

    emit initialized(true, connected.toBool(), datetime);
    return;
  }

  if (m_daemonState != eReady) {
    logger.error() << "Unexpected command";
    return;
  }

  if (type == "status") {
    const QJsonValue connected = obj.value("connected");
    if (connected.isBool() && !connected.toBool()) {
      disconnectInternal();
      return;
    }

    QJsonValue serverIpv4Gateway = obj.value("serverIpv4Gateway");
    if (!serverIpv4Gateway.isString()) {
      logger.error() << "Unexpected serverIpv4Gateway value";
      return;
    }

    QJsonValue deviceIpv4Address = obj.value("deviceIpv4Address");
    if (!deviceIpv4Address.isString()) {
      logger.error() << "Unexpected deviceIpv4Address value";
      return;
    }

    QJsonValue txBytes = obj.value("txBytes");
    if (!txBytes.isDouble()) {
      logger.error() << "Unexpected txBytes value";
      return;
    }

    QJsonValue rxBytes = obj.value("rxBytes");
    if (!rxBytes.isDouble()) {
      logger.error() << "Unexpected rxBytes value";
      return;
    }

    emit statusUpdated(serverIpv4Gateway.toString(),
                       deviceIpv4Address.toString(), txBytes.toDouble(),
                       rxBytes.toDouble());
    return;
  }

  if (type == "disconnected") {
    disconnectInternal();
    return;
  }

  if (type == "connected") {
    QJsonValue pubkey = obj.value("pubkey");
    if (!pubkey.isString()) {
      logger.error() << "Unexpected pubkey value";
      return;
    }

    logger.debug() << "Handshake completed with:"
                   << pubkey.toString();

    checkStatus();

    emit statusUpdated("", m_deviceIpv4, 0, 0);

    emit connected(pubkey.toString());
    return;
  }

  if (type == "backendFailure") {
    if (!obj.contains("errorCode")) {
      // report a generic error if we dont know what it is.
      logger.error() << "generic backend failure error";
      // REPORTERROR(ErrorHandler::ControllerError, "controller");
      return;
    }
    auto errorCode = static_cast<uint8_t>(obj["errorCode"].toInt());
    if (errorCode >= (uint8_t)DaemonError::DAEMON_ERROR_MAX) {
      // Also report a generic error if the code is invalid.
      logger.error() << "invalid backend failure error code";
      // REPORTERROR(ErrorHandler::ControllerError, "controller");
      return;
    }
    switch (static_cast<DaemonError>(errorCode)) {
      case DaemonError::ERROR_NONE:
        [[fallthrough]];
      case DaemonError::ERROR_FATAL:
        logger.error() << "generic backend failure error (fatal or error none)";
        // REPORTERROR(ErrorHandler::ControllerError, "controller");
        break;
      case DaemonError::ERROR_SPLIT_TUNNEL_INIT_FAILURE:
        [[fallthrough]];
      case DaemonError::ERROR_SPLIT_TUNNEL_START_FAILURE:
        [[fallthrough]];
      case DaemonError::ERROR_SPLIT_TUNNEL_EXCLUDE_FAILURE:
        logger.error() << "split tunnel backend failure error";
        //REPORTERROR(ErrorHandler::SplitTunnelError, "controller");
        break;
      case DaemonError::DAEMON_ERROR_MAX:
        // We should not get here.
        Q_ASSERT(false);
        break;
    }
  }

  if (type == "logs") {
    // We don't care if we are not waiting for logs.
    if (!m_logCallback) {
      return;
    }

    QJsonValue logs = obj.value("logs");
    m_logCallback(logs.isString() ? logs.toString().replace("|", "\n")
                                  : QString());
    m_logCallback = nullptr;
    return;
  }

  logger.warning() << "Invalid command received:" << command;
}

void LocalSocketController::write(const QJsonObject& json) {
  Q_ASSERT(m_socket);
  m_socket->write(QJsonDocument(json).toJson(QJsonDocument::Compact));
  m_socket->write("\n");
  m_socket->flush();
}

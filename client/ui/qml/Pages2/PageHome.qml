import QtQuick
import QtQuick.Window
import QtQuick.Controls
import QtQuick.Layouts
import Qt5Compat.GraphicalEffects

import SortFilterProxyModel 0.2

import PageEnum 1.0
import ProtocolEnum 1.0
import ContainerProps 1.0
import ContainersModelFilters 1.0
import Style 1.0

import "./"
import "../Controls2"
import "../Controls2/TextTypes"
import "../Config"
import "../Components"

PageType {
    id: root

    readonly property bool isTv: SettingsController.isOnTv()

    enableTimer: !isTv

    StackView.onActivated: {
        if (root.isTv) {
            Qt.callLater(focusConnectButton)
        }
    }

    function focusConnectButton() {
        if (StackView.status === StackView.Active) {
            FocusController.resetRootObject()
            FocusController.setFocusItem(connectButton)
        }
    }

    ImageButtonType {
        id: settingsButton
        objectName: "settingsButton"

        anchors.top: parent.top
        anchors.right: parent.right
        anchors.topMargin: (root.isTv ? 24 : 12) + SettingsController.safeAreaTopMargin
        anchors.rightMargin: root.isTv ? 32 : 12

        z: 10

        implicitWidth: root.isTv ? 56 : 48
        implicitHeight: root.isTv ? 56 : 48
        borderFocusedWidth: root.isTv ? 3 : 1

        image: "qrc:/images/controls/settings.svg"
        imageColor: DopamineStyle.color.paleGray

        onClicked: PageController.goToPage(PageEnum.PageSettings)
    }

    Item {
        objectName: "homeColumnItem"

        // On short TV screens fit the whole column, including any subscription notice.
        anchors.centerIn: parent
        width: parent.width
        implicitHeight: homeColumn.implicitHeight + homeColumn.anchors.topMargin + homeColumn.anchors.bottomMargin
        height: root.isTv ? Math.max(parent.height, implicitHeight) : parent.height
        scale: root.isTv && height > 0 ? parent.height / height : 1

        ColumnLayout {
            id: homeColumn
            objectName: "homeColumnLayout"

            anchors.fill: parent
            anchors.leftMargin: root.isTv ? Math.max(32, (parent.width - 540) / 2) : 0
            anchors.rightMargin: anchors.leftMargin
            anchors.topMargin: (root.isTv ? 24 : 12) + SettingsController.safeAreaTopMargin
            anchors.bottomMargin: root.isTv ? 24 + SettingsController.safeAreaBottomMargin : 16

            // Site-style slogan above the orb. Never translated (AGENTS.md),
            // so it is a plain literal rather than qsTr.
            Text {
                objectName: "homeSlogan"

                Layout.alignment: Qt.AlignHCenter
                Layout.topMargin: 2

                text: "PRIVACY IS OUR RELIGION"

                color: DopamineStyle.color.mutedGray
                opacity: 0.5

                font.pixelSize: 11
                font.weight: 700
                font.letterSpacing: 2.2

                horizontalAlignment: Text.AlignHCenter
            }

            BasicButtonType {
                id: loggingButton
                objectName: "loggingButton"

                property bool isLoggingEnabled: SettingsController.isLoggingEnabled

                Layout.alignment: Qt.AlignHCenter

                implicitHeight: 36

                // Nudge the diagnostic banner down without moving the connect
                // button that fills the rest of the column.
                transform: Translate { y: root.isTv ? 0 : 40 }

                defaultColor: DopamineStyle.color.transparent
                hoveredColor: DopamineStyle.color.translucentWhite
                pressedColor: DopamineStyle.color.sheerWhite
                disabledColor: DopamineStyle.color.mutedGray
                textColor: DopamineStyle.color.mutedGray
                borderWidth: 0

                visible: isLoggingEnabled ? true : false
                text: qsTr("Diagnostic Mode Enabled")

                Keys.onEnterPressed: this.clicked()
                Keys.onReturnPressed: this.clicked()

                onClicked: {
                    PageController.goToPage(PageEnum.PageSettingsLogging)
                }
            }

            BasicButtonType {
                id: devGatewayButton
                objectName: "devGatewayButton"

                property bool isDevGatewayEnabled: SettingsController.isDevGatewayEnv

                Layout.alignment: Qt.AlignHCenter

                implicitHeight: 36

                defaultColor: DopamineStyle.color.transparent
                hoveredColor: DopamineStyle.color.translucentWhite
                pressedColor: DopamineStyle.color.sheerWhite
                disabledColor: DopamineStyle.color.mutedGray
                textColor: DopamineStyle.color.mutedGray
                borderWidth: 0

                visible: SettingsController.isDevModeEnabled && isDevGatewayEnabled
                text: qsTr("Dev gateway enabled")

                Keys.onEnterPressed: this.clicked()
                Keys.onReturnPressed: this.clicked()

                onClicked: {
                    PageController.goToPage(PageEnum.PageDevMenu)
                }
            }

            // Traffic / expiry warning. Fed by SubscriptionsInfoController:
            // "trafficFull" and "expired" are critical, the 90% / three-day ones
            // are soft. It is a compact strip above the orb — the free space
            // there is the only place that does not push the connect button and
            // the server card around — and it carries the action it talks about:
            // renew, or buy more traffic.
            // "trafficFull" and "expired" are critical, the 90% / three-day ones
            // are soft. It is a compact strip above the orb — the free space
            // there is the only place that does not push the connect button and
            // the server card around — and it carries the action it talks about:
            // renew, or buy more traffic. Two lines at most: the traffic package
            // and the term. Each warning is one grant state with its own key, so
            // both can sit here at once and the cross closes only its own line.
            Rectangle {
                id: subscriptionAlert
                objectName: "subscriptionAlert"

                readonly property bool critical: SubscriptionsInfoController.alertSeverity >= 2
                // The plate is a tint of red/blue in both themes, so the text
                // cannot come from the palette (its "midnightBlack" is the page
                // background). Dark theme paints it behind white, light theme
                // behind near-black.
                readonly property color ink: SettingsController.frknDarkMode() ? "#FFFFFF" : "#101010"

                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                // Clear of the settings gear above it: the gear is 48 px tall and
                // sits at 12 px from the top, while the slogan in front of this
                // banner only takes ~15 px, so without this margin the banner
                // landed under the gear and looked glued to it.
                // Clears the settings gear, which is 48 px tall with a 12 px top
                // margin: the banner must start below 60 px, and 36 left its
                // first line under the icon on a phone. The slogan above takes
                // ~17 px, so the gap is measured from that, not from the top.
                Layout.topMargin: root.isTv ? 48 : 46

                visible: SubscriptionsInfoController.alertBannerVisible
                // One or two warning lines; the column measures itself.
                implicitHeight: alertsColumn.implicitHeight + 20
                radius: 14

                // Which subscription's grants the plate speaks for: the one whose
                // servers the app is dialing.
                Binding {
                    target: SubscriptionsInfoController
                    property: "activeId"
                    value: ApiConfigsController.subscriptionId
                }

                // Both states are the brand blue (palette accent, #2757FF): a
                // warning still has to be visible, but an expiring subscription
                // is not an error, and the red plate read as one. The critical
                // state only gets a denser tint and a firmer border.
                color: critical ? Qt.rgba(39 / 255, 87 / 255, 255 / 255, 0.30)
                                : Qt.rgba(39 / 255, 87 / 255, 255 / 255, 0.16)
                border.width: 1
                border.color: critical ? Qt.rgba(39 / 255, 87 / 255, 255 / 255, 0.65)
                                       : Qt.rgba(39 / 255, 87 / 255, 255 / 255, 0.38)

                ColumnLayout {
                    id: alertsColumn

                    anchors.fill: parent
                    anchors.margins: 10
                    spacing: 10

                    Repeater {
                        model: SubscriptionsInfoController.alerts

                        delegate: RowLayout {
                            Layout.fillWidth: true
                            spacing: 12

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2

                                Text {
                                    Layout.fillWidth: true

                                    // Which grant is running out: the plate is tied
                                    // to the grant, and a subscription may hold
                                    // several plans at once.
                                    text: {
                                        var state = ""
                                        switch (modelData.kind) {
                                        case "trafficFull":
                                            state = qsTr("Package traffic is used up")
                                            break
                                        case "traffic90":
                                            state = qsTr("Package traffic is almost out")
                                            break
                                        case "expired":
                                            state = qsTr("Subscription ended")
                                            break
                                        default:
                                            state = qsTr("Subscription ends soon")
                                            break
                                        }
                                        var plan = modelData.planTitle
                                        return plan !== "" ? plan + ": " + state : state
                                    }

                                    color: subscriptionAlert.ink
                                    opacity: modelData.severity >= 2 ? 1.0 : 0.92
                                    font.pixelSize: 14
                                    font.weight: 600
                                    elide: Text.ElideRight
                                    wrapMode: Text.NoWrap
                                }

                                Text {
                                    Layout.fillWidth: true

                                    // Detail under the headline: the package balance in every
                                    // state, plus the days left where the headline does not
                                    // carry them — «1 day left · 1.0 GB left».
                                    text: {
                                        var detail = modelData.detail

                                        if (modelData.kind === "expirySoon") {
                                            var days = modelData.daysText
                                            if (detail !== "") {
                                                return days !== "" ? days + " · " + detail : detail
                                            }
                                            return days
                                        }
                                        if (modelData.kind === "expired") {
                                            var renew = qsTr("Renew to get access back")
                                            return detail !== "" ? renew + " · " + detail : renew
                                        }
                                        if (modelData.kind === "traffic90"
                                                || modelData.kind === "trafficFull") {
                                            var pct = qsTr("%1% of the package used")
                                                    .arg(modelData.percent)
                                            return detail !== "" ? pct + " · " + detail : pct
                                        }
                                        return detail
                                    }

                                    color: subscriptionAlert.ink
                                    opacity: 0.62
                                    font.pixelSize: 12
                                    elide: Text.ElideRight
                                    wrapMode: Text.NoWrap
                                }
                            }

                            // The action this warning is about. Same target as the
                            // plans screen, so «купить» is one tap from the warning.
                            Rectangle {
                                objectName: "subscriptionAlertAction"

                                Layout.alignment: Qt.AlignVCenter
                                implicitWidth: alertActionLabel.implicitWidth + 26
                                implicitHeight: 34
                                radius: 10

                                color: "#2757FF"

                                Text {
                                    id: alertActionLabel

                                    anchors.centerIn: parent

                                    text: modelData.kind === "traffic90"
                                          || modelData.kind === "trafficFull"
                                          ? qsTr("Buy")
                                          : qsTr("Renew")
                                    color: "#FFFFFF"
                                    font.pixelSize: 13
                                    font.weight: 600
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    anchors.margins: -6

                                    z: 6
                                    preventStealing: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        // Payment stays on the site: one page, one place
                                        // to fix a payment bug, no store plumbing in the
                                        // app for now. The subscription id is passed along
                                        // so the buyer does not have to look it up.
                                        //
                                        // frkn.app hosts the same page (byte-identical),
                                        // and it is the zone built for the case where
                                        // frkn.org goes dark for a whole country — the
                                        // renewal button must not be the one link that
                                        // dies with that zone.
                                        var sid = ApiConfigsController.subscriptionId
                                        Qt.openUrlExternally(sid && sid !== ""
                                                             ? "https://frkn.app/pay?id=" + encodeURIComponent(sid)
                                                             : "https://frkn.app/pay")
                                    }
                                }
                            }

                            // Dismiss: a bare glyph, large enough to hit, no frame to
                            // fight with the plate underneath. Closes this warning for a
                            // day; the other line keeps its own cross.
                            Item {
                                objectName: "subscriptionAlertDismiss"

                                Layout.alignment: Qt.AlignVCenter
                                implicitWidth: 30
                                implicitHeight: 34

                                Text {
                                    anchors.centerIn: parent

                                    text: "✕"
                                    color: subscriptionAlert.ink
                                    opacity: 0.55
                                    font.pixelSize: 15
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    anchors.margins: -6

                                    z: 6
                                    preventStealing: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: SubscriptionsInfoController.dismissAlert(modelData.key)
                                }
                            }
                        }
                    }
                }
            }

            ConnectButton {
                id: connectButton
                objectName: "connectButton"

                Layout.fillHeight: true
                Layout.alignment: Qt.AlignCenter

                // desktop easter egg: right-click sends the bird flying
                onRightClicked: {
                    if (ConnectionController.isConnected) {
                        root.startPterodactylSideTrip()
                    } else {
                        root.startPterodactylFlight()
                    }
                }
            }

            Rectangle {
                id: serverCard
                objectName: "serverCard"

                Layout.fillWidth: true
                Layout.leftMargin: root.isTv ? 0 : 16
                Layout.rightMargin: root.isTv ? 0 : 16
                // On narrow TVs the shortcuts need their own row above the card.
                Layout.topMargin: !root.isTv ? 0 : homeColumn.width < 540 ? serverInfoButton.implicitHeight + 10 : 12
                Layout.bottomMargin: 8

                implicitHeight: ConnectionController.isConnected ? 124 : 96
                radius: 20

                transform: Translate { y: root.isTv ? 0 : -94 }

                color: DopamineStyle.color.transparent

                // accent-blue underlight behind the glass: the asset is a soft PNG,
                // not a QML RadialGradient — Android's shader shows a hard band
                // where iOS renders the same stops smoothly.
                Image {
                    id: serverCardGlow

                    // Android's compositor makes even the PNG look like a blotch;
                    // the user asked for no glow on Android, keep it on iOS/desktop.
                    visible: Qt.platform.os !== "android"

                    anchors.centerIn: parent
                    anchors.verticalCenterOffset: 13

                    width: parent.width + 48
                    height: parent.height + 200

                    source: "qrc:/images/controls/server-card-glow.png"
                    fillMode: Image.Stretch
                    smooth: true

                    // Fade the blue glow out: barely a tint, almost gray
                    opacity: 0.25
                }

                // the card's fill — barely visible, with a visible border in the
                // light theme so the card does not dissolve into the background
                Rectangle {
                    id: serverCardBackground

                    anchors.fill: parent
                    radius: parent.radius

                    color: serverCardMouse.containsPress ? Qt.rgba(1, 1, 1, 0.04)
                                                         : Qt.rgba(1, 1, 1, 0.02)

                    // The dark theme reads the glass fill alone; the light theme
                    // needs a line or the card is invisible against the page.
                    border.color: DopamineStyle.color.sheerWhite
                    border.width: 1
                }

                // subtle cool glass highlight along the top, like on the mockup
                Rectangle {
                    anchors.fill: parent
                    radius: parent.radius

                    gradient: Gradient {
                        GradientStop { position: 0.0; color: Qt.rgba(0.80, 0.91, 0.96, 0.07) }
                        GradientStop { position: 0.5; color: Qt.rgba(0.80, 0.91, 0.96, 0.0) }
                    }
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 20
                    anchors.rightMargin: 12

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.rightMargin: 8
                        spacing: 2

                        // Site-style label: small caps above the name — removed per user request
                        // CaptionTextType {
                        //     visible: ConnectionController.isConnected
                        //     color: "#71717a"
                        //     font.pixelSize: 9
                        //     font.weight: 600
                        //     font.letterSpacing: 1.6
                        //     text: qsTr("ВЫБРАННЫЙ УЗЕЛ")
                        // }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            Image {
                                Layout.alignment: Qt.AlignVCenter
                                Layout.preferredWidth: 32
                                Layout.preferredHeight: 32

                                visible: SettingsController.autoServerSelection && !ConnectionController.isConnected
                                source: "qrc:/countriesFlags/images/flagKit/PIRATE.svg"
                                fillMode: Image.PreserveAspectFit

                                layer.enabled: true
                                layer.effect: OpacityMask {
                                    maskSource: Rectangle {
                                        width: 32
                                        height: 32
                                        radius: 5
                                    }
                                }
                            }

                            ListItemTitleType {
                                Layout.fillWidth: true

                                maximumLineCount: 2
                                elide: Text.ElideNone
                                wrapMode: Text.WordWrap
                                font.pixelSize: root.isTv ? 26 : 24
                                font.weight: 600

                                // Same title split as the server list: the country
                                // reads as the title and the pool kind travels in
                                // its pill — one server, one wording everywhere.
                                text: SettingsController.autoServerSelection && !ConnectionController.isConnected
                                      ? qsTr("Auto-select")
                                      : ServersModel.defaultServerTitleParts.name
                            }

                            // Pool kind ("Premium", "Super Duper", "Selfhosted")
                            // next to the country, same quiet pill as the list row.
                            Rectangle {
                                Layout.alignment: Qt.AlignVCenter

                                // The pill used to be hidden while the tunnel was
                                // up — which is exactly when the card is read.
                                // `kind` is checked for both shapes an absent tier
                                // can take (undefined from an older map, "" from
                                // the model): an empty one drew a bare outline.
                                visible: !SettingsController.autoServerSelection
                                         && ServersModel.defaultServerTitleParts.kind !== undefined
                                         && ServersModel.defaultServerTitleParts.kind !== ""
                                Layout.maximumWidth: 132
                                implicitWidth: homeKindLabel.implicitWidth + 14
                                implicitHeight: 20
                                radius: 6

                                color: "transparent"
                                border.width: 1
                                border.color: DopamineStyle.color.slateGray

                                CaptionTextType {
                                    id: homeKindLabel

                                    anchors.centerIn: parent

                                    text: ServersModel.defaultServerTitleParts.kind
                                    color: DopamineStyle.color.mutedGray
                                    font.pixelSize: 11
                                }
                            }

                            // Ping dot right next to the name: plain colour, no glow ring
                            Rectangle {
                                Layout.alignment: Qt.AlignVCenter
                                width: 8
                                height: 8
                                radius: 4

                                visible: ConnectionController.isConnected
                                color: ConnectionController.ping !== ""
                                       ? (Number(ConnectionController.ping) < 120 ? "#34d399" : (Number(ConnectionController.ping) < 300 ? "#FF9F0A" : "#FF453A"))
                                       : "#34d399"
                            }
                        }

                        CaptionTextType {
                            Layout.fillWidth: true

                            visible: text !== ""
                            color: DopamineStyle.color.mutedGray
                            font.pixelSize: root.isTv ? 18 : 14
                            maximumLineCount: 1
                            elide: Text.ElideRight
                            wrapMode: Text.NoWrap

                            text: ServersModel.defaultServerProtocolName
                        }

                        // The old home card had a bitrate line; it came back as part
                        // of the pings option — no pings, no numbers, same switch.
                        CaptionTextType {
                            objectName: "homeSpeedLine"

                            Layout.fillWidth: true

                            visible: ConnectionController.isConnected
                                     && SettingsController.isServerPingTextVisible
                                     && ConnectionController.downloadSpeed !== ""
                            color: DopamineStyle.color.mutedGray
                            font.pixelSize: root.isTv ? 16 : 12
                            maximumLineCount: 1
                            elide: Text.ElideRight
                            wrapMode: Text.NoWrap

                            text: "↓ " + ConnectionController.downloadSpeed + "   ↑ " + ConnectionController.uploadSpeed
                        }
                    }

                    // Big blue ping on the right, like on the site card
                    ColumnLayout {
                        Layout.alignment: Qt.AlignTop | Qt.AlignRight
                        Layout.topMargin: 12
                        spacing: 0

                        visible: ConnectionController.isConnected && SettingsController.isServerPingTextVisible && ConnectionController.ping !== ""

                        Text {
                            Layout.alignment: Qt.AlignRight
                            text: ConnectionController.ping
                            color: "#4d8cff"
                            font.pixelSize: 22
                            font.weight: 700
                            // Fixed width so the dot does not jump when digits change
                            Layout.preferredWidth: 44
                            horizontalAlignment: Text.AlignRight
                        }

                        Text {
                            Layout.alignment: Qt.AlignRight
                            text: qsTr("ms")
                            color: "#71717a"
                            font.pixelSize: 10
                            font.weight: 500
                        }
                    }

                }

                MouseArea {
                    id: serverCardMouse

                    readonly property bool isFocusable: root.isTv

                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    Keys.enabled: root.isTv
                    Keys.onUpPressed: FocusController.nextKeyUpItem()
                    Keys.onDownPressed: FocusController.nextKeyDownItem()
                    Keys.onLeftPressed: FocusController.nextKeyLeftItem()
                    Keys.onRightPressed: FocusController.nextKeyRightItem()

                    // The card has always been the shortcut to the server list;
                    // keep that habit. The info button opens the server card.
                    onClicked: PageController.goToPage(PageEnum.PageSettingsServersList)

                    Keys.onEnterPressed: PageController.goToPage(PageEnum.PageSettingsServersList)
                    Keys.onReturnPressed: PageController.goToPage(PageEnum.PageSettingsServersList)

                    Rectangle {
                        anchors.fill: parent
                        radius: serverCard.radius
                        color: DopamineStyle.color.transparent
                        border.color: DopamineStyle.color.paleGray
                        border.width: 3
                        visible: root.isTv && serverCardMouse.activeFocus
                    }
                }

                ImageButtonType {
                    id: serverTestButton
                    objectName: "serverTestButton"

                    anchors.right: splitTunnelingButton.left
                    anchors.rightMargin: 4

                    y: -height - 10

                    z: 2

                    implicitWidth: 48
                    implicitHeight: 48

                    image: "qrc:/images/controls/gauge.svg"
                    imageColor: DopamineStyle.color.paleGray

                    onClicked: PageController.goToPage(PageEnum.PageServerTest)
                }

                ImageButtonType {
                    id: splitTunnelingButton
                    objectName: "splitTunnelingButton"

                    anchors.right: serverInfoButton.left
                    anchors.rightMargin: 4

                    y: -height - 10

                    z: 2

                    implicitWidth: 48
                    implicitHeight: 48

                    // The split-tunneling SVG is a two-colour badge; tinting
                    // the whole icon turns it into a solid square.
                    Image {
                        anchors.centerIn: parent

                        width: 20
                        height: 20

                        source: "qrc:/images/controls/split-tunneling.svg"
                        sourceSize: Qt.size(width * Screen.devicePixelRatio,
                                            height * Screen.devicePixelRatio)
                        fillMode: Image.PreserveAspectFit
                    }

                    onClicked: PageController.goToPage(PageEnum.PageSettingsSplitTunnelingOverview)
                }

                ImageButtonType {
                    id: serverInfoButton
                    objectName: "serverInfoButton"

                    anchors.right: parent.right

                    y: -height - 10

                    z: 2

                    implicitWidth: root.isTv ? 56 : 48
                    implicitHeight: root.isTv ? 56 : 48
                    borderFocusedWidth: root.isTv ? 3 : 1

                    image: "qrc:/images/controls/info.svg"
                    imageColor: DopamineStyle.color.paleGray

                    onClicked: root.openDefaultServerCard()
                }
            }

            AdLabel {
                id: adLabel

                Layout.fillWidth: true
                Layout.preferredHeight: adLabel.contentHeight
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                Layout.topMargin: 22
            }

        }
    }

    property bool wasConnected: ConnectionController.isConnected

    Component.onCompleted: {
        connectButton.birdPerched = ConnectionController.isConnected
    }

    function openDefaultServerCard() {
        ServersModel.processedIndex = ServersModel.defaultIndex

        if (ServersModel.getProcessedServerData("isServerFromGatewayApi")) {
            PageController.busyOn()
            let result = ApiSettingsController.getAccountInfo(false)
            PageController.busyOff()
            if (!result) {
                return
            }

            PageController.goToPage(PageEnum.PageSettingsApiServerInfo)
        } else {
            PageController.goToPage(PageEnum.PageSettingsServerInfo)
        }
    }

    function startPterodactylFlight() {
        const center = connectButton.mapToItem(root, connectButton.width / 2, connectButton.height / 2)
        pterodactyl.perchX = center.x - pterodactyl.width / 2
        pterodactyl.perchY = center.y - pterodactyl.height / 2
        pterodactylFlight.restart()
    }

    Connections {
        target: ConnectionController

        function onConnectionStateChanged() {
            const connected = ConnectionController.isConnected
            if (connected && !ConnectionController.isConnectionInProgress && !connectButton.birdPerched && !pterodactylFlight.running) {
                // settled into a real connection — fly (covers auto-select, where the
                // Connected state arrives while the traffic check is still running)
                root.startPterodactylFlight()
            } else if (!connected && root.wasConnected) {
                connectButton.birdPerched = false
                pterodactylFlight.stop()
                pterodactyl.opacity = 0
            }
            root.wasConnected = connected
        }
    }

    Image {
        id: pterodactyl

        property real perchX: 0
        property real perchY: 0

        source: "qrc:/images/pterodactyl.png"
        sourceSize: Qt.size(width * Screen.devicePixelRatio, height * Screen.devicePixelRatio)
        asynchronous: true
        cache: true
        width: 96
        height: 96
        fillMode: Image.PreserveAspectFit

        x: (root.width - width) / 2
        y: root.height
        z: 100

        opacity: 0
        visible: opacity > 0

        SequentialAnimation {
            id: pterodactylFlight

            PropertyAction { target: pterodactyl; property: "x"; value: (root.width - pterodactyl.width) / 2 }
            PropertyAction { target: pterodactyl; property: "y"; value: root.height * 0.55 }
            PropertyAction { target: pterodactyl; property: "scale"; value: 1.3 }
            PropertyAction { target: pterodactyl; property: "rotation"; value: -8 }

            ParallelAnimation {
                NumberAnimation {
                    target: pterodactyl
                    property: "x"
                    to: pterodactyl.perchX
                    duration: 1300
                    easing.type: Easing.InOutQuad
                }
                NumberAnimation {
                    target: pterodactyl
                    property: "y"
                    to: pterodactyl.perchY
                    duration: 1300
                    easing.type: Easing.InQuad
                }
                NumberAnimation {
                    target: pterodactyl
                    property: "scale"
                    to: 1.0
                    duration: 1300
                    easing.type: Easing.InOutQuad
                }

                SequentialAnimation {
                    NumberAnimation { target: pterodactyl; property: "opacity"; from: 0; to: 1; duration: 200 }
                    PauseAnimation { duration: 900 }
                    NumberAnimation { target: pterodactyl; property: "opacity"; to: 0.22; duration: 200 }
                }

                SequentialAnimation {
                    NumberAnimation { target: pterodactyl; property: "rotation"; from: -8; to: 10; duration: 350; easing.type: Easing.InOutSine }
                    NumberAnimation { target: pterodactyl; property: "rotation"; to: -6; duration: 350; easing.type: Easing.InOutSine }
                    NumberAnimation { target: pterodactyl; property: "rotation"; to: 0; duration: 300; easing.type: Easing.InOutSine }
                }
            }

            PropertyAction { target: pterodactyl; property: "opacity"; value: 0 }

            onStopped: {
                if (ConnectionController.isConnected) {
                    connectButton.birdPerched = true
                }
                pterodactyl.scale = 1
            }
        }

        SequentialAnimation {
            id: pterodactylSideTrip

            property real direction: 1

            PropertyAction { target: pterodactyl; property: "x"; value: pterodactyl.perchX }
            PropertyAction { target: pterodactyl; property: "y"; value: pterodactyl.perchY }
            PropertyAction { target: pterodactyl; property: "scale"; value: 1.0 }
            PropertyAction { target: pterodactyl; property: "rotation"; value: 0 }
            PropertyAction { target: pterodactyl; property: "opacity"; value: 1 }

            ParallelAnimation {
                // loop-the-loop: out to a random side, arc over the top to the other
                // side, then dive back into the connect button
                PathAnimation {
                    target: pterodactyl
                    duration: 1600
                    easing.type: Easing.InOutSine
                    anchorPoint: Qt.point(pterodactyl.width / 2, pterodactyl.height / 2)

                    path: Path {
                        id: tripPath

                        property real centerX: pterodactyl.perchX + pterodactyl.width / 2
                        property real centerY: pterodactyl.perchY + pterodactyl.height / 2
                        property real dir: pterodactylSideTrip.direction

                        startX: centerX
                        startY: centerY

                        PathQuad {
                            x: tripPath.centerX + tripPath.dir * root.width * 0.45
                            y: tripPath.centerY - root.height * 0.16
                            controlX: tripPath.centerX + tripPath.dir * root.width * 0.3
                            controlY: tripPath.centerY - root.height * 0.02
                        }

                        PathCubic {
                            x: tripPath.centerX - tripPath.dir * root.width * 0.2
                            y: tripPath.centerY - root.height * 0.34
                            control1X: tripPath.centerX + tripPath.dir * root.width * 0.5
                            control1Y: tripPath.centerY - root.height * 0.4
                            control2X: tripPath.centerX - tripPath.dir * root.width * 0.12
                            control2Y: tripPath.centerY - root.height * 0.45
                        }

                        PathQuad {
                            x: tripPath.centerX
                            y: tripPath.centerY
                            controlX: tripPath.centerX - tripPath.dir * root.width * 0.25
                            controlY: tripPath.centerY - root.height * 0.12
                        }
                    }
                }

                SequentialAnimation {
                    NumberAnimation { target: pterodactyl; property: "rotation"; from: 0; to: pterodactylSideTrip.direction * 18; duration: 500; easing.type: Easing.InOutSine }
                    NumberAnimation { target: pterodactyl; property: "rotation"; to: -pterodactylSideTrip.direction * 10; duration: 600; easing.type: Easing.InOutSine }
                    NumberAnimation { target: pterodactyl; property: "rotation"; to: 0; duration: 500; easing.type: Easing.InOutSine }
                }
            }

            PropertyAction { target: pterodactyl; property: "opacity"; value: 0 }

            onStarted: {
                connectButton.birdPerched = false
            }

            onStopped: {
                if (ConnectionController.isConnected) {
                    connectButton.birdPerched = true
                }
            }
        }
    }

    Connections {
        target: PageController

        function onShakeDetected() {
            // defer out of the signal delivery path
            Qt.callLater(root.startPterodactylSideTrip)
        }
    }

    function startPterodactylSideTrip() {
        if (!ConnectionController.isConnected || pterodactylFlight.running || pterodactylSideTrip.running) {
            return
        }
        const center = connectButton.mapToItem(root, connectButton.width / 2, connectButton.height / 2)
        pterodactyl.perchX = center.x - pterodactyl.width / 2
        pterodactyl.perchY = center.y - pterodactyl.height / 2
        pterodactylSideTrip.direction = Math.random() < 0.5 ? -1 : 1
        pterodactylSideTrip.restart()
    }
}

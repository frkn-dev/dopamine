import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

import PageEnum 1.0
import Style 1.0

import "./"
import "../Controls2"
import "../Controls2/TextTypes"
import "../Config"

PageType {
    id: root

    ListViewType {
        id: listView

        anchors.fill: parent

        header: ColumnLayout {
            width: listView.width

            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 20 + SettingsController.safeAreaTopMargin

                spacing: 0

                BackButtonType {
                    id: backButton
                }

                BaseHeaderType {
                    id: header
                    Layout.fillWidth: true
                    Layout.bottomMargin: 16
                    Layout.rightMargin: 16
                    Layout.leftMargin: 16

                    headerText: qsTr("Settings")
                }
            }
        }

        model: settingsEntries

        delegate: ColumnLayout {
            width: listView.width

            spacing: 0

            LabelWithButtonType {
                Layout.fillWidth: true

                visible: isVisible

                text: title
                rightImageSource: "qrc:/images/controls/chevron-right.svg"
                leftImageSource: leftImagePath

                clickedFunction: clickedHandler
            }

            DividerType {
                visible: isVisible
            }
        }

        footer: ColumnLayout {
            width: listView.width

            LabelWithButtonType {
                id: close

                visible: GC.isDesktop()
                Layout.fillWidth: true

                text: qsTr("Close application")
                leftImageSource: "qrc:/images/controls/x-circle.svg"
                isLeftImageHoverEnabled: false

                clickedFunction: function() {
                    PageController.closeApplication()
                }
            }

            DividerType {
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                visible: GC.isDesktop()
            }

            Text {
                Layout.alignment: Qt.AlignHCenter
                Layout.topMargin: 12
                Layout.bottomMargin: 16

                text: "v" + SettingsController.getAppVersion().split(" ")[0]
                color: DopamineStyle.color.mutedGray
                font.pixelSize: 13
                font.family: "IBM Plex Mono"
            }
        }
    }

    // Order is the owner's: what the app is, how it connects, what it does not
    // tunnel, then what support asks for. Account entries (subscription, invite)
    // follow the tunnel ones because they are visited far less often, and the
    // explainer/support pair closes the list.
    property list<QtObject> settingsEntries: [
        application,
        connection,
        splitTunneling,
        diagnostics,
        subscriptions,
        referral,
        howItWorks,
        support,
        about,
        devConsole
    ]

    QtObject {
        id: splitTunneling

        property string title: qsTr("Split tunneling")
        readonly property string leftImagePath: "qrc:/images/controls/split-tunneling.svg"
        property bool isVisible: true
        readonly property var clickedHandler: function() {
            PageController.goToPage(PageEnum.PageSettingsSplitTunnelingOverview)
        }
    }

    QtObject {
        id: support

        property string title: qsTr("Support")
        readonly property string leftImagePath: "qrc:/images/controls/info.svg"
        property bool isVisible: true
        readonly property var clickedHandler: function() {
            PageController.goToPage(PageEnum.PageSettingsApiSupport)
        }
    }

    QtObject {
        id: connection

        property string title: qsTr("Connection")
        readonly property string leftImagePath: "qrc:/images/controls/radio.svg"
        // DNS override lives here on every platform; LAN routing and KillSwitch
        // stay desktop-only, app split tunneling is Windows/Android-only.
        property bool isVisible: true
        readonly property var clickedHandler: function() {
            PageController.goToPage(PageEnum.PageSettingsConnection)
        }
    }

    QtObject {
        id: subscriptions

        // Every subscription of this device, even when there is only one:
        // ids, share codes and the plan state live here, not on the server card.
        property string title: qsTr("Subscription")
        readonly property string leftImagePath: "qrc:/images/controls/tag.svg"
        property bool isVisible: true
        readonly property var clickedHandler: function() {
            PageController.goToPage(PageEnum.PageSettingsSubscriptions)
        }
    }

    QtObject {
        id: referral

        // Invite screen: code, link and QR in one place. Sits next to the other
        // subscription entries because it is about the account, not the tunnel.
        property string title: qsTr("Invite a friend")
        readonly property string leftImagePath: "qrc:/images/controls/share-2.svg"
        property bool isVisible: true
        readonly property var clickedHandler: function() {
            PageController.goToPage(PageEnum.PageSettingsReferral)
        }
    }

    QtObject {
        id: application

        property string title: qsTr("Application")
        readonly property string leftImagePath: "qrc:/images/controls/app.svg"
        property bool isVisible: true
        readonly property var clickedHandler: function() {
            PageController.goToPage(PageEnum.PageSettingsApplication)
        }
    }

    QtObject {
        id: howItWorks

        // Explainer, not a setting: the user picks the entry server, the app
        // decides the exit. Lives in the top-level list so it is one tap away.
        property string title: qsTr("How it works")
        readonly property string leftImagePath: "qrc:/images/controls/help-circle.svg"
        property bool isVisible: true
        readonly property var clickedHandler: function() {
            PageController.goToPage(PageEnum.PageHowItWorks)
        }
    }

    QtObject {
        id: diagnostics

        // Diagnostics is the screen support asks about first (subscription id,
        // telemetry, reports); it used to sit two taps deep under Application.
        property string title: qsTr("Diagnostics")
        readonly property string leftImagePath: "qrc:/images/controls/gauge.svg"
        property bool isVisible: true
        readonly property var clickedHandler: function() {
            PageController.goToPage(PageEnum.PageSettingsLogging)
        }
    }

    QtObject {
        id: about

        property string title: qsTr("About FRKN Dopamine")
        readonly property string leftImagePath: "qrc:/images/controls/app.svg"
        property bool isVisible: true
        readonly property var clickedHandler: function() {
            Qt.openUrlExternally("https://frkn.org/dopamine")
        }
    }

    QtObject {
        id: devConsole

        property string title: qsTr("Dev console")
        readonly property string leftImagePath: "qrc:/images/controls/bug.svg"
        property bool isVisible: SettingsController.isDevModeEnabled
        readonly property var clickedHandler: function() {
            PageController.goToPage(PageEnum.PageDevMenu)
        }
    }
}

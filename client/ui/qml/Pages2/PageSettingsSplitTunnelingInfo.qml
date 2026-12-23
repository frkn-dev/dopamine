import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import PageEnum 1.0
import Style 1.0

import "./"
import "../Controls2"
import "../Controls2/TextTypes"
import "../Config"
import "../Components"

PageType {
    id: root

    BackButtonType {
        id: backButton

        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.topMargin: 20 + SettingsController.safeAreaTopMargin
    }

    ListViewType {
        id: listView

        anchors.top: backButton.bottom
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right

        ScrollBar.vertical: ScrollBarType { policy: ScrollBar.AlwaysOn }

        header: ColumnLayout {
            width: listView.width

            BaseHeaderType {
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                Layout.bottomMargin: 16

                headerText: qsTr("How split tunneling works")
            }
        }

        model: 1

        delegate: ColumnLayout {
            width: listView.width
            spacing: 16

            // 1. The two directions.
            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                Header2TextType {
                    Layout.fillWidth: true
                    text: qsTr("Two directions")
                }

                ParagraphTextType {
                    Layout.fillWidth: true
                    text: qsTr("Choose where traffic goes. \u00ABOnly selected through VPN\u00BB sends the services you tick into the tunnel and lets everything else go directly. \u00ABEverything through VPN except selected\u00BB does the opposite: the tunnel carries all traffic, and the ticked services bypass it.")
                }
            }

            // 2. What a preset is.
            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                Header2TextType {
                    Layout.fillWidth: true
                    text: qsTr("Presets are services")
                }

                ParagraphTextType {
                    Layout.fillWidth: true
                    text: qsTr("A preset is a ready-made list of domains for one service. A ticked preset follows the direction above, so the same \u00ABGemini + Google services\u00BB preset can either pull Google into the tunnel or push it around it.")
                }
            }

            // 3. Matching by name.
            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                Header2TextType {
                    Layout.fillWidth: true
                    text: qsTr("Routing is decided by domain name")
                }

                ParagraphTextType {
                    Layout.fillWidth: true
                    text: qsTr("The client reads DNS queries and compares the requested name with the preset by suffix, so a preset entry example.com also covers api.example.com and www.example.com. Addresses of services hosted on content networks are added to the tunnel as they are resolved.")
                }
            }

            // 4. Limits.
            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                Header2TextType {
                    Layout.fillWidth: true
                    text: qsTr("What is not covered")
                }

                ParagraphTextType {
                    Layout.fillWidth: true
                    text: qsTr("Traffic over IPv6, applications that resolve names through their own encrypted DNS (DoH/DoT), and addresses an application cached before you connected can still go around the tunnel. This is why a service occasionally has to be reopened or the connection restarted.")
                }
            }

            // 5. Practical advice.
            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                Header2TextType {
                    Layout.fillWidth: true
                    text: qsTr("If a service does not open")
                }

                ParagraphTextType {
                    Layout.fillWidth: true
                    text: qsTr("Reconnect: the preset list is refreshed when the app starts and when the tunnel comes up, so a service added on the server appears after a restart rather than in the middle of a session.")
                }
            }

            Item { Layout.fillWidth: true; Layout.preferredHeight: 16 }
        }
    }
}

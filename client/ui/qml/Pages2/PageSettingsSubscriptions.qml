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

    // What a grant line says: its term (if any) and its package balance (if
    // any). A subscription can hold several grants — a Standard term, a Super
    // Duper package, a premium slot — and each is its own line.
    function grantDetail(grant) {
        var parts = []

        if (grant.expiresText && grant.expiresText !== "") {
            parts.push(grant.expired
                       ? qsTr("until %1 · expired").arg(grant.expiresText)
                       : qsTr("until %1").arg(grant.expiresText))
        }
        if (grant.hasTraffic) {
            parts.push(qsTr("%1 of %2 used").arg(grant.usedText).arg(grant.limitText))
            if (grant.remainingText && grant.remainingText !== "") {
                parts.push(qsTr("%1 left").arg(grant.remainingText))
            }
        }
        return parts.join(" · ")
    }

    function grantTitle(grant) {
        if (!grant.planTitle || grant.planTitle === "" || grant.planTitle === "Доступ") {
            return qsTr("Access")
        }
        return grant.planTitle
    }

    Component.onCompleted: function() {
        // Force a fresh read: the list may hold rows of a subscription that
        // was replaced since the last visit, and the copy button then hands
        // out the old id.
        SubscriptionsInfoController.refresh()
    }

    BusyIndicatorType {
        id: busyIndicator

        visible: SubscriptionsInfoController.busy

        // A hung subscription used to leave this modal spinner up with no way
        // out — the page then read as a frozen app.
        cancelText: qsTr("Cancel")
        onCanceled: SubscriptionsInfoController.cancel()
    }

    ListViewType {
        id: listView

        anchors.fill: parent
        anchors.topMargin: 20 + SettingsController.safeAreaTopMargin
        anchors.bottomMargin: addSubscriptionBar.height + 24

        model: SubscriptionsInfoController.subscriptions

        header: ColumnLayout {
            width: listView.width

            BackButtonType {
                id: backButton
            }

            BaseHeaderType {
                id: header

                Layout.fillWidth: true
                Layout.rightMargin: 16
                Layout.leftMargin: 16

                headerText: qsTr("Subscription")
                descriptionText: qsTr("Every subscription this device is linked to")
            }

            Text {
                Layout.fillWidth: true
                Layout.topMargin: 24
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                visible: !SubscriptionsInfoController.busy && listView.count === 0

                text: qsTr("No subscriptions found on this device")
                color: DopamineStyle.color.mutedGray
                font.pixelSize: 15
                wrapMode: Text.WordWrap
            }
        }

        delegate: ColumnLayout {
            width: listView.width
            spacing: 0

            // One card per subscription: its id, its grants and the remove
            // action belong together, and the gap between cards is what tells
            // one subscription from another at a glance.
            Rectangle {
                id: card

                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                Layout.topMargin: 10
                Layout.bottomMargin: 10

                implicitHeight: cardContent.implicitHeight
                radius: 16

                color: DopamineStyle.color.onyxBlack
                border.color: DopamineStyle.color.slateGray
                border.width: 1

                ColumnLayout {
                    id: cardContent

                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top

                    spacing: 0

                    // Subscription id: the whole thing is what support asks for,
                    // so a tap copies it instead of truncating it in the UI.
                    LabelWithButtonType {
                        Layout.fillWidth: true

                        text: qsTr("Subscription ID")
                        descriptionText: modelData.id
                        descriptionOnTop: true

                        rightImageSource: "qrc:/images/controls/copy.svg"

                        clickedFunction: function() {
                            SubscriptionsInfoController.copyToClipboard(modelData.id)
                            PageController.showNotificationMessage(qsTr("Copied"))
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 0

                        visible: modelData.code !== ""

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.leftMargin: 16
                            Layout.rightMargin: 16
                            height: 1
                            color: DopamineStyle.color.slateGray
                        }

                        LabelWithButtonType {
                            Layout.fillWidth: true

                            text: qsTr("Short code")
                            descriptionText: modelData.code
                            descriptionOnTop: true

                            rightImageSource: "qrc:/images/controls/copy.svg"

                            clickedFunction: function() {
                                SubscriptionsInfoController.copyToClipboard(modelData.code)
                                PageController.showNotificationMessage(qsTr("Copied"))
                            }
                        }
                    }

                    // Grants: each plan of this subscription on its own line —
                    // its term and its package balance, never the flattened
                    // legacy row numbers (they read «1.2 GB / 1 GB» for an
                    // unlimited Standard and «0 MB left» on a fresh month).
                    Repeater {
                        model: modelData.grants

                        delegate: ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 0

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.leftMargin: 16
                                Layout.rightMargin: 16
                                height: 1
                                color: DopamineStyle.color.slateGray
                            }

                            Text {
                                Layout.fillWidth: true
                                Layout.leftMargin: 16
                                Layout.rightMargin: 16
                                Layout.topMargin: 14

                                text: root.grantTitle(modelData)

                                color: DopamineStyle.color.paleGray
                                font.pixelSize: 16
                                font.weight: 600
                                elide: Text.ElideRight
                                wrapMode: Text.NoWrap
                            }

                            Text {
                                Layout.fillWidth: true
                                Layout.leftMargin: 16
                                Layout.rightMargin: 16
                                Layout.topMargin: 2
                                Layout.bottomMargin: 14

                                visible: text !== ""

                                text: root.grantDetail(modelData)

                                color: modelData.expired
                                       ? DopamineStyle.color.richBrown
                                       : DopamineStyle.color.mutedGray
                                font.pixelSize: 13
                                lineHeight: 1.2
                                wrapMode: Text.WordWrap
                            }
                        }
                    }

                    // Remove from this device: the same action as «Delete» in
                    // the servers list filter — tunnels are released on the api,
                    // the subscription itself stays on the account.
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.leftMargin: 16
                        Layout.rightMargin: 16
                        height: 1
                        color: DopamineStyle.color.slateGray
                    }

                    LabelWithButtonType {
                        Layout.fillWidth: true

                        text: qsTr("Remove from this device")
                        textColor: DopamineStyle.color.vibrantRed
                        descriptionText: qsTr("Its servers leave this device and their tunnels are released; the subscription itself stays on the account")
                        descriptionOnTop: true

                        clickedFunction: function() {
                            showQuestionDrawer(qsTr("Remove this subscription from the device?"),
                                               qsTr("Servers of this subscription are removed from this device and their tunnels are released on the server. Nothing happens to the subscription itself."),
                                               qsTr("Remove"),
                                               qsTr("Cancel"),
                                               function() {
                                                   PeersImportController.forgetSubscription(modelData.id)
                                                   SubscriptionsInfoController.removeSubscription(modelData.id)
                                               },
                                               function() {})
                        }
                    }
                }
            }
        }
    }

    // Adding another subscription is a first-class action on this page: the
    // same key/link/config entry screen the "+" on the connections list opens.
    Rectangle {
        id: addSubscriptionBar

        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom

        height: addSubscriptionButton.implicitHeight + 48 + SettingsController.safeAreaBottomMargin

        color: DopamineStyle.color.midnightBlack

        BasicButtonType {
            id: addSubscriptionButton

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.leftMargin: 16
            anchors.rightMargin: 16
            anchors.bottomMargin: 24 + SettingsController.safeAreaBottomMargin

            text: qsTr("Add subscription")

            clickedFunc: function() {
                PageController.goToPage(PageEnum.PageSetupWizardConfigSource)
            }
        }
    }
}

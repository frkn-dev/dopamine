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

    // The controller derives the code from the subscription id and asks the
    // backend how much has been earned; this page only shows it and offers the
    // three ways to hand it over: share sheet, link, QR.
    Component.onCompleted: {
        ApiConfigsController.fetchReferralStatus()
    }

    Connections {
        target: ApiConfigsController

        function onReferralChanged() {
            // Properties are bound into the widgets below; nothing to pull here.
        }
    }

    ListViewType {
        id: listView

        anchors.fill: parent
        anchors.bottomMargin: 24

        model: 1

        header: ColumnLayout {
            width: listView.width

            spacing: 0

            BackButtonType {
                id: backButton

                Layout.topMargin: 20 + SettingsController.safeAreaTopMargin
            }

            BaseHeaderType {
                id: header

                Layout.fillWidth: true
                Layout.rightMargin: 16
                Layout.leftMargin: 16

                headerText: qsTr("Invite a friend")
                descriptionText: qsTr("Your friend pays for any subscription through your link — you both get 5 GB of Super Duper. There is no limit on how many friends.")
            }

            // QR first: the whole point is showing it to someone standing next
            // to you, so it sits above the fold on a phone.
            Rectangle {
                Layout.preferredWidth: Math.min(Math.min(root.width - 32, root.height * 0.42), 300)
                Layout.preferredHeight: Layout.preferredWidth
                Layout.alignment: Qt.AlignHCenter
                Layout.topMargin: 20

                visible: ApiConfigsController.referralQrImage !== ""
                color: "white"
                radius: 12

                Image {
                    anchors.fill: parent
                    anchors.margins: 8
                    smooth: false
                    fillMode: Image.PreserveAspectFit
                    sourceSize.width: parent.width
                    sourceSize.height: parent.height
                    source: ApiConfigsController.referralQrImage
                }
            }

            ParagraphTextType {
                Layout.fillWidth: true
                Layout.topMargin: 12
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                horizontalAlignment: Text.AlignHCenter

                visible: ApiConfigsController.referralQrImage !== ""
                color: DopamineStyle.color.mutedGray
                text: qsTr("Point a phone camera at the code — checkout opens with your code already applied")
            }

            // Earned so far. Hidden until the backend answers, so an empty row
            // never looks like "zero friends" when the request is still running.
            ListItemTitleType {
                Layout.fillWidth: true
                Layout.topMargin: 24
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                visible: ApiConfigsController.referralInvited > 0
                text: qsTr("Paid through your link: %1 · credited: %2 GB")
                          .arg(ApiConfigsController.referralInvited)
                          .arg(ApiConfigsController.referralGrantedGib)
            }

            // A trial earns nothing: say why rather than showing a dead link.
            CaptionTextType {
                Layout.fillWidth: true
                Layout.topMargin: 16
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                visible: !ApiConfigsController.referralEligible
                         && ApiConfigsController.referralReason !== ""
                color: DopamineStyle.color.mutedGray
                text: ApiConfigsController.referralReason === "no_subscription"
                      ? qsTr("Add a subscription first — only a paid subscription can invite.")
                      : qsTr("You cannot invite yet: a trial earns no bonuses. Buy any subscription and the link starts working.")
            }

            ListItemTitleType {
                Layout.fillWidth: true
                Layout.topMargin: 24
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                text: qsTr("Your referral code")
            }

            LabelWithButtonType {
                Layout.fillWidth: true
                Layout.topMargin: 4

                visible: ApiConfigsController.referralCode !== ""
                text: ApiConfigsController.referralCode
                rightImageSource: "qrc:/images/controls/copy.svg"

                clickedFunction: function() {
                    ApiConfigsController.copyReferralCode()
                    PageController.showNotificationMessage(qsTr("Copied"))
                }
            }

            ListItemTitleType {
                Layout.fillWidth: true
                Layout.topMargin: 16
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                text: qsTr("Your link")
            }

            LabelWithButtonType {
                Layout.fillWidth: true
                Layout.topMargin: 4

                visible: ApiConfigsController.referralLink !== ""
                text: ApiConfigsController.referralLink
                rightImageSource: "qrc:/images/controls/copy.svg"

                clickedFunction: function() {
                    ApiConfigsController.copyReferralLink()
                    PageController.showNotificationMessage(qsTr("Copied"))
                }
            }

            BasicButtonType {
                Layout.fillWidth: true
                Layout.topMargin: 20
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                visible: ApiConfigsController.referralLink !== ""
                text: qsTr("Share with a friend")
                leftImageSource: "qrc:/images/controls/share-2.svg"

                clickedFunc: function() {
                    ApiConfigsController.shareReferralLink()
                    PageController.showNotificationMessage(qsTr("Link copied"))
                }
            }

            // How the bonus lands, in the same words the cabinet uses, so the
            // two surfaces cannot describe the deal differently.
            CaptionTextType {
                Layout.fillWidth: true
                Layout.topMargin: 24
                Layout.bottomMargin: 24
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                color: DopamineStyle.color.mutedGray
                text: qsTr("One bonus per friend, after their first payment. Gigabytes are added to Super Duper and spent like ordinary traffic.")
            }
        }

        delegate: Item {}
    }
}

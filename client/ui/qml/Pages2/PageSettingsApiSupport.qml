import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import SortFilterProxyModel 0.2

import PageEnum 1.0
import Style 1.0

import "./"
import "../Controls2"
import "../Controls2/TextTypes"
import "../Config"
import "../Components"

PageType {
    id: root

    QtObject {
        id: telegram

        // Бэкенд может отдать "@name", "name", "t.me/name" или полный URL —
        // нормализуем, иначе в ссылке получалось t.me дважды (t.me/t.me/name).
        readonly property string handle: {
            var raw = ("" + ApiAccountInfoModel.getTelegramBotLink()).trim()
            raw = raw.replace(/^https?:\/\//i, "")
            raw = raw.replace(/^t\.me\//i, "")
            raw = raw.replace(/^@/, "")
            raw = raw.replace(/\/+$/, "")
            if (raw.toLowerCase() === "frkn_org") {
                return "frkn_support"
            }
            return raw !== "" ? raw : "frkn_support"
        }
        readonly property string title: qsTr("Telegram")
        readonly property string description: "@" + handle
        readonly property string link: "https://t.me/" + handle
    }

    QtObject {
        id: techSupport

        readonly property string title: qsTr("Email")
        readonly property string description: ApiAccountInfoModel.getEmailLink()
        readonly property string link: "mailto:" + ApiAccountInfoModel.getEmailLink()
    }

    QtObject {
        id: paymentSupport

        readonly property string title: qsTr("Email Billing & Orders")
        readonly property string description: ApiAccountInfoModel.getBillingEmailLink()
        readonly property string link: "mailto:" + ApiAccountInfoModel.getBillingEmailLink()
    }

    QtObject {
        id: site

        readonly property string title: qsTr("Website")
        readonly property string description: ApiAccountInfoModel.getSiteLink()
        readonly property string link: ApiAccountInfoModel.getFullSiteLink()
    }

    property list<QtObject> supportModel: [
        telegram,
        techSupport,
        paymentSupport,
        site
    ]

    // iOS does not resize the window when the keyboard appears — it draws the
    // keyboard over the app. A button placed at the end of this list therefore
    // ended up underneath the keyboard, with no way to dismiss it: the form
    // could not be submitted at all. `keyboardRectangle` is in window
    // coordinates and the iOS platform plugin does report it.
    // The send bar lives outside the ListView, so it cannot reach the form
    // widgets by id (a footer delegate has its own scope). The field mirrors
    // its text and the switch mirrors its state here.
    property string draftText: ""
    property string draftContact: ""
    property bool attachReport: true

    readonly property int keyboardInset: {
        if (!Qt.inputMethod.visible) {
            return 0
        }
        var h = Qt.inputMethod.keyboardRectangle.height
        // A platform that reports an empty rect while the keyboard is up would
        // leave the send bar underneath it again, so fall back to a height that
        // is at least tall enough for the soft keyboards we ship on.
        return h > 0 ? h : 300
    }

    onKeyboardInsetChanged: {
        console.log("[SUPPORT] keyboardInset", keyboardInset)
        if (sendBar) {
            console.log("[SUPPORT] sendBar bottom", sendBar.y + sendBar.height,
                        "window", height, "keyboard top", height - keyboardInset)
        }
    }

    Component.onCompleted: console.log("[SUPPORT] page ready")

    ListViewType {
        id: listView

        anchors.fill: parent
        anchors.topMargin: 20 + SettingsController.safeAreaTopMargin
        // Stop above the pinned send bar, which itself rides above the keyboard.
        anchors.bottomMargin: 24 + sendBar.height + root.keyboardInset

        model: supportModel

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

                headerText: qsTr("Support")
                descriptionText: qsTr("Our technical support specialists are available to assist you at any time")
            }
        }

        delegate: ColumnLayout {
            width: listView.width

            LabelWithButtonType {
                Layout.fillWidth: true
                visible: link !== ""
                text: title
                descriptionText: description
                rightImageSource: "qrc:/images/controls/external-link.svg"
                clickedFunction: function() {
                    Qt.openUrlExternally(link)
                }
            }
            DividerType {}
        }


        footer: ColumnLayout {
            width: listView.width

            // --- Обратная связь из приложения ---
            // Раньше единственным путём был mailto: — на устройстве без почты
            // юзер оставался ни с чем. Теперь текст уходит с gateway.
            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                Layout.topMargin: 16
                spacing: 8

                Text {
                    Layout.fillWidth: true
                    text: qsTr("Write to us")
                    color: DopamineStyle.color.paleGray
                    font.pixelSize: 16
                    wrapMode: Text.WordWrap
                }

                // Обратный контакт: обязателен, иначе сообщение в канале
                // поддержки анонимно. Одно поле — email или @telegram.
                TextFieldWithHeaderType {
                    id: feedbackContact

                    Layout.fillWidth: true

                    headerText: qsTr("Contact")
                    placeholderText: qsTr("email or @telegram")

                    onInputTextChanged: root.draftContact = inputText
                }

                TextAreaType {
                    id: feedbackText

                    Layout.fillWidth: true
                    Layout.preferredHeight: 110

                    placeholderText: qsTr("What went wrong?")

                    // Mirrored to the root: the send button is outside this
                    // delegate's scope and cannot read the field directly.
                    onTextAreaTextChanged: root.draftText = feedbackText.textAreaText
                }

                // The field must be visible above the keyboard once it opens:
                // the list is the only thing that scrolls, and the footer with
                // the form is its last item.
                Connections {
                    target: feedbackText.textArea

                    function onActiveFocusChanged() {
                        if (feedbackText.textArea.activeFocus) {
                            listView.positionViewAtEnd()
                        }
                    }
                }

                SwitcherType {
                    id: attachReportSwitcher

                    Layout.fillWidth: true

                    text: qsTr("Attach connection report")
                    descriptionText: qsTr("Adds diagnostics: your addresses, handshake results, MTU and config. " +
                                          "No browsing history, no traffic contents.")

                    checked: root.attachReport
                    onCheckedChanged: root.attachReport = checked
                }
            }

            DividerType {}

            LabelWithButtonType {
                id: supportUuid
                Layout.fillWidth: true

                text: qsTr("Support tag")
                descriptionText: SettingsController.getInstallationUuid()

                descriptionOnTop: true

                rightImageSource: "qrc:/images/controls/copy.svg"
                rightImageColor: DopamineStyle.color.paleGray

                clickedFunction: function() {
                    GC.copyToClipBoard(descriptionText)
                    PageController.showNotificationMessage(qsTr("Copied"))
                    if (!GC.isMobile()) {
                        this.rightButton.forceActiveFocus()
                    }
                }
            }
        }

        // Send lives in a bar of its own. As the last row of the scrollable
        // list it sat exactly where the keyboard is drawn, and the form could
        // not be submitted. The bar is pinned to the bottom and lifts by
        // `keyboardInset`, so it stays visible and tappable above the keyboard;
        // while the keyboard is up a "Done" button next to it is the way out
        // without sending.
        Rectangle {
            id: sendBar

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.bottomMargin: root.keyboardInset

            // Above the keyboard the home-indicator strip is hidden behind it,
            // so the safe-area padding would only push the buttons further up.
            height: sendColumn.implicitHeight + (root.keyboardInset > 0 ? 16 : 16 + SettingsController.safeAreaBottomMargin)

            color: DopamineStyle.color.midnightBlack

            ColumnLayout {
                id: sendColumn

                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: 16
                anchors.rightMargin: 16
                spacing: 6

                // The outcome of the last attempt belongs here, next to the
                // button that caused it: as the last row of the scrollable list
                // it was off screen exactly when the user needed it, which read
                // as "nothing happened at all".
                Text {
                    Layout.fillWidth: true
                    visible: ConnectionReportController.feedbackMessage !== ""
                    text: ConnectionReportController.feedbackMessage
                    color: ConnectionReportController.feedbackState === "error"
                           ? DopamineStyle.color.goldenApricot : DopamineStyle.color.mutedGray
                    font.pixelSize: 13
                    wrapMode: Text.WordWrap
                    horizontalAlignment: Text.AlignHCenter
                }

                RowLayout {
                    id: sendRow

                    Layout.fillWidth: true
                    spacing: 8

                    BasicButtonType {
                        id: doneButton

                        Layout.fillWidth: true
                        Layout.preferredHeight: 40

                        visible: Qt.inputMethod.visible

                        text: qsTr("Done")

                        clickedFunc: function() {
                            Qt.inputMethod.hide()
                        }
                    }

                    BasicButtonType {
                        id: sendFeedbackButton

                        Layout.fillWidth: true
                        Layout.preferredHeight: 40

                        defaultColor: DopamineStyle.color.richBrown
                        hoveredColor: DopamineStyle.color.deepBrown
                        pressedColor: DopamineStyle.color.deepBrown
                        disabledColor: DopamineStyle.color.charcoalGray
                        textColor: DopamineStyle.color.paleGray
                        borderWidth: 0

                        text: ConnectionReportController.feedbackState === "sending"
                              ? qsTr("Sending…") : qsTr("Send feedback")
                        // Контакт обязателен: без него кнопка неактивна, а
                        // рядом стоит подсказка (см. feedbackMessage).
                        enabled: ConnectionReportController.feedbackState !== "sending"
                                 && root.draftContact.trim() !== ""

                        onClicked: {
                            Qt.inputMethod.hide()
                            ConnectionReportController.sendFeedback(root.draftText, root.draftContact,
                                                                    root.attachReport)
                        }
                    }
                }
            }
        }

        Connections {
            target: ConnectionReportController

            function onReportChanged() {
                // Скан в буфер не копируем: это сотни строк, его место — на сервере.
                if (ConnectionReportController.hasReport && !ConnectionReportController.hasScan) {
                    GC.copyToClipBoard(ConnectionReportController.reportText)
                    PageController.showNotificationMessage(qsTr("Report copied — paste it into the support chat"))
                }
            }
        }
    }
}

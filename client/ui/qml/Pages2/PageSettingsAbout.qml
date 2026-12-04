import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import AppUpdate 1.0
import PageEnum 1.0
import Style 1.0

import "./"
import "../Controls2"
import "../Config"
import "../Controls2/TextTypes"
import "../Components"

PageType {
    id: root

    // Скролл сбрасываем при открытии страницы, а не по фокусу кнопки «назад»:
    // фокус переезжает во время обычных свайпов, и список возвращало наверх.
    onVisibleChanged: {
        if (visible) {
            listView.positionViewAtBeginning()
        }
    }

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
        anchors.right: parent.right
        anchors.left: parent.left

        header: ColumnLayout {
            width: listView.width

            Image {
                id: image
                source: "qrc:/images/dopamineBigLogo.png"
                // 1024x1024 source decoded to ~4 MB for a 291x224 slot.
                sourceSize: Qt.size(320 * Screen.devicePixelRatio, 246 * Screen.devicePixelRatio)

                Layout.alignment: Qt.AlignCenter
                Layout.topMargin: 16
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                Layout.preferredWidth: 291
                Layout.preferredHeight: 224
            }

            Header2TextType {
                Layout.fillWidth: true
                Layout.topMargin: 16
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                text: qsTr("Support FRKN")
                horizontalAlignment: Text.AlignHCenter
            }

            ParagraphTextType {
                Layout.fillWidth: true
                Layout.topMargin: 16
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                horizontalAlignment: Text.AlignHCenter

                height: 20
                font.pixelSize: 14

                text: qsTr("Dopamine is a free and open-source application by FRKN. You can support the developers if you like it.")
                color: DopamineStyle.color.paleGray
            }

            ParagraphTextType {
                Layout.fillWidth: true
                Layout.topMargin: 32
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                text: qsTr("Contacts")
            }
        }

        model: contacts

        delegate: ColumnLayout {
            width: listView.width

            LabelWithButtonType {
                Layout.fillWidth: true
                Layout.topMargin: 6

                text: title
                descriptionText: description
                leftImageSource: imageSource

                clickedFunction: handler
            }

            DividerType {}

        }

        footer: ColumnLayout {
            width: listView.width

            CaptionTextType {
                Layout.fillWidth: true
                Layout.topMargin: 40

                horizontalAlignment: Text.AlignHCenter

                text: qsTr("Software version: %1").arg(SettingsController.getAppVersion())
                color: DopamineStyle.color.mutedGray

                MouseArea {
                    property int clickCount: 0
                    anchors.fill: parent
                    onClicked: {
                        if (clickCount > 10) {
                            SettingsController.enableDevMode()
                        } else {
                            clickCount++
                        }
                    }
                }
            }

            CaptionTextType {
                id: updateStatus

                Layout.fillWidth: true
                Layout.topMargin: 12
                Layout.leftMargin: 16
                Layout.rightMargin: 16

                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                visible: text !== ""
                color: AppUpdateController.state === AppUpdate.Error
                       ? DopamineStyle.color.goldenApricot
                       : DopamineStyle.color.mutedGray

                text: {
                    if (!AppUpdateController.supported)
                        return ""
                    if (AppUpdateController.state === AppUpdate.Error)
                        return AppUpdateController.errorMessage
                    if (AppUpdateController.state === AppUpdate.UpToDate)
                        return qsTr("You are up to date")
                    if (AppUpdateController.state === AppUpdate.UpdateAvailable)
                        return AppUpdateController.releaseNotes
                    return ""
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.leftMargin: 48
                Layout.rightMargin: 48
                Layout.topMargin: 8
                Layout.preferredHeight: 4
                radius: 2
                visible: AppUpdateController.state === AppUpdate.Downloading && AppUpdateController.progress >= 0
                color: DopamineStyle.color.charcoalGray

                Rectangle {
                    width: parent.width * AppUpdateController.progress
                    height: parent.height
                    radius: 2
                    color: DopamineStyle.color.goldenApricot
                }
            }

            BasicButtonType {
                id: checkUpdatesButton

                Layout.alignment: Qt.AlignHCenter
                Layout.topMargin: 8
                Layout.bottomMargin: 16
                implicitHeight: 32

                enabled: AppUpdateController.state !== AppUpdate.Checking
                         && AppUpdateController.state !== AppUpdate.Downloading
                         && AppUpdateController.state !== AppUpdate.Installing

                defaultColor: DopamineStyle.color.transparent
                hoveredColor: DopamineStyle.color.translucentWhite
                pressedColor: DopamineStyle.color.sheerWhite
                disabledColor: DopamineStyle.color.mutedGray
                textColor: DopamineStyle.color.goldenApricot

                text: {
                    if (!AppUpdateController.supported)
                        return qsTr("Check for updates")
                    switch (AppUpdateController.state) {
                    case AppUpdate.Checking:
                        return qsTr("Checking for updates...")
                    case AppUpdate.UpdateAvailable:
                        return qsTr("Update to %1").arg(AppUpdateController.latestVersion)
                    case AppUpdate.Downloading:
                        if (AppUpdateController.progress < 0)
                            return qsTr("Downloading...")
                        return qsTr("Downloading %1%").arg(Math.round(AppUpdateController.progress * 100))
                    case AppUpdate.Installing:
                        return qsTr("Installing update...")
                    default:
                        return qsTr("Check for updates")
                    }
                }

                clickedFunc: function() {
                    if (!AppUpdateController.supported) {
                        Qt.openUrlExternally("https://frkn.org/dopamine")
                        return
                    }
                    if (AppUpdateController.state === AppUpdate.UpdateAvailable)
                        AppUpdateController.downloadAndInstall()
                    else
                        AppUpdateController.checkForUpdates()
                }
            }

            BasicButtonType {
                id: privacyPolicyButton

                Layout.alignment: Qt.AlignHCenter
                Layout.bottomMargin: 16
                Layout.topMargin: -15
                implicitHeight: 25

                defaultColor: DopamineStyle.color.transparent
                hoveredColor: DopamineStyle.color.translucentWhite
                pressedColor: DopamineStyle.color.sheerWhite
                disabledColor: DopamineStyle.color.mutedGray
                textColor: DopamineStyle.color.goldenApricot

                text: qsTr("Privacy Policy")

                clickedFunc: function() {
                    Qt.openUrlExternally(LanguageModel.getCurrentSiteUrl("privacy-policy"))
                }
            }
        }
    }
    
    property list<QtObject> contacts: [
        telegramGroup,
        mail,
        github,
        website
    ]

    QtObject {
        id: telegramGroup

        readonly property string title: qsTr("Telegram group")
        readonly property string description: qsTr("To discuss features")
        readonly property string imageSource: "qrc:/images/controls/telegram.svg"
        readonly property var handler: function() {
            Qt.openUrlExternally("https://t.me/frkn_support")
        }
    }

    QtObject {
        id: mail

        readonly property string title: qsTr("mail@frkn.org")
        readonly property string description: qsTr("For reviews and bug reports")
        readonly property string imageSource: "qrc:/images/controls/mail.svg"
        readonly property var handler: function() {
            Qt.openUrlExternally(qsTr("mailto:mail@frkn.org"))
        }
    }

    QtObject {
        id: github

        readonly property string title: qsTr("GitHub")
        readonly property string description: qsTr("Discover the source code")
        readonly property string imageSource: "qrc:/images/controls/github.svg"
        readonly property var handler: function() {
            Qt.openUrlExternally(qsTr("https://github.com/frkn-dev/dopamine"))
        }
    }

    QtObject {
        id: website

        readonly property string title: qsTr("Website")
        readonly property string description: qsTr("Visit official website")
        readonly property string imageSource: "qrc:/images/controls/amnezia.svg"
        readonly property var handler: function() {
            Qt.openUrlExternally(LanguageModel.getCurrentSiteUrl())
        }
    }
}

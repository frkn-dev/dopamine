import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

import SortFilterProxyModel 0.2

import PageEnum 1.0
import Style 1.0

import "./"
import "../Controls2"
import "../Controls2/TextTypes"
import "../Config"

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
        anchors.right: parent.right
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.topMargin: 16

        header: ColumnLayout {
            width: listView.width
            spacing: 16

            BaseHeaderType {
                Layout.fillWidth: true
                Layout.rightMargin: 16
                Layout.leftMargin: 16
                Layout.bottomMargin: 8

                headerText: qsTr("VPN by FRKN")
                descriptionText: qsTr("Choose a VPN service that suits your needs.")
            }

            ParagraphTextType {
                Layout.fillWidth: true
                Layout.rightMargin: 16
                Layout.leftMargin: 16
                text: qsTr("I have a subscription ID")
            }

            TextFieldWithHeaderType {
                id: subscriptionIdField
                Layout.fillWidth: true
                Layout.rightMargin: 16
                Layout.leftMargin: 16
                headerText: qsTr("Subscription ID")
                textField.placeholderText: qsTr("Enter UUID")

                textField.onTextChanged: {
                    ApiConfigsController.setSubscriptionId(textField.text)
                }

                // Enter imports too, so a keyboard user never has to reach the button.
                textField.onAccepted: continueButton.importEnteredId()
            }

            BasicButtonType {
                id: continueButton

                Layout.fillWidth: true
                Layout.rightMargin: 16
                Layout.leftMargin: 16
                Layout.preferredHeight: 48

                // The field alone used to be a dead end: the id was remembered but
                // nothing imported it, and the only way forward was a service card
                // that has nothing to do with the id the user just typed.
                visible: subscriptionIdField.textField.text !== ""
                enabled: subscriptionIdField.textField.text.trim() !== ""

                text: qsTr("Continue")

                function importEnteredId() {
                    var inputText = subscriptionIdField.textField.text.trim()
                    if (inputText === "") {
                        return
                    }
                    Qt.inputMethod.hide()
                    // One path for every format the field can hold: a UUID, a ЛК
                    // short code, a frkn:// link or an activation key. The
                    // subscription fetch sets the busy indicator itself.
                    ImportController.extractConfigFromData(inputText)
                }

                clickedFunc: function() {
                    continueButton.importEnteredId()
                }
            }

            ParagraphTextType {
                id: subscriptionStatusLabel
                Layout.fillWidth: true
                Layout.rightMargin: 16
                Layout.leftMargin: 16
                Layout.bottomMargin: 8
                text: ApiConfigsController.subscriptionId === "" ? qsTr("No subscription selected") : qsTr("Subscription: %1").arg(ApiConfigsController.subscriptionId)
                color: DopamineStyle.color.mutedGray
            }
        }

        spacing: 0

        model: SortFilterProxyModel {
            id: proxyApiServicesModel

            sourceModel: ApiServicesModel
            sorters: RoleSorter {
                roleName: "order"
                sortOrder: Qt.AscendingOrder
            }
        }

        delegate: ColumnLayout {

            width: listView.width

            enabled: isServiceAvailable

            CardWithIconsType {
                id: card

                Layout.fillWidth: true
                Layout.rightMargin: 16
                Layout.leftMargin: 16
                Layout.bottomMargin: 16

                headerText: name
                bodyText: cardDescription
                footerText: price === qsTr("Free") ? "" : price

                rightImageSource: "qrc:/images/controls/chevron-right.svg"

                onClicked: {
                    if (isServiceAvailable) {
                        ApiServicesModel.setServiceIndex(proxyApiServicesModel.mapToSource(index))
                        ApiConfigsController.setSelectedServerCountryCode("")
                        ApiConfigsController.setImportAllCountries(false)
                        PageController.goToPage(PageEnum.PageSetupWizardApiServiceInfo)
                    }
                }
                
                Keys.onEnterPressed: clicked()
                Keys.onReturnPressed: clicked()
            }
        }
    }

    Connections {
        // Input the importers do not recognise: without this the page would sit
        // on a spinner forever when the id is malformed.
        target: ImportController

        function onUnknownFormatDetected(rawInput) {
            if (!root.visible) {
                return
            }
            PageController.busyOff()
            PageController.showErrorMessage(qsTr("Unrecognized input — paste an activation key, frkn:// link, subscription UUID, vless:// configuration, or a WireGuard/Amnezia config"))
        }
    }

}

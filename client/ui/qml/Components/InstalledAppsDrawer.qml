import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import "../Controls2"
import "../Controls2/TextTypes"

import SortFilterProxyModel 0.2

import InstalledAppsModel 1.0
import Style 1.0

DrawerType2 {
    id: root

    anchors.fill: parent
    expandedHeight: parent.height * 0.9

    onAboutToShow: {
        PageController.busyOn()
        installedAppsModel.updateModel()
        PageController.busyOff()
    }

    InstalledAppsModel {
        id: installedAppsModel
    }

    expandedStateContent: Item {
        id: container

        implicitHeight: expandedHeight

        ColumnLayout {
            id: backButton

            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: searchField.top
            anchors.topMargin: 16

            BackButtonType {
                backButtonImage: "qrc:/images/controls/arrow-left.svg"
                backButtonFunction: function() {
                    root.closeTriggered()
                }
            }

            Header2Type {
                id: header
                Layout.fillWidth: true
                Layout.topMargin: 16
                Layout.rightMargin: 16
                Layout.leftMargin: 16

                headerText: qsTr("Choose application")
            }

            ListViewType {
                id: listView

                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.topMargin: 16
                Layout.rightMargin: 16
                Layout.leftMargin: 16

                model: SortFilterProxyModel {
                    id: proxyInstalledAppsModel
                    sourceModel: installedAppsModel
                    filters: RegExpFilter {
                        roleName: "appName"
                        pattern: ".*" + searchField.textField.text + ".*"
                        caseSensitivity: Qt.CaseInsensitive
                    }
                }

                ButtonGroup {
                    id: buttonGroup
                }

                delegate: ColumnLayout {
                    width: listView.width

                    // Group divider: apps that hold INTERNET come first, then the
                    // launcher-only ones (Shelter and friends).
                    property bool sectionStart: index > 0 && !hasInternet
                            && proxyInstalledAppsModel.get(index - 1, "hasInternet") === true

                    Rectangle {
                        visible: sectionStart
                        Layout.fillWidth: true
                        Layout.topMargin: 12
                        Layout.preferredHeight: 1
                        color: DopamineStyle.color.slateGray
                    }

                    CaptionTextType {
                        visible: sectionStart
                        Layout.fillWidth: true
                        Layout.topMargin: 8
                        Layout.bottomMargin: 4
                        text: qsTr("Without internet permission")
                        color: DopamineStyle.color.slateGray
                    }

                    RowLayout {
                        CheckBoxType {
                            Layout.fillWidth: true

                            text: appName
                            checked: isAppSelected
                            onCheckedChanged: {
                                installedAppsModel.selectedStateChanged(proxyInstalledAppsModel.mapToSource(index), checked)
                            }
                        }

                        Image {
                            source: "image://installedAppImage/" + appIcon

                            sourceSize.width: 24
                            sourceSize.height: 24

                            Layout.rightMargin: 48
                        }
                    }

                    DividerType {}
                }
            }
        }

        TextFieldWithHeaderType {
            id: searchField

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: addButton.top
            anchors.bottomMargin: 16
            anchors.rightMargin: 16
            anchors.leftMargin: 16

            backgroundColor: DopamineStyle.color.slateGray

            textField.placeholderText: qsTr("application name")
        }

        BasicButtonType {
            id: addButton

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 16
            anchors.rightMargin: 16
            anchors.leftMargin: 16

            text: qsTr("Add selected")

            clickedFunc: function() {
                PageController.busyOn()
                AppSplitTunnelingController.addApps(installedAppsModel.getSelectedAppsInfo())
                PageController.busyOff()
                root.closeTriggered()
            }
        }
    }
}

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Shapes

import Style 1.0

import "TextTypes"

// Modal "please wait" spinner.
//
// The popup is modal and never closes by itself: a refresh used to be
// impossible to escape, so a hung subscription looked like a frozen app. Set
// `cancelText` to show an escape hatch under the spinner; clicking it emits
// `canceled` and the popup is closed by the caller (or right here).
Popup {
    id: root
    anchors.centerIn: parent

    modal: true
    closePolicy: Popup.NoAutoClose

    visible: false

    // Empty = no button, the popup stays the plain spinner it always was.
    property string cancelText: ""

    signal canceled()

    Overlay.modal: Rectangle {
        color: DopamineStyle.color.translucentMidnightBlack
    }

    background: Rectangle {
        color: DopamineStyle.color.transparent
    }

    contentItem: ColumnLayout {
        spacing: 16

        BusyIndicator {
            id: busyIndicator

            Layout.alignment: Qt.AlignHCenter

            visible: true
            running: true

            contentItem: Item {
                implicitWidth: 46
                implicitHeight: 46
                transformOrigin: Item.Center

                Shape {
                    id: shape
                    width: parent.implicitWidth
                    height: parent.implicitHeight
                    anchors.bottom: parent.bottom
                    anchors.right: parent.right
                    layer.enabled: true
                    layer.samples: 4

                    ShapePath {
                        fillColor: DopamineStyle.color.transparent
                        strokeColor: DopamineStyle.color.charcoalGray
                        strokeWidth: 3
                        capStyle: ShapePath.RoundCap

                        PathAngleArc {
                            centerX: shape.width / 2
                            centerY: shape.height / 2
                            radiusX: 18
                            radiusY: 18
                            startAngle: 225
                            sweepAngle: -90
                        }
                    }
                    RotationAnimator {
                        target: shape
                        running: busyIndicator.visible && busyIndicator.running
                        from: 0
                        to: 360
                        loops: Animation.Infinite
                        duration: 1250
                    }
                }
            }
        }

        Text {
            Layout.alignment: Qt.AlignHCenter
            visible: root.cancelText.length > 0
            text: root.cancelText
            color: DopamineStyle.color.paleGray
            font.pixelSize: 15
            wrapMode: Text.WordWrap

            MouseArea {
                anchors.fill: parent
                anchors.margins: -8
                cursorShape: Qt.PointingHandCursor
                onClicked: {
                    root.canceled()
                    root.close()
                }
            }
        }
    }
}
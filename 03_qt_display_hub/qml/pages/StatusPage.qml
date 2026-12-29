import QtQuick
import QtQuick.Layouts
import "../components" as Components

Item {
    id: page

    RowLayout {
        anchors.fill: parent
        spacing: 10

        Components.GaitDecisionCard {
            Layout.fillHeight: true
            Layout.fillWidth: true
            Layout.minimumWidth: 380
            Layout.preferredWidth: Math.round(page.width * 0.52)
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 10

            Components.RadarAlertPanel {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.max(220, Math.round(page.height * 0.40))
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 200
                color: "#141A2B"
                border.color: "#2A3C5A"
                border.width: 1
                radius: 8

                RowLayout {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    anchors.leftMargin: 24
                    anchors.rightMargin: 24
                    anchors.topMargin: Math.round(parent.height * 0.08)
                    anchors.bottomMargin: Math.round(parent.height * 0.06)
                    spacing: 40

                    Components.Statuspanel {
                        showBackground: false
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                    }
                    Components.Hi3861 {
                        showBackground: false
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                    }
                }
            }
        }
    }
}

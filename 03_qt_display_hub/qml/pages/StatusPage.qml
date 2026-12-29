import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../components" as Components

Item {
    id: page

    function imuSourceText(mode) {
        switch (mode) {
            case "cane":
            case "waist":
                return "JY61P"
            case "phone":
                return "手机 IMU"
            default:
                return (mode && mode.length > 0) ? mode : "未检测"
        }
    }

    function activityText(activity) {
        switch (activity) {
            case "walk": return "正常行走"
            case "slow_walk": return "慢走"
            case "short_step": return "小碎步"
            case "turn": return "转弯"
            case "stop": return "静止"
            case "shake": return "晃动/干扰"
            case "start_stop": return "起步/停顿"
            case "unknown": return "未知"
            default: return (activity && activity.length > 0) ? activity : "未知"
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 10

        Components.GaitDecisionCard {
            Layout.fillHeight: true
            Layout.fillWidth: true
            Layout.minimumWidth: 380
            Layout.preferredWidth: Math.round(page.width * 2 / 3)
        }

        SplitView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredWidth: Math.round(page.width / 3)
            orientation: Qt.Vertical
            handle: Rectangle {
                implicitHeight: 10
                color: "transparent"
            }

            Components.RadarAlertPanel {
                SplitView.minimumHeight: 160
                SplitView.preferredHeight: Math.max(220, Math.round(page.height * 0.40))
                SplitView.fillHeight: true
            }

            Rectangle {
                id: dataPanel
                SplitView.minimumHeight: 160
                SplitView.fillHeight: true
                color: "#141A2B"
                border.color: "#2A3C5A"
                border.width: 1
                radius: 8
                clip: true

                readonly property color textColor: "#E0E6F0"
                readonly property color textLabelColor: "#8892B0"
                readonly property bool twoColumnMode: height >= 600
                readonly property real uiScale: Math.max(0.5, Math.min(2.5,
                    twoColumnMode
                        ? Math.min((width - 48) / 300, (height - 24) / 470)
                        : Math.min((width - 48) / 340, (height - 24) / 320)))
                readonly property int bodyFontSize: Math.max(9, Math.round(13 * uiScale))
                readonly property int titleFontSize: Math.max(11, Math.round(15 * uiScale))
                readonly property real rowSpacing: Math.round(6 * uiScale)
                readonly property real colSpacing: Math.round(12 * uiScale)

                GridLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 24
                    anchors.rightMargin: 24
                    anchors.topMargin: 12
                    anchors.bottomMargin: 12
                    columns: dataPanel.twoColumnMode ? 2 : 4
                    columnSpacing: dataPanel.colSpacing
                    rowSpacing: dataPanel.rowSpacing

                    Text {
                        Layout.columnSpan: dataPanel.twoColumnMode ? 2 : 4
                        Layout.fillWidth: true
                        text: "实时定位"
                        color: "#FFFFFF"
                        font.pixelSize: dataPanel.titleFontSize
                        font.bold: true
                    }

                    Text { text: "x:"; color: dataPanel.textLabelColor; font.pixelSize: dataPanel.bodyFontSize }
                    Text { Layout.fillWidth: true; elide: Text.ElideRight; text: hub.poseX.toFixed(2) + " m"; color: dataPanel.textColor; font.pixelSize: dataPanel.bodyFontSize }

                    Text { text: "y:"; color: dataPanel.textLabelColor; font.pixelSize: dataPanel.bodyFontSize }
                    Text { Layout.fillWidth: true; elide: Text.ElideRight; text: hub.poseY.toFixed(2) + " m"; color: dataPanel.textColor; font.pixelSize: dataPanel.bodyFontSize }

                    Text { text: "偏航角:"; color: dataPanel.textLabelColor; font.pixelSize: dataPanel.bodyFontSize }
                    Text { Layout.fillWidth: true; elide: Text.ElideRight; text: hub.yawDeg.toFixed(0) + "°"; color: dataPanel.textColor; font.pixelSize: dataPanel.bodyFontSize }

                    Text { text: "步数/步长:"; color: dataPanel.textLabelColor; font.pixelSize: dataPanel.bodyFontSize }
                    Text { Layout.fillWidth: true; elide: Text.ElideRight; text: hub.stepCount + " / " + (hub.lastStepLengthM > 0 ? hub.lastStepLengthM.toFixed(2) + " m" : "—"); color: dataPanel.textColor; font.pixelSize: dataPanel.bodyFontSize }

                    Text { text: "IMU 源:"; color: dataPanel.textLabelColor; font.pixelSize: dataPanel.bodyFontSize }
                    Text { Layout.fillWidth: true; elide: Text.ElideRight; text: page.imuSourceText(hub.imuSourceMode); color: dataPanel.textColor; font.pixelSize: dataPanel.bodyFontSize }

                    Text { text: "置信度:"; color: dataPanel.textLabelColor; font.pixelSize: dataPanel.bodyFontSize }
                    Text { Layout.fillWidth: true; elide: Text.ElideRight; text: (hub.locConfidence * 100).toFixed(0) + "%"; color: dataPanel.textColor; font.pixelSize: dataPanel.bodyFontSize }

                    Text { text: "定位误差:"; color: dataPanel.textLabelColor; font.pixelSize: dataPanel.bodyFontSize }
                    Text { Layout.fillWidth: true; elide: Text.ElideRight; text: hub.posStdM.toFixed(2) + " m"; color: dataPanel.textColor; font.pixelSize: dataPanel.bodyFontSize }

                    Text { text: "动作模式:"; color: dataPanel.textLabelColor; font.pixelSize: dataPanel.bodyFontSize }
                    Text { Layout.fillWidth: true; elide: Text.ElideRight; text: page.activityText(hub.currentActivity); color: dataPanel.textColor; font.pixelSize: dataPanel.bodyFontSize }

                    Text { text: "步长系数:"; color: dataPanel.textLabelColor; font.pixelSize: dataPanel.bodyFontSize }
                    Text { Layout.fillWidth: true; elide: Text.ElideRight; text: hub.estimatedStrideScale.toFixed(2); color: dataPanel.textColor; font.pixelSize: dataPanel.bodyFontSize }

                    Text { text: "地图纠正:"; color: dataPanel.textLabelColor; font.pixelSize: dataPanel.bodyFontSize }
                    Text { Layout.fillWidth: true; elide: Text.ElideRight; text: hub.mapClamped ? "已纠偏" : "正常"; color: hub.mapClamped ? "#FFB300" : dataPanel.textColor; font.pixelSize: dataPanel.bodyFontSize }

                    Rectangle {
                        Layout.columnSpan: dataPanel.twoColumnMode ? 2 : 4
                        Layout.fillWidth: true
                        Layout.topMargin: 4
                        Layout.bottomMargin: 4
                        Layout.preferredHeight: 1
                        color: "#2A3C5A"
                    }

                    Text {
                        Layout.columnSpan: dataPanel.twoColumnMode ? 2 : 4
                        Layout.fillWidth: true
                        text: "Hi3861 状态"
                        color: "#FFFFFF"
                        font.pixelSize: dataPanel.titleFontSize
                        font.bold: true
                    }

                    Text { text: "连接状态:"; color: dataPanel.textLabelColor; font.pixelSize: dataPanel.bodyFontSize }
                    Text { Layout.fillWidth: true; elide: Text.ElideRight; text: hub.caneOnline ? "已连接" : "离线"; color: hub.caneOnline ? "#00FF00" : "#FF5555"; font.pixelSize: dataPanel.bodyFontSize }

                    Text { text: "雷达距离:"; color: dataPanel.textLabelColor; font.pixelSize: dataPanel.bodyFontSize }
                    Text {
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        text: hub.caneOnline
                            ? (hub.caneDistCm >= 900 ? "无障碍" : hub.caneDistCm + " cm")
                            : "--"
                        color: dataPanel.textColor
                        font.pixelSize: dataPanel.bodyFontSize
                    }

                    Text { text: "包速率:"; color: dataPanel.textLabelColor; font.pixelSize: dataPanel.bodyFontSize }
                    Text { Layout.fillWidth: true; elide: Text.ElideRight; text: hub.canePacketRateHz.toFixed(1) + " Hz"; color: dataPanel.textColor; font.pixelSize: dataPanel.bodyFontSize }

                    Text { text: "数据吞吐量:"; color: dataPanel.textLabelColor; font.pixelSize: dataPanel.bodyFontSize }
                    Text { Layout.fillWidth: true; elide: Text.ElideRight; text: hub.caneThroughputKBps.toFixed(2) + " KB/s"; color: dataPanel.textColor; font.pixelSize: dataPanel.bodyFontSize }

                    Text { text: "丢包率:"; color: dataPanel.textLabelColor; font.pixelSize: dataPanel.bodyFontSize }
                    Text { Layout.fillWidth: true; elide: Text.ElideRight; text: hub.caneLossRate.toFixed(2) + "%"; color: dataPanel.textColor; font.pixelSize: dataPanel.bodyFontSize }
                }
            }
        }
    }
}

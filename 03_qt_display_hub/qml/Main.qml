import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import "components" as Components

Window {
    id: appWindow
    visible: true
    width: 1440
    height: 960
    minimumWidth: 960
    minimumHeight: 640
    title: "PathGuard - 智能导航控制中枢"
    color: "#0B101E"

    property color textColor: "#E0E6F0"
    property color themeCyan: "#00E5FF"
    property color themeRed: "#FF3333"
    property color panelBg: "#141A2B"
    property color panelBorder: "#2A3C5A"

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

    Component.onCompleted: {
        if (Screen.desktopAvailableWidth > 0) {
            width = Math.min(1440, Screen.desktopAvailableWidth * 0.92)
            height = Math.min(960, Screen.desktopAvailableHeight * 0.92)
        }
    }

    SplitView {
        id: rootSplit
        anchors.fill: parent
        anchors.margins: 12
        orientation: Qt.Horizontal
        handle: Rectangle {
            implicitWidth: 6
            implicitHeight: rootSplit.height
            color: "transparent"
        }

        // ==================== 左侧控制列 ====================
        SplitView {
            id: leftPanelSplit
            orientation: Qt.Vertical
            SplitView.minimumWidth: 180
            SplitView.preferredWidth: Math.max(205, Math.min(250, appWindow.width * 0.17))
            SplitView.maximumWidth: Math.max(240, appWindow.width * 0.45)
            handle: Rectangle {
                implicitWidth: leftPanelSplit.width
                implicitHeight: 6
                color: "transparent"
            }

            // 1. 实时定位
            Rectangle {
                SplitView.minimumHeight: 160
                SplitView.preferredHeight: 300
                color: panelBg
                border.color: panelBorder
                radius: 8
                clip: true
                Components.Statuspanel {
                    anchors.fill: parent
                    anchors.margins: 2
                }
            }

            // 2. 毫米波雷达 / Hi3861 状态（切换显示）
            Rectangle {
                id: radarCanePanel
                property bool showRadar: true
                SplitView.minimumHeight: 160
                SplitView.fillHeight: true
                color: panelBg
                border.color: panelBorder
                radius: 8
                clip: true

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 6

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        Button {
                            Layout.fillWidth: true
                            text: "毫米波雷达"
                            highlighted: radarCanePanel.showRadar
                            font.pixelSize: 12
                            palette.buttonText: "#FFFFFF"
                            background: Rectangle {
                                color: radarCanePanel.showRadar ? "#2A5A8A" : "#1A233A"
                                border.color: radarCanePanel.showRadar ? "#00E5FF" : panelBorder
                                radius: 4
                            }
                            onClicked: radarCanePanel.showRadar = true
                        }
                        Button {
                            Layout.fillWidth: true
                            text: "Hi3861 状态"
                            highlighted: !radarCanePanel.showRadar
                            font.pixelSize: 12
                            palette.buttonText: "#FFFFFF"
                            background: Rectangle {
                                color: !radarCanePanel.showRadar ? "#2A5A8A" : "#1A233A"
                                border.color: !radarCanePanel.showRadar ? "#00E5FF" : panelBorder
                                radius: 4
                            }
                            onClicked: radarCanePanel.showRadar = false
                        }
                    }

                    Item {
                        Layout.fillWidth: true
                        Layout.fillHeight: true

                        Components.RadarAlertPanel {
                            anchors.fill: parent
                            visible: radarCanePanel.showRadar
                            showBackground: false
                        }
                        Components.Hi3861 {
                            anchors.fill: parent
                            visible: !radarCanePanel.showRadar
                            showBackground: false
                        }
                    }
                }
            }

            // 3. 导航与控制面板
            Components.NavControlPanel {
                SplitView.minimumHeight: 180
                SplitView.preferredHeight: Math.max(180, Math.min(250, appWindow.height * 0.24))
            }
        }

        ColumnLayout {
            SplitView.fillWidth: true
            SplitView.minimumWidth: 520
            spacing: 10

            // 顶部连接状态栏（窄窗口自动换行）
            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: statusFlow.implicitHeight
                Flow {
                    id: statusFlow
                    width: parent.width
                    spacing: 14

                    Text {
                        text: hub.caneOnline ? "● Hi3861 在线" : "● Hi3861 离线"
                        color: hub.caneOnline ? "#00E676" : "#FF5252"
                        font.pixelSize: 13
                    }
                    Text {
                        text: hub.androidOnline ? "● 安卓在线" : "● 安卓离线"
                        color: hub.androidOnline ? "#00E676" : "#FF5252"
                        font.pixelSize: 13
                    }
                    Text { text: "IMU: " + imuSourceText(hub.imuSourceMode); color: textColor; font.pixelSize: 13 }
                    Text {
                        text: "步态: " + (hub.boardGaitActive ? "Hi3861 计步" : (hub.gaitModelActive ? "ONNX 深度学习" : "波峰基线"))
                        color: textColor
                        font.pixelSize: 13
                    }
                    Text {
                        text: "雷达: " + hub.radarValidityText
                        color: hub.radarValidity >= 2 ? "#FF5252" : (hub.radarValidity === 1 ? "#FFB300" : "#00E676")
                        font.pixelSize: 13
                    }
                    Text {
                        visible: hub.navPaused
                        text: "⚠ 传感器断流/预热中，导航暂停"
                        color: "#FFB300"
                        font.pixelSize: 13
                    }
                    Text { text: hub.sceneName; color: "#8892B0"; font.pixelSize: 13 }
                }
            }

            // 1. 2D 栅格地图视图
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 260
                color: panelBg
                border.color: panelBorder
                radius: 8
                clip: true

                Components.MapCanvasView {
                    anchors.fill: parent
                    anchors.margins: 2
                }

                Text {
                    id: mapTitle
                    text: "3D 点云地图 / 2D 栅格地图"
                    color: "white"
                    font.pixelSize: 15
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.margins: 12
                    z: 10
                }
                Text {
                    text: "3D 点云：拖动旋转/转向、滚轮缩放，第一人称或自由漫游支持 WASD 移动、Q/E 升降  ·  2D 模式：左键设目的地、右键注入模拟障碍物"
                    color: "#8892B0"
                    font.pixelSize: 11
                    anchors.top: mapTitle.bottom
                    anchors.topMargin: 4
                    anchors.left: mapTitle.left
                    anchors.right: parent.right
                    anchors.rightMargin: 12
                    wrapMode: Text.WordWrap
                    z: 10
                }
            }
        }
    }
}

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

    function navStatusText(status) {
        switch (status) {
            case "idle": return "待机"
            case "navigating": return "导航中"
            case "replanning": return "重新规划中"
            case "arrived": return "已到达"
            case "blocked": return "受阻"
            default: return status
        }
    }

    Component.onCompleted: {
        if (Screen.desktopAvailableWidth > 0) {
            width = Math.min(1440, Screen.desktopAvailableWidth * 0.92)
            height = Math.min(960, Screen.desktopAvailableHeight * 0.92)
        }
    }

    SplitView {
        anchors.fill: parent
        anchors.margins: 12
        orientation: Qt.Horizontal
        handle: Rectangle {
            implicitWidth: 1
            implicitHeight: 1
            color: "transparent"
        }

        // ==================== 左侧控制列 ====================
        SplitView {
            orientation: Qt.Vertical
            SplitView.minimumWidth: 180
            SplitView.preferredWidth: Math.max(205, Math.min(250, appWindow.width * 0.17))
            SplitView.maximumWidth: Math.max(240, appWindow.width * 0.45)
            handle: Rectangle {
                implicitWidth: 1
                implicitHeight: 1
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

            // 2. 毫米波雷达面板
            Rectangle {
                SplitView.minimumHeight: 185
                SplitView.preferredHeight: Math.max(185, Math.min(215, appWindow.height * 0.20))
                color: panelBg
                border.color: panelBorder
                radius: 8
                clip: true
                Components.RadarAlertPanel {
                    anchors.fill: parent
                    anchors.margins: 2
                }
            }

            // 3. Hi3861 状态
            Rectangle {
                SplitView.minimumHeight: 130
                SplitView.fillHeight: true
                color: panelBg
                border.color: panelBorder
                radius: 8
                clip: true
                Components.Hi3861 {
                    anchors.fill: parent
                    anchors.margins: 2
                }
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
                        text: "步态: " + (hub.gaitModelActive ? "ONNX 深度学习" : "波峰基线")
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

            SplitView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                orientation: Qt.Vertical
                handle: Rectangle {
                    implicitWidth: 1
                    implicitHeight: 1
                    color: "transparent"
                }

                // 1. 2D 栅格地图视图
                Rectangle {
                    SplitView.minimumHeight: 260
                    SplitView.fillHeight: true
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
                        text: "3D 点云地图 / 2D 栅格地图 · 实时定位 / 规划路径 / 临时障碍物"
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

                // 2. 底部导航与控制面板
                Rectangle {
                    SplitView.minimumHeight: 170
                    SplitView.preferredHeight: Math.max(170, Math.min(210, appWindow.height * 0.20))
                    color: panelBg
                    border.color: panelBorder
                    radius: 8

                    RowLayout {
                        anchors.fill: parent
                        anchors.margins: 12
                        spacing: 12

                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            spacing: 5

                            Text {
                                text: "导航状态: " + navStatusText(hub.navStatus)
                                color: themeCyan
                                font.bold: true
                                font.pixelSize: 14
                            }
                            Text {
                                text: "历史播报：“" + (hub.latestVoiceText.length > 0 ? hub.latestVoiceText : "暂无播报") + "”"
                                color: "#A0B0D0"
                                font.pixelSize: 12
                                wrapMode: Text.WordWrap
                                Layout.fillWidth: true
                            }
                            Text {
                                text: hub.alertLevel >= 3
                                    ? "紧急告警，请立即停步"
                                    : (hub.alertLevel >= 2 ? "发现障碍，正在避让/重规划"
                                        : (hub.plannedPath.length > 0 ? "正在导航至目标点..." : "待机中"))
                                color: hub.alertLevel >= 2 ? themeRed : themeCyan
                                font.pixelSize: 12
                            }

                            Flow {
                                Layout.fillWidth: true
                                spacing: 6
                                visible: hub.pois.length > 0
                                Repeater {
                                    model: hub.pois
                                    Button {
                                        text: modelData.name
                                        font.pixelSize: 11
                                        background: Rectangle { color: '#ffffff'; border.color: panelBorder; radius: 4 }
                                        onClicked: hub.startNavTo(modelData.xM, modelData.yM, modelData.name)
                                    }
                                }
                            }
                        }

                        ColumnLayout {
                            Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                            Layout.preferredWidth: 140
                            Layout.minimumWidth: 120
                            spacing: 4

                            Button {
                                text: "校准起点"
                                palette.buttonText: "#FFFFFF"
                                font.pixelSize: 12
                                background: Rectangle { color: Qt.rgba(0.04, 0.31, 0.11); border.color: Qt.rgba(0.04, 0.31, 0.11); radius: 4 }
                                onClicked: hub.calibrateOrigin()
                            }
                            Button {
                                text: "模拟前方障碍"
                                palette.buttonText: "#FFFFFF"
                                font.pixelSize: 12
                                background: Rectangle { color: '#cbd04a'; border.color: '#e2d14f'; radius: 4 }
                                onClicked: hub.injectObstacleAhead()
                            }
                            Button {
                                text: "暂停导航"
                                palette.buttonText: "#FFFFFF"
                                font.pixelSize: 12
                                background: Rectangle { color: '#218c88'; border.color: panelBorder; radius: 4 }
                                onClicked: hub.pauseNav()
                            }
                            Button {
                                text: "紧急警告"
                                palette.buttonText: "#FFFFFF"
                                font.pixelSize: 12
                                background: Rectangle { color: "#4A1010"; border.color: themeRed; radius: 4 }
                                onClicked: hub.triggerEmergency()
                            }
                        }
                    }
                }
            }
        }
    }
}

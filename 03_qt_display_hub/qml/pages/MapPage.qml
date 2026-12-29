import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../components" as Components

Item {
    id: page

    property color textColor: "#E0E6F0"
    property color panelBg: "#141A2B"
    property color panelBorder: "#2A3C5A"
    property bool drawerOpen: false

    readonly property int drawerWidth: Math.max(160, Math.min(210, page.width * 0.16))
    readonly property int drawerToggleWidth: 26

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

    function navStatusColor(status) {
        switch (status) {
            case "idle":
                return "#FFFFFF"
            case "navigating":
                return "#00E676"
            case "blocked":
                return "#FF3333"
            default:
                return "#00E5FF"
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 10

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
                Text { text: "IMU: " + page.imuSourceText(hub.imuSourceMode); color: page.textColor; font.pixelSize: 13 }
                Text {
                    text: "步态: " + (hub.boardGaitActive ? "Hi3861 计步" : (hub.gaitModelActive ? "ONNX 深度学习" : "波峰基线"))
                    color: page.textColor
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

        Rectangle {
            id: mapPanel
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 260
            color: page.panelBg
            border.color: page.panelBorder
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
                id: mapSubtitle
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

            Row {
                anchors.top: mapSubtitle.bottom
                anchors.topMargin: 4
                anchors.left: mapTitle.left
                spacing: 6
                z: 10

                Text {
                    text: "导航状态:"
                    color: "#FFFFFF"
                    font.pixelSize: 13
                    font.bold: true
                }
                Text {
                    text: page.navStatusText(hub.navStatus)
                    color: page.navStatusColor(hub.navStatus)
                    font.pixelSize: 13
                    font.bold: true
                }
            }

            // 右侧抽屉：放置所有操作按钮
            Rectangle {
                id: drawer
                width: page.drawerWidth
                height: parent.height - 24
                y: 12
                x: page.drawerOpen ? parent.width - width - page.drawerToggleWidth : parent.width
                color: "transparent"
                border.width: 0
                clip: true
                z: 20

                Behavior on x { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 10

                    Item { Layout.fillHeight: true }

                    ColumnLayout {
                        Layout.fillWidth: true
                        visible: hub.pois.length > 0
                        spacing: 6
                        Repeater {
                            model: hub.pois
                            Button {
                                Layout.fillWidth: true
                                text: modelData.name
                                font.pixelSize: 14
                                font.bold: true
                                palette.buttonText: page.panelBorder
                                Layout.preferredHeight: contentItem.implicitHeight + 16
                                background: Rectangle { color: "#FFFFFF"; border.color: "#FFFFFF"; radius: 4 }
                                onClicked: hub.startNavTo(modelData.xM, modelData.yM, modelData.name)
                            }
                        }
                    }

                    Button {
                        Layout.fillWidth: true
                        text: "校准起点"
                        palette.buttonText: Qt.rgba(0.04, 0.31, 0.11)
                        Layout.preferredHeight: contentItem.implicitHeight + 18
                        font.pixelSize: 15
                        font.bold: true
                        background: Rectangle { color: "#FFFFFF"; border.color: "#FFFFFF"; radius: 4 }
                        onClicked: hub.calibrateOrigin()
                    }
                    Button {
                        Layout.fillWidth: true
                        text: "模拟前方障碍"
                        palette.buttonText: "#E2D14F"
                        Layout.preferredHeight: contentItem.implicitHeight + 18
                        font.pixelSize: 15
                        font.bold: true
                        background: Rectangle { color: "#FFFFFF"; border.color: "#FFFFFF"; radius: 4 }
                        onClicked: hub.injectObstacleAhead()
                    }
                    Button {
                        Layout.fillWidth: true
                        text: "暂停导航"
                        palette.buttonText: "#218C88"
                        Layout.preferredHeight: contentItem.implicitHeight + 18
                        font.pixelSize: 15
                        font.bold: true
                        background: Rectangle { color: "#FFFFFF"; border.color: "#FFFFFF"; radius: 4 }
                        onClicked: hub.pauseNav()
                    }
                    Button {
                        Layout.fillWidth: true
                        text: "紧急警告"
                        palette.buttonText: "#FF3333"
                        Layout.preferredHeight: contentItem.implicitHeight + 18
                        font.pixelSize: 15
                        font.bold: true
                        background: Rectangle { color: "#FFFFFF"; border.color: "#FFFFFF"; radius: 4 }
                        onClicked: hub.triggerEmergency()
                    }

                    Item { Layout.preferredHeight: Math.round(drawer.height * 0.18) }
                }
            }

            Button {
                id: drawerToggle
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                width: page.drawerToggleWidth
                height: 76
                text: page.drawerOpen ? "▶" : "◀"
                font.pixelSize: 16
                font.bold: true
                hoverEnabled: true
                palette.buttonText: hovered ? "#FFFFFF"
                                   : (page.drawerOpen ? "#00E5FF" : page.panelBorder)
                background: Rectangle {
                    color: "transparent"
                    border.width: 0
                }
                z: 30
                onClicked: page.drawerOpen = !page.drawerOpen
            }

            // 实时语音字幕 / 播报日志
            Item {
                id: ttsPanel
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                anchors.margins: 12
                width: Math.min(460, parent.width * 0.42)
                height: 170
                clip: true
                z: 15

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 6

                    Text {
                        text: "实时语音字幕"
                        color: "#FFFFFF"
                        font.bold: true
                        font.pixelSize: 15
                    }

                    ListView {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        model: hub.ttsHistory
                        verticalLayoutDirection: ListView.BottomToTop
                        spacing: 4

                        delegate: Rectangle {
                            id: ttsRow
                            required property string text
                            required property string sourceLabel
                            required property string priority
                            required property string time
                            width: ListView.view.width
                            height: 26
                            color: "transparent"
                            opacity: 0
                            x: -12

                            ParallelAnimation {
                                id: appearAnim
                                NumberAnimation { target: ttsRow; property: "opacity"; from: 0; to: 1; duration: 240 }
                                NumberAnimation { target: ttsRow; property: "x"; from: -12; to: 0; duration: 240; easing.type: Easing.OutCubic }
                            }
                            Component.onCompleted: appearAnim.start()

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 8
                                anchors.rightMargin: 8
                                spacing: 8

                                Text {
                                    text: ttsRow.time
                                    color: "#FFFFFF"
                                    font.pixelSize: 11
                                }
                                Text {
                                    text: "[" + ttsRow.sourceLabel + "]"
                                    color: "#FFFFFF"
                                    font.pixelSize: 11
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: ttsRow.text
                                    color: ttsRow.priority === "urgent" ? "#FF5252" : "#FFFFFF"
                                    font.pixelSize: 13
                                    elide: Text.ElideRight
                                }
                            }
                        }

                        Text {
                            anchors.centerIn: parent
                            visible: hub.ttsHistory.length === 0
                            text: "暂无播报"
                            color: "#FFFFFF"
                            font.pixelSize: 13
                        }
                    }
                }
            }
        }
    }
}

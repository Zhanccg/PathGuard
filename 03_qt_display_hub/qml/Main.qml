import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import "pages" as Pages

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

    readonly property var pageTitles: [
        "地图导航",
        "状态面板"
    ]
    property int currentPage: 0

    Component.onCompleted: {
        if (Screen.desktopAvailableWidth > 0) {
            width = Math.min(1440, Screen.desktopAvailableWidth * 0.92)
            height = Math.min(960, Screen.desktopAvailableHeight * 0.92)
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 10

        // ==================== 总控制栏 ====================
        Rectangle {
            id: masterBar
            Layout.fillWidth: true
            Layout.preferredHeight: 46
            color: panelBg
            border.color: panelBorder
            border.width: 1
            radius: 8

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 14
                anchors.rightMargin: 14
                spacing: 8

                Text {
                    text: "PathGuard"
                    color: themeCyan
                    font.pixelSize: 16
                    font.bold: true
                }

                Text {
                    visible: hub.currentUserId.length > 0
                    text: "用户: " + hub.currentUserLabel + " · 常去地点 " + hub.currentUserPlaceCount
                    color: themeCyan
                    font.pixelSize: 12
                    Layout.leftMargin: 10
                }

                Item { Layout.fillWidth: true }

                Rectangle {
                    Layout.preferredWidth: 1
                    Layout.preferredHeight: 22
                    color: panelBorder
                }

                Repeater {
                    model: appWindow.pageTitles

                    Button {
                        required property int index
                        required property string modelData
                        text: modelData
                        font.pixelSize: 13
                        palette.buttonText: "#FFFFFF"
                        background: Rectangle {
                            color: appWindow.currentPage === index ? "#2A5A8A" : "#1A233A"
                            border.color: appWindow.currentPage === index ? "#00E5FF" : panelBorder
                            radius: 4
                        }
                        onClicked: appWindow.currentPage = index
                    }
                }
            }
        }

        // ==================== 页面内容 ====================
        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: appWindow.currentPage

            Pages.MapPage {}
            Pages.StatusPage {}
        }
    }
}

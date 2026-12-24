import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: root
    color: "#141A2B"
    border.color: "#2A3C5A"
    border.width: 1
    radius: 8
    clip: true

    property color textColor: "#E0E6F0"
    property color panelBorder: "#2A3C5A"
    property color themeCyan: "#00E5FF"
    property color themeRed: "#FF3333"

    readonly property real hScale: Math.max(1.0, Math.min(5.0, width / 230))
    readonly property real vScale: Math.max(1.0, Math.min(5.0, height / 230))
    readonly property real uiScale: (hScale + vScale) * 0.5
    readonly property int titleFontSize: Math.max(15, Math.round(21 * uiScale))
    readonly property int bodyFontSize: Math.max(8, Math.round(12 * uiScale))
    readonly property int buttonFontSize: Math.max(8, Math.round(12 * uiScale))
    readonly property int poiFontSize: Math.max(7, Math.round(10 * uiScale))
    readonly property int buttonHeight: Math.max(26, Math.round(34 * vScale))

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

    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: Math.round(10 * root.hScale)
        anchors.rightMargin: Math.round(10 * root.hScale)
        anchors.topMargin: Math.round(10 * root.vScale)
        anchors.bottomMargin: Math.round(10 * root.vScale)
        spacing: Math.round(6 * root.vScale)

        Text {
            text: "导航状态: " + root.navStatusText(hub.navStatus)
            color: root.themeCyan
            font.bold: true
            font.pixelSize: root.titleFontSize
        }

        Text {
            Layout.fillWidth: true
            text: "历史播报：“" + (hub.latestVoiceText.length > 0 ? hub.latestVoiceText : "暂无播报") + "”"
            color: "#A0B0D0"
            font.pixelSize: root.bodyFontSize
            wrapMode: Text.WordWrap
            maximumLineCount: 3
            elide: Text.ElideRight
        }

        Text {
            Layout.fillWidth: true
            text: hub.alertLevel >= 3
                ? "紧急告警，请立即停步"
                : (hub.alertLevel >= 2 ? "发现障碍，正在避让/重规划"
                    : (hub.plannedPath.length > 0 ? "正在导航至目标点..." : "待机中"))
            color: hub.alertLevel >= 2 ? root.themeRed : root.themeCyan
            font.pixelSize: root.bodyFontSize
            wrapMode: Text.WordWrap
        }

        Flow {
            Layout.fillWidth: true
            spacing: Math.round(4 * root.hScale)
            visible: hub.pois.length > 0
            Repeater {
                model: hub.pois
                Button {
                    text: modelData.name
                    font.pixelSize: root.poiFontSize
                    implicitHeight: root.buttonHeight
                    background: Rectangle { color: '#ffffff'; border.color: root.panelBorder; radius: 4 }
                    onClicked: hub.startNavTo(modelData.xM, modelData.yM, modelData.name)
                }
            }
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            rowSpacing: Math.round(4 * root.vScale)
            columnSpacing: Math.round(4 * root.hScale)

            Button {
                Layout.fillWidth: true
                text: "校准起点"
                palette.buttonText: "#FFFFFF"
                Layout.preferredHeight: root.buttonHeight
                font.pixelSize: root.buttonFontSize
                background: Rectangle { color: Qt.rgba(0.04, 0.31, 0.11); border.color: Qt.rgba(0.04, 0.31, 0.11); radius: 4 }
                onClicked: hub.calibrateOrigin()
            }
            Button {
                Layout.fillWidth: true
                text: "模拟前方障碍"
                palette.buttonText: "#FFFFFF"
                Layout.preferredHeight: root.buttonHeight
                font.pixelSize: root.buttonFontSize
                background: Rectangle { color: '#cbd04a'; border.color: '#e2d14f'; radius: 4 }
                onClicked: hub.injectObstacleAhead()
            }
            Button {
                Layout.fillWidth: true
                text: "暂停导航"
                palette.buttonText: "#FFFFFF"
                Layout.preferredHeight: root.buttonHeight
                font.pixelSize: root.buttonFontSize
                background: Rectangle { color: '#218c88'; border.color: root.panelBorder; radius: 4 }
                onClicked: hub.pauseNav()
            }
            Button {
                Layout.fillWidth: true
                text: "紧急警告"
                palette.buttonText: "#FFFFFF"
                Layout.preferredHeight: root.buttonHeight
                font.pixelSize: root.buttonFontSize
                background: Rectangle { color: "#4A1010"; border.color: root.themeRed; radius: 4 }
                onClicked: hub.triggerEmergency()
            }
        }
    }
}

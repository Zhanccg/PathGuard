import QtQuick
import QtQuick.Layouts

Rectangle {
    id: root
    color: "#141A2B"
    border.color: "#2A3C5A"
    border.width: 1
    radius: 8

    property color textColor: "#E0E6F0"
    property color textLabelColor: "#8892B0"

    readonly property real hScale: Math.max(1.0, Math.min(5.0, width / 230))
    readonly property real vScale: Math.max(1.0, Math.min(5.0, height / 290))
    readonly property real uiScale: (hScale + vScale) * 0.5
    readonly property int bodyFontSize: Math.max(8, Math.round(13 * uiScale))
    readonly property int titleFontSize: Math.max(10, Math.round(15 * uiScale))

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

    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: Math.round(12 * root.hScale)
        anchors.rightMargin: Math.round(12 * root.hScale)
        anchors.topMargin: Math.round(12 * root.vScale)
        anchors.bottomMargin: Math.round(12 * root.vScale)
        spacing: Math.round(8 * root.vScale)

        Text {
            text: "实时定位"
            color: "white"
            font.pixelSize: root.titleFontSize
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            rowSpacing: Math.round(6 * root.vScale)
            columnSpacing: Math.round(36 * root.hScale)

            Text { text: "x:"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize; Layout.preferredWidth: Math.round(60 * root.hScale) }
            Text { text: hub.poseX.toFixed(2) + " m"; color: root.textColor; font.pixelSize: root.bodyFontSize }

            Text { text: "y:"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize; Layout.preferredWidth: Math.round(60 * root.hScale) }
            Text { text: hub.poseY.toFixed(2) + " m"; color: root.textColor; font.pixelSize: root.bodyFontSize }

            Text { text: "偏航角:"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize; Layout.preferredWidth: Math.round(60 * root.hScale) }
            Text { text: hub.yawDeg.toFixed(0) + "°"; color: root.textColor; font.pixelSize: root.bodyFontSize }

            Text { text: "步数/步长"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize; Layout.preferredWidth: Math.round(60 * root.hScale) }
            Text { text: hub.stepCount + " / " + (hub.lastStepLengthM > 0 ? hub.lastStepLengthM.toFixed(2) + " m" : "—"); color: root.textColor; font.pixelSize: root.bodyFontSize }

            Text { text: "IMU 源:"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize; Layout.preferredWidth: Math.round(60 * root.hScale) }
            Text {
                text: root.imuSourceText(hub.imuSourceMode)
                color: root.textColor
                font.pixelSize: root.bodyFontSize
                Layout.fillWidth: true
                elide: Text.ElideRight
            }

            Text { text: "置信度:"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize; Layout.preferredWidth: Math.round(60 * root.hScale) }
            Text { text: (hub.locConfidence * 100).toFixed(0) + "%"; color: root.textColor; font.pixelSize: root.bodyFontSize }

            Text { text: "定位误差:"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize; Layout.preferredWidth: Math.round(60 * root.hScale) }
            Text { text: hub.posStdM.toFixed(2) + " m"; color: root.textColor; font.pixelSize: root.bodyFontSize }

            Text { text: "步态动作:"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize; Layout.preferredWidth: Math.round(60 * root.hScale) }
            Text { text: hub.currentActivity; color: root.textColor; font.pixelSize: root.bodyFontSize }

            Text { text: "步长系数:"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize; Layout.preferredWidth: Math.round(60 * root.hScale) }
            Text { text: hub.estimatedStrideScale.toFixed(2); color: root.textColor; font.pixelSize: root.bodyFontSize }

            Text { text: "地图纠偏:"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize; Layout.preferredWidth: Math.round(60 * root.hScale) }
            Text { text: hub.mapClamped ? "已纠偏" : "正常"; color: hub.mapClamped ? "#FFB300" : root.textColor; font.pixelSize: root.bodyFontSize }
        }
    }
}

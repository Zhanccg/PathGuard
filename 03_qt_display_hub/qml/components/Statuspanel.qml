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
        anchors.margins: 12
        spacing: 8

        Text {
            text: "实时定位"
            color: "white"
            font.pixelSize: 15
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            rowSpacing: 6
            columnSpacing: 12

            Text { text: "x:"; color: root.textLabelColor; font.pixelSize: 13; Layout.preferredWidth: 60 }
            Text { text: hub.poseX.toFixed(2) + " m"; color: root.textColor; font.pixelSize: 13 }

            Text { text: "y:"; color: root.textLabelColor; font.pixelSize: 13; Layout.preferredWidth: 60 }
            Text { text: hub.poseY.toFixed(2) + " m"; color: root.textColor; font.pixelSize: 13 }

            Text { text: "偏航角:"; color: root.textLabelColor; font.pixelSize: 13; Layout.preferredWidth: 60 }
            Text { text: hub.yawDeg.toFixed(0) + "°"; color: root.textColor; font.pixelSize: 13 }

            Text { text: "步数:"; color: root.textLabelColor; font.pixelSize: 13; Layout.preferredWidth: 60 }
            Text { text: hub.stepCount.toString(); color: root.textColor; font.pixelSize: 13 }

            Text { text: "IMU 源:"; color: root.textLabelColor; font.pixelSize: 13; Layout.preferredWidth: 60 }
            Text {
                text: root.imuSourceText(hub.imuSourceMode)
                color: root.textColor
                font.pixelSize: 13
                Layout.fillWidth: true
                elide: Text.ElideRight
            }

            Text { text: "置信度:"; color: root.textLabelColor; font.pixelSize: 13; Layout.preferredWidth: 60 }
            Text { text: (hub.locConfidence * 100).toFixed(0) + "%"; color: root.textColor; font.pixelSize: 13 }

            Text { text: "定位误差:"; color: root.textLabelColor; font.pixelSize: 13; Layout.preferredWidth: 60 }
            Text { text: hub.posStdM.toFixed(2) + " m"; color: root.textColor; font.pixelSize: 13 }

            Text { text: "步态动作:"; color: root.textLabelColor; font.pixelSize: 13; Layout.preferredWidth: 60 }
            Text { text: hub.currentActivity; color: root.textColor; font.pixelSize: 13 }

            Text { text: "步长系数:"; color: root.textLabelColor; font.pixelSize: 13; Layout.preferredWidth: 60 }
            Text { text: hub.estimatedStrideScale.toFixed(2); color: root.textColor; font.pixelSize: 13 }

            Text { text: "地图纠偏:"; color: root.textLabelColor; font.pixelSize: 13; Layout.preferredWidth: 60 }
            Text { text: hub.mapClamped ? "已纠偏" : "正常"; color: hub.mapClamped ? "#FFB300" : root.textColor; font.pixelSize: 13 }
        }
    }
}

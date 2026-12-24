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

    readonly property real uiScale: Math.max(2.0, Math.min(8.0, Math.min(width / 230, height / 165)))
    readonly property int bodyFontSize: Math.max(8, Math.round(13 * uiScale))
    readonly property int titleFontSize: Math.max(10, Math.round(15 * uiScale))

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Math.round(12 * root.uiScale)
        spacing: Math.round(8 * root.uiScale)

        Text {
            text: "Hi3861 状态"
            color: "white"
            font.pixelSize: root.titleFontSize
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            rowSpacing: Math.round(6 * root.uiScale)
            columnSpacing: Math.round(12 * root.uiScale)

            Text { text: "连接状态:"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize; Layout.preferredWidth: Math.round(80 * root.uiScale) }
            Text {
                text: hub.caneOnline ? "已连接" : "离线"
                color: hub.caneOnline ? "#00FF00" : "#FF5555"
                font.pixelSize: root.bodyFontSize
            }

            Text { text: "雷达距离:"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize; Layout.preferredWidth: Math.round(80 * root.uiScale) }
            Text {
                text: hub.caneOnline
                    ? (hub.caneDistCm >= 900 ? "无障碍" : hub.caneDistCm + " cm")
                    : "--"
                color: root.textColor
                font.pixelSize: root.bodyFontSize
            }

            Text { text: "包速率:"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize; Layout.preferredWidth: Math.round(80 * root.uiScale) }
            Text { text: hub.canePacketRateHz.toFixed(1) + " Hz"; color: root.textColor; font.pixelSize: root.bodyFontSize }

            Text { text: "数据吞吐量:"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize; Layout.preferredWidth: Math.round(80 * root.uiScale) }
            Text { text: hub.caneThroughputKBps.toFixed(2) + " KB/s"; color: root.textColor; font.pixelSize: root.bodyFontSize }

            Text { text: "丢包率:"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize; Layout.preferredWidth: Math.round(80 * root.uiScale) }
            Text { text: hub.caneLossRate.toFixed(2) + "%"; color: root.textColor; font.pixelSize: root.bodyFontSize }
        }
    }
}

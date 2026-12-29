import QtQuick
import QtQuick.Layouts

Rectangle {
    id: root
    color: root.showBackground ? "#141A2B" : "transparent"
    border.color: root.showBackground ? "#2A3C5A" : "transparent"
    border.width: root.showBackground ? 1 : 0
    radius: 8

    property bool showBackground: true
    property color textColor: "#E0E6F0"
    property color textLabelColor: "#8892B0"

    readonly property real hScale: Math.max(0.5, Math.min(5.0, width / 330))
    readonly property real vScale: Math.max(0.5, Math.min(5.0, height / 300))
    readonly property real uiScale: Math.min(hScale, vScale)
    readonly property int bodyFontSize: Math.max(8, Math.round(13 * uiScale))
    readonly property int titleFontSize: Math.max(10, Math.round(15 * uiScale))

    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: Math.round(12 * root.hScale)
        anchors.rightMargin: Math.round(12 * root.hScale)
        anchors.topMargin: Math.round(12 * root.vScale)
        anchors.bottomMargin: Math.round(12 * root.vScale)
        spacing: Math.round(8 * root.vScale)

        Text {
            text: "Hi3861 状态"
            color: "white"
            font.pixelSize: root.titleFontSize
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            rowSpacing: Math.round(6 * root.vScale)
            columnSpacing: Math.round(16 * root.hScale)

            Text { text: "连接状态:"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize }
            Text {
                Layout.fillWidth: true
                elide: Text.ElideRight
                text: hub.caneOnline ? "已连接" : "离线"
                color: hub.caneOnline ? "#00FF00" : "#FF5555"
                font.pixelSize: root.bodyFontSize
            }

            Text { text: "雷达距离:"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize }
            Text {
                Layout.fillWidth: true
                elide: Text.ElideRight
                text: hub.caneOnline
                    ? (hub.caneDistCm >= 900 ? "无障碍" : hub.caneDistCm + " cm")
                    : "--"
                color: root.textColor
                font.pixelSize: root.bodyFontSize
            }

            Text { text: "包速率:"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize }
            Text { Layout.fillWidth: true; elide: Text.ElideRight; text: hub.canePacketRateHz.toFixed(1) + " Hz"; color: root.textColor; font.pixelSize: root.bodyFontSize }

            Text { text: "数据吞吐量:"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize }
            Text { Layout.fillWidth: true; elide: Text.ElideRight; text: hub.caneThroughputKBps.toFixed(2) + " KB/s"; color: root.textColor; font.pixelSize: root.bodyFontSize }

            Text { text: "丢包率:"; color: root.textLabelColor; font.pixelSize: root.bodyFontSize }
            Text { Layout.fillWidth: true; elide: Text.ElideRight; text: hub.caneLossRate.toFixed(2) + "%"; color: root.textColor; font.pixelSize: root.bodyFontSize }
        }
    }
}

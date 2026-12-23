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

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 8

        Text {
            text: "Hi3861 状态"
            color: "white"
            font.pixelSize: 15
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            rowSpacing: 6
            columnSpacing: 12

            Text { text: "连接状态:"; color: root.textLabelColor; font.pixelSize: 13; Layout.preferredWidth: 80 }
            Text {
                text: hub.caneOnline ? "已连接" : "离线"
                color: hub.caneOnline ? "#00FF00" : "#FF5555"
                font.pixelSize: 13
            }

            Text { text: "雷达距离:"; color: root.textLabelColor; font.pixelSize: 13; Layout.preferredWidth: 80 }
            Text {
                text: hub.caneOnline
                    ? (hub.caneDistCm >= 900 ? "无障碍" : hub.caneDistCm + " cm")
                    : "--"
                color: root.textColor
                font.pixelSize: 13
            }

            Text { text: "包速率:"; color: root.textLabelColor; font.pixelSize: 13; Layout.preferredWidth: 80 }
            Text { text: hub.canePacketRateHz.toFixed(1) + " Hz"; color: root.textColor; font.pixelSize: 13 }

            Text { text: "数据吞吐量:"; color: root.textLabelColor; font.pixelSize: 13; Layout.preferredWidth: 80 }
            Text { text: hub.caneThroughputKBps.toFixed(2) + " KB/s"; color: root.textColor; font.pixelSize: 13 }

            Text { text: "丢包率:"; color: root.textLabelColor; font.pixelSize: 13; Layout.preferredWidth: 80 }
            Text { text: hub.caneLossRate.toFixed(2) + "%"; color: root.textColor; font.pixelSize: 13 }
        }
    }
}

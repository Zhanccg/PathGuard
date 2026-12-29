import QtQuick
import QtQuick.Layouts

Item {
    id: root

    readonly property color emerald: "#00E676"
    readonly property color purple: "#B388FF"
    readonly property int maxSamples: 150
    property var samples: []

    Connections {
        target: hub
        function onGaitTraceChanged() {
            var arr = root.samples
            arr.push({
                mvp: hub.gaitModelProb,
                gz: hub.gaitGzDegS
            })
            while (arr.length > root.maxSamples)
                arr.shift()
            root.samples = arr
        }
    }

    Timer {
        interval: 33
        repeat: true
        running: true
        onTriggered: {
            mvpCanvas.requestPaint()
            gzCanvas.requestPaint()
        }
    }

    function xAt(i, padL, plotW, n) {
        return padL + plotW * (root.maxSamples - n + i) / (root.maxSamples - 1)
    }

    function paintMvp(ctx, w, h) {
        ctx.clearRect(0, 0, w, h)
        if (w < 60 || h < 30) return

        var padL = 40
        var padR = 8
        var padT = 4
        var padB = 4
        var plotW = w - padL - padR
        var topY = padT
        var topH = h - padT - padB
        var bottom = topY + topH
        var data = root.samples
        var n = data.length

        // 4 条背景线：0% / 33% / 67% / 100%
        ctx.lineWidth = 1
        ctx.font = "11px sans-serif"
        ctx.textAlign = "right"
        ctx.textBaseline = "middle"
        var topTicks = [[0.0, "0%"], [1 / 3, "33%"], [2 / 3, "67%"], [1.0, "100%"]]
        for (var t = 0; t < topTicks.length; ++t) {
            var ty = bottom - topTicks[t][0] * topH
            ctx.strokeStyle = "#2A3C5A"
            ctx.beginPath()
            ctx.moveTo(padL, ty)
            ctx.lineTo(padL + plotW, ty)
            ctx.stroke()
            ctx.fillStyle = "#8892B0"
            ctx.fillText(topTicks[t][1], padL - 4, ty)
        }

        // 0.71 白色虚线门限
        var threshold = hub.gaitGateThreshold
        var thY = bottom - threshold * topH
        ctx.save()
        ctx.setLineDash([4, 3])
        ctx.strokeStyle = "rgba(255, 255, 255, 0.85)"
        ctx.beginPath()
        ctx.moveTo(padL, thY)
        ctx.lineTo(padL + plotW, thY)
        ctx.stroke()
        ctx.restore()
        ctx.fillStyle = "rgba(255, 255, 255, 0.85)"
        ctx.textAlign = "left"
        ctx.textBaseline = "bottom"
        ctx.fillText(threshold.toFixed(2), padL + 4, thY - 2)

        // mvp 折线
        if (n >= 2) {
            ctx.strokeStyle = root.emerald
            ctx.lineWidth = 2
            ctx.lineJoin = "round"
            ctx.beginPath()
            for (var b = 0; b < n; ++b) {
                var mvpy = Math.max(0, Math.min(1, data[b].mvp))
                var px = root.xAt(b, padL, plotW, n)
                var py = bottom - mvpy * topH
                if (b === 0) ctx.moveTo(px, py)
                else ctx.lineTo(px, py)
            }
            ctx.stroke()
        }

        ctx.fillStyle = "#8892B0"
        ctx.font = "13px sans-serif"
        ctx.textAlign = "center"
        ctx.textBaseline = "middle"
        if (n === 0) ctx.fillText("等待 IMU 数据…", padL + plotW / 2, topY + topH / 2)
    }

    function paintGz(ctx, w, h) {
        ctx.clearRect(0, 0, w, h)
        if (w < 60 || h < 30) return

        var padL = 44
        var padR = 8
        var padT = 4
        var padB = 4
        var plotW = w - padL - padR
        var topY = padT
        var botH = h - padT - padB
        var bottom = topY + botH
        var mid = topY + botH / 2
        var data = root.samples
        var n = data.length

        // 4 条背景线：-100 / -33 / +33 / +100
        ctx.lineWidth = 1
        ctx.font = "11px sans-serif"
        ctx.textAlign = "right"
        ctx.textBaseline = "middle"
        var gzTicks = [[100, "+100"], [100 / 3, "+33"], [-100 / 3, "-33"], [-100, "-100"]]
        for (var g = 0; g < gzTicks.length; ++g) {
            var ty = mid - (gzTicks[g][0] / 100) * (botH / 2)
            ctx.strokeStyle = "#2A3C5A"
            ctx.beginPath()
            ctx.moveTo(padL, ty)
            ctx.lineTo(padL + plotW, ty)
            ctx.stroke()
            ctx.fillStyle = "#8892B0"
            ctx.fillText(gzTicks[g][1], padL - 4, ty)
        }

        // 0 居中参考线
        ctx.strokeStyle = "#3A4A6A"
        ctx.beginPath()
        ctx.moveTo(padL, mid)
        ctx.lineTo(padL + plotW, mid)
        ctx.stroke()
        ctx.fillStyle = "#8892B0"
        ctx.fillText("0", padL - 4, mid)

        // gz 折线
        if (n >= 2) {
            var gzY = function(v) {
                var clamped = Math.max(-100, Math.min(100, v))
                return mid - (clamped / 100) * (botH / 2)
            }

            ctx.strokeStyle = root.purple
            ctx.lineWidth = 1.8
            ctx.lineJoin = "round"
            ctx.beginPath()
            for (var d = 0; d < n; ++d) {
                var gx = root.xAt(d, padL, plotW, n)
                var gy = gzY(data[d].gz)
                if (d === 0) ctx.moveTo(gx, gy)
                else ctx.lineTo(gx, gy)
            }
            ctx.stroke()
        }

        ctx.fillStyle = "#8892B0"
        ctx.font = "13px sans-serif"
        ctx.textAlign = "center"
        ctx.textBaseline = "middle"
        if (n === 0) ctx.fillText("等待 IMU 数据…", padL + plotW / 2, mid)
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 10

        // ==================== 上图：模型决策轨 ====================
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 4

            RowLayout {
                Layout.fillWidth: true
                spacing: 12

                Text {
                    text: "模型决策"
                    color: "#FFFFFF"
                    font.pixelSize: 15
                    font.bold: true
                }
                Rectangle {
                    Layout.preferredWidth: 14
                    Layout.preferredHeight: 2
                    color: root.emerald
                    Layout.alignment: Qt.AlignVCenter
                }
                Text { text: "向前走把握(0% ~ 100%)"; color: "#A0B0D0"; font.pixelSize: 12 }
                Rectangle {
                    Layout.preferredWidth: 14
                    Layout.preferredHeight: 1
                    color: "#FFFFFF"
                    Layout.alignment: Qt.AlignVCenter
                }
                Text { text: "0.71 判定线"; color: "#A0B0D0"; font.pixelSize: 12 }
                Item { Layout.fillWidth: true }

                Text {
                    visible: !hub.gaitModelActive
                    text: "步态模型未启用"
                    color: "#FFB300"
                    font.pixelSize: 12
                }

            }

            Canvas {
                id: mvpCanvas
                Layout.fillWidth: true
                Layout.fillHeight: true
                antialiasing: true
                renderStrategy: Canvas.Cooperative
                onPaint: paintMvp(getContext("2d"), width, height)
            }
        }

        // ==================== 下图：转向监测 ====================
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 4

            RowLayout {
                Layout.fillWidth: true
                spacing: 12

                Text {
                    text: "转向监测"
                    color: "#FFFFFF"
                    font.pixelSize: 15
                    font.bold: true
                }
                Rectangle {
                    Layout.preferredWidth: 14
                    Layout.preferredHeight: 2
                    color: root.purple
                    Layout.alignment: Qt.AlignVCenter
                }
                Text { text: "转向快慢 (-100 ~ +100 °/s)，0 居中"; color: "#A0B0D0"; font.pixelSize: 12 }

                Item { Layout.fillWidth: true }
            }

            Canvas {
                id: gzCanvas
                Layout.fillWidth: true
                Layout.fillHeight: true
                antialiasing: true
                renderStrategy: Canvas.Cooperative
                onPaint: paintGz(getContext("2d"), width, height)
            }
        }
    }
}

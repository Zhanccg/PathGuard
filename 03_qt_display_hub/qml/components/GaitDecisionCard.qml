import QtQuick
import QtQuick.Layouts

Rectangle {
    id: root
    color: "#141A2B"
    border.color: "#2A3C5A"
    border.width: 1
    radius: 8
    clip: true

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
                mv: hub.gaitGateOpen ? 1 : 0,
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
        if (w < 60 || h < 40) return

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

        ctx.fillStyle = "#0F1626"
        ctx.fillRect(padL, topY, plotW, topH)

        // mv 门控高光（mv == 1 铺极淡翠绿背景）
        ctx.fillStyle = "rgba(0, 230, 118, 0.10)"
        for (var i = 0; i < n; ++i) {
            if (data[i].mv === 1) {
                var x0 = root.xAt(i, padL, plotW, n)
                var x1 = (i + 1 < n) ? root.xAt(i + 1, padL, plotW, n)
                                     : x0 + plotW / (root.maxSamples - 1)
                ctx.fillRect(x0, topY, Math.max(1, x1 - x0), topH)
            }
        }

        ctx.lineWidth = 1
        ctx.font = "11px sans-serif"
        ctx.textAlign = "right"
        ctx.textBaseline = "middle"
        var topTicks = [[1.0, 0.0], [0.5, 0.5], [0.0, 1.0]]
        for (var t = 0; t < topTicks.length; ++t) {
            var ty = topY + topTicks[t][1] * topH
            ctx.strokeStyle = "#2A3C5A"
            ctx.beginPath()
            ctx.moveTo(padL, ty)
            ctx.lineTo(padL + plotW, ty)
            ctx.stroke()
            ctx.fillStyle = "#8892B0"
            ctx.fillText(topTicks[t][0].toFixed(1), padL - 4, ty)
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

        // mvp 连续实线 + 渐变面积填充
        if (n >= 2) {
            var grad = ctx.createLinearGradient(0, topY, 0, bottom)
            grad.addColorStop(0, "rgba(0, 230, 118, 0.32)")
            grad.addColorStop(1, "rgba(0, 230, 118, 0.02)")
            ctx.fillStyle = grad
            ctx.beginPath()
            ctx.moveTo(root.xAt(0, padL, plotW, n), bottom)
            for (var a = 0; a < n; ++a) {
                var mvp = Math.max(0, Math.min(1, data[a].mvp))
                ctx.lineTo(root.xAt(a, padL, plotW, n), bottom - mvp * topH)
            }
            ctx.lineTo(root.xAt(n - 1, padL, plotW, n), bottom)
            ctx.closePath()
            ctx.fill()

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
        ctx.font = "11px sans-serif"
        ctx.textAlign = "center"
        ctx.textBaseline = "bottom"
        ctx.fillText("模型决策轨 mvp (0.00 ~ 1.00)", padL + plotW / 2, topY + 12)
    }

    function paintGz(ctx, w, h) {
        ctx.clearRect(0, 0, w, h)
        if (w < 60 || h < 40) return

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

        ctx.fillStyle = "#0F1626"
        ctx.fillRect(padL, topY, plotW, botH)

        ctx.lineWidth = 1
        ctx.font = "11px sans-serif"
        ctx.textAlign = "right"
        ctx.textBaseline = "middle"
        var gzTicks = [[100, topY, "+100"], [0, mid, "0"], [-100, bottom, "-100"]]
        for (var g = 0; g < gzTicks.length; ++g) {
            ctx.strokeStyle = gzTicks[g][0] === 0 ? "#3A4A6A" : "#2A3C5A"
            ctx.beginPath()
            ctx.moveTo(padL, gzTicks[g][1])
            ctx.lineTo(padL + plotW, gzTicks[g][1])
            ctx.stroke()
            ctx.fillStyle = "#8892B0"
            ctx.fillText(gzTicks[g][2], padL - 4, gzTicks[g][1])
        }

        if (n >= 2) {
            var gzY = function(v) {
                var clamped = Math.max(-100, Math.min(100, v))
                return mid - (clamped / 100) * (botH / 2)
            }

            ctx.fillStyle = "rgba(179, 136, 255, 0.18)"
            ctx.beginPath()
            ctx.moveTo(root.xAt(0, padL, plotW, n), mid)
            for (var c = 0; c < n; ++c) {
                ctx.lineTo(root.xAt(c, padL, plotW, n), gzY(data[c].gz))
            }
            ctx.lineTo(root.xAt(n - 1, padL, plotW, n), mid)
            ctx.closePath()
            ctx.fill()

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
        ctx.font = "11px sans-serif"
        ctx.textAlign = "center"
        ctx.textBaseline = "bottom"
        ctx.fillText("转向监测轨 gz (-100 ~ +100 °/s)", padL + plotW / 2, topY + 12)
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 6

        RowLayout {
            Layout.fillWidth: true
            spacing: 12

            Text {
                text: "步态门控监测"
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
            Text { text: "mvp 模型概率"; color: "#8892B0"; font.pixelSize: 12 }
            Rectangle {
                Layout.preferredWidth: 14
                Layout.preferredHeight: 1
                color: "#FFFFFF"
                Layout.alignment: Qt.AlignVCenter
            }
            Text { text: "0.71 门限"; color: "#8892B0"; font.pixelSize: 12 }
            Rectangle {
                Layout.preferredWidth: 14
                Layout.preferredHeight: 2
                color: root.purple
                Layout.alignment: Qt.AlignVCenter
            }
            Text { text: "gz 转向 °/s"; color: "#8892B0"; font.pixelSize: 12 }

            Item { Layout.fillWidth: true }

            Text {
                visible: !hub.gaitModelActive
                text: "步态模型未启用"
                color: "#FFB300"
                font.pixelSize: 12
            }
            Text {
                visible: hub.gaitModelActive
                text: hub.gaitGateOpen ? "门控: 打开" : "门控: 锁死"
                color: hub.gaitGateOpen ? root.emerald : "#8892B0"
                font.pixelSize: 12
                font.bold: hub.gaitGateOpen
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 16

            Canvas {
                id: mvpCanvas
                Layout.fillWidth: true
                Layout.fillHeight: true
                antialiasing: true
                renderStrategy: Canvas.Cooperative
                onPaint: paintMvp(getContext("2d"), width, height)
            }

            Rectangle {
                Layout.preferredWidth: 1
                Layout.fillHeight: true
                color: "#2A3C5A"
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

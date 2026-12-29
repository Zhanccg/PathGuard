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
        onTriggered: canvas.requestPaint()
    }

    RowLayout {
        id: header
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.margins: 12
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

    Canvas {
        id: canvas
        anchors.top: header.bottom
        anchors.topMargin: 6
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: 10
        antialiasing: true
        renderStrategy: Canvas.Cooperative

        onPaint: {
            var ctx = getContext("2d")
            var w = width
            var h = height
            ctx.clearRect(0, 0, w, h)
            if (w < 60 || h < 60) return

            var padL = 40
            var padR = 8
            var padT = 4
            var padB = 4
            var plotW = w - padL - padR
            var totalH = h - padT - padB
            var topH = totalH * 0.54
            var gap = totalH * 0.12
            var botH = totalH - topH - gap

            var topY = padT
            var topBottom = padT + topH
            var botY = topBottom + gap
            var botBottom = botY + botH
            var botMid = botY + botH / 2

            var data = root.samples
            var n = data.length
            var xAt = function(i) {
                return padL + plotW * (root.maxSamples - n + i) / (root.maxSamples - 1)
            }

            // ---------- 上轨：模型决策轨 (0.00 ~ 1.00) ----------
            ctx.fillStyle = "#0F1626"
            ctx.fillRect(padL, topY, plotW, topH)

            // mv 门控高光（mv == 1 铺极淡翠绿背景）
            ctx.fillStyle = "rgba(0, 230, 118, 0.10)"
            for (var i = 0; i < n; ++i) {
                if (data[i].mv === 1) {
                    var x0 = xAt(i)
                    var x1 = (i + 1 < n) ? xAt(i + 1) : x0 + plotW / (root.maxSamples - 1)
                    ctx.fillRect(x0, topY, Math.max(1, x1 - x0), topH)
                }
            }

            // 网格与刻度
            ctx.strokeStyle = "#2A3C5A"
            ctx.lineWidth = 1
            ctx.fillStyle = "#8892B0"
            ctx.font = "11px sans-serif"
            ctx.textAlign = "right"
            ctx.textBaseline = "middle"
            var topTicks = [[1.0, 0.0], [0.5, 0.5], [0.0, 1.0]]
            for (var t = 0; t < topTicks.length; ++t) {
                var ty = topY + topTicks[t][1] * topH
                ctx.beginPath()
                ctx.moveTo(padL, ty)
                ctx.lineTo(padL + plotW, ty)
                ctx.stroke()
                ctx.fillText(topTicks[t][0].toFixed(1), padL - 4, ty)
            }

            // 0.71 白色虚线门限
            var threshold = hub.gaitGateThreshold
            var thY = topBottom - threshold * topH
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
                    var px = xAt(b)
                    var py = topBottom - mvpy * topH
                    if (b === 0) ctx.moveTo(px, py)
                    else ctx.lineTo(px, py)
                }
                ctx.stroke()
            }

            // ---------- 下轨：转向监测轨 (-100 ~ +100 °/s，0 居中) ----------
            ctx.fillStyle = "#0F1626"
            ctx.fillRect(padL, botY, plotW, botH)

            ctx.lineWidth = 1
            ctx.strokeStyle = "#2A3C5A"
            ctx.textAlign = "right"
            ctx.textBaseline = "middle"
            ctx.fillStyle = "#8892B0"
            var gzTicks = [[100, botY], [0, botMid], [-100, botBottom]]
            for (var g = 0; g < gzTicks.length; ++g) {
                ctx.strokeStyle = gzTicks[g][0] === 0 ? "#3A4A6A" : "#2A3C5A"
                ctx.beginPath()
                ctx.moveTo(padL, gzTicks[g][1])
                ctx.lineTo(padL + plotW, gzTicks[g][1])
                ctx.stroke()
                ctx.fillText(gzTicks[g][0] === 0 ? "0" : (gzTicks[g][0] > 0 ? "+100" : "-100"),
                             padL - 4, gzTicks[g][1])
            }

            // gz 折线
            if (n >= 2) {
                var gzY = function(v) {
                    var clamped = Math.max(-100, Math.min(100, v))
                    return botMid - (clamped / 100) * (botH / 2)
                }

                ctx.strokeStyle = root.purple
                ctx.lineWidth = 1.8
                ctx.lineJoin = "round"
                ctx.beginPath()
                for (var d = 0; d < n; ++d) {
                    var gx = xAt(d)
                    var gy = gzY(data[d].gz)
                    if (d === 0) ctx.moveTo(gx, gy)
                    else ctx.lineTo(gx, gy)
                }
                ctx.stroke()
            }

            if (n === 0) {
                ctx.fillStyle = "#8892B0"
                ctx.font = "13px sans-serif"
                ctx.textAlign = "center"
                ctx.textBaseline = "middle"
                ctx.fillText("等待 IMU 数据…", padL + plotW / 2, botMid)
            }
        }
    }
}

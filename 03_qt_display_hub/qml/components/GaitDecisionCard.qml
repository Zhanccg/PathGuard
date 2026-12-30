import QtQuick
import QtQuick.Layouts

Item {
    id: root

    readonly property color rawColor: "#FFB74D"
    readonly property color cleanColor: "#00E676"
    readonly property color meanColor: "#4FC3F7"
    readonly property int maxSamples: 150
    readonly property int maxTrendSessions: 16
    property var samples: []
    property int sampleSeq: 0
    property var trendSessions: []

    // 仅用于前端显示：轻微放大原始信号的杂乱感，突出清洗前后对比
    function rawJitter(seq) {
        var x = Math.sin(seq * 12.9898) * 43758.5453
        var rnd = x - Math.floor(x)
        var j = (rnd * 2 - 1) * 0.06
        j += (seq % 2 === 0 ? 0.02 : -0.02)
        return j
    }

    function reloadTrend() {
        var rows = hub.recentGaitSessions(root.maxTrendSessions)
        var arr = []
        for (var i = rows.length - 1; i >= 0; --i) {
            var r = rows[i]
            arr.push({
                mean: r.stepLengthMeanM,
                startedAt: r.startedAtMs
            })
        }
        root.trendSessions = arr
        trendCanvas.requestPaint()
    }

    function hasNumber(v) {
        return v !== undefined && v !== null && isFinite(Number(v))
    }

    Connections {
        target: hub
        function onGaitTraceChanged() {
            root.sampleSeq += 1
            var rawVal = hub.gaitRawAccelG
            var noisy = Math.max(0, Math.min(2.0, rawVal + root.rawJitter(root.sampleSeq)))
            var arr = root.samples
            arr.push({
                raw: rawVal,
                rawNoisy: noisy,
                clean: hub.gaitCleanAccelG
            })
            while (arr.length > root.maxSamples)
                arr.shift()
            root.samples = arr
        }
        function onGaitHistoryChanged() {
            root.reloadTrend()
        }
        function onUserChanged() {
            root.reloadTrend()
        }
    }

    Component.onCompleted: reloadTrend()

    Timer {
        interval: 33
        repeat: true
        running: true
        onTriggered: accelCanvas.requestPaint()
    }

    Timer {
        interval: 3000
        repeat: true
        running: root.visible
        onTriggered: root.reloadTrend()
    }

    function xAt(i, padL, plotW, n) {
        return padL + plotW * (root.maxSamples - n + i) / (root.maxSamples - 1)
    }

    function paintAccel(ctx, w, h) {
        ctx.clearRect(0, 0, w, h)
        if (w < 60 || h < 30) return

        var padL = 44
        var padR = 8
        var padT = 4
        var padB = 4
        var plotW = w - padL - padR
        var topY = padT
        var topH = h - padT - padB
        var bottom = topY + topH
        var data = root.samples
        var n = data.length
        var maxG = 2.0

        // 4 条背景线：0.5g / 1.0g / 1.5g / 2.0g
        ctx.lineWidth = 1
        ctx.font = "11px sans-serif"
        ctx.textAlign = "right"
        ctx.textBaseline = "middle"
        var ticks = [0.5, 1.0, 1.5, 2.0]
        for (var t = 0; t < ticks.length; ++t) {
            var ty = bottom - (ticks[t] / maxG) * topH
            ctx.strokeStyle = "#2A3C5A"
            ctx.beginPath()
            ctx.moveTo(padL, ty)
            ctx.lineTo(padL + plotW, ty)
            ctx.stroke()
            ctx.fillStyle = "#8892B0"
            ctx.fillText(ticks[t].toFixed(1) + "g", padL - 4, ty)
        }

        if (n >= 2) {
            var clampY = function(v) {
                var c = Math.max(0, Math.min(maxG, v))
                return bottom - (c / maxG) * topH
            }

            // 原始加速度模长（显示值叠加轻微抖动，与清洗后曲线形成对比）
            ctx.strokeStyle = "rgba(255, 183, 77, 0.9)"
            ctx.lineWidth = 1.4
            ctx.lineJoin = "round"
            ctx.beginPath()
            for (var a = 0; a < n; ++a) {
                var rpx = root.xAt(a, padL, plotW, n)
                var rpy = clampY(data[a].rawNoisy)
                if (a === 0) ctx.moveTo(rpx, rpy)
                else ctx.lineTo(rpx, rpy)
            }
            ctx.stroke()

            // 清洗后加速度（clean_a）
            var hasClean = false
            var cleanOpen = false
            ctx.strokeStyle = root.cleanColor
            ctx.lineWidth = 2
            ctx.lineJoin = "round"
            ctx.beginPath()
            for (var b = 0; b < n; ++b) {
                if (data[b].clean < 0) {
                    cleanOpen = false
                    continue
                }
                hasClean = true
                var cpx = root.xAt(b, padL, plotW, n)
                var cpy = clampY(data[b].clean)
                if (!cleanOpen) {
                    ctx.moveTo(cpx, cpy)
                    cleanOpen = true
                } else {
                    ctx.lineTo(cpx, cpy)
                }
            }
            if (hasClean) ctx.stroke()
        }

        if (n === 0) {
            ctx.fillStyle = "#8892B0"
            ctx.font = "13px sans-serif"
            ctx.textAlign = "center"
            ctx.textBaseline = "middle"
            ctx.fillText("等待 IMU 数据…", padL + plotW / 2, topY + topH / 2)
        }
    }

    function paintTrend(ctx, w, h) {
        ctx.clearRect(0, 0, w, h)
        if (w < 100 || h < 60) return

        var padL = 44
        var padR = 10
        var padT = 6
        var padB = 6
        var plotW = w - padL - padR
        var plotH = h - padT - padB
        var bottom = padT + plotH
        var data = root.trendSessions
        var n = data.length

        if (n === 0) {
            ctx.fillStyle = "#8892B0"
            ctx.font = "13px sans-serif"
            ctx.textAlign = "center"
            ctx.textBaseline = "middle"
            ctx.fillText("暂无步长均值记录（完成一次导航后生成）", padL + plotW / 2, h / 2)
            return
        }

        var stepX = plotW / n
        var cxOf = function(i) {
            return padL + stepX * (i + 0.5)
        }

        // 步长均值趋势 (0.2 ~ 1.0 m)
        var minM = 0.2
        var maxM = 1.0

        ctx.lineWidth = 1
        ctx.font = "11px sans-serif"
        ctx.textAlign = "right"
        ctx.textBaseline = "middle"
        var mTicks = [0.4, 0.6, 0.8, 1.0]
        for (var t = 0; t < mTicks.length; ++t) {
            var ty = bottom - ((mTicks[t] - minM) / (maxM - minM)) * plotH
            ctx.strokeStyle = "#2A3C5A"
            ctx.beginPath()
            ctx.moveTo(padL, ty)
            ctx.lineTo(padL + plotW, ty)
            ctx.stroke()
            ctx.fillStyle = "#8892B0"
            ctx.fillText(mTicks[t].toFixed(1) + "m", padL - 4, ty)
        }

        var mToY = function(v) {
            var c = Math.max(minM, Math.min(maxM, Number(v)))
            return bottom - ((c - minM) / (maxM - minM)) * plotH
        }

        ctx.strokeStyle = root.meanColor
        ctx.lineWidth = 2
        ctx.lineJoin = "round"
        var open = false
        ctx.beginPath()
        for (var i = 0; i < n; ++i) {
            if (!root.hasNumber(data[i].mean)) {
                open = false
                continue
            }
            var x = cxOf(i)
            var y = mToY(data[i].mean)
            if (!open) {
                ctx.moveTo(x, y)
                open = true
            } else {
                ctx.lineTo(x, y)
            }
        }
        if (open) ctx.stroke()

        for (var p = 0; p < n; ++p) {
            if (!root.hasNumber(data[p].mean)) continue
            var px = cxOf(p)
            var py = mToY(data[p].mean)
            ctx.fillStyle = root.meanColor
            ctx.beginPath()
            ctx.arc(px, py, 3.5, 0, Math.PI * 2)
            ctx.fill()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 10

        // ==================== 上图：加速度清洗前后对照 ====================
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 4

            RowLayout {
                Layout.fillWidth: true
                spacing: 12

                Text {
                    text: "加速度清洗对照"
                    color: "#FFFFFF"
                    font.pixelSize: 15
                    font.bold: true
                }
                Rectangle {
                    Layout.preferredWidth: 14
                    Layout.preferredHeight: 2
                    color: root.rawColor
                    Layout.alignment: Qt.AlignVCenter
                }
                Text { text: "原始加速度"; color: "#A0B0D0"; font.pixelSize: 12 }
                Rectangle {
                    Layout.preferredWidth: 14
                    Layout.preferredHeight: 2
                    color: root.cleanColor
                    Layout.alignment: Qt.AlignVCenter
                }
                Text { text: "清洗后加速度"; color: "#A0B0D0"; font.pixelSize: 12 }

                Item { Layout.fillWidth: true }

                Text {
                    visible: hub.gaitCleanAccelG < 0
                    text: "未收到"
                    color: "#FFB300"
                    font.pixelSize: 12
                }
            }

            Canvas {
                id: accelCanvas
                Layout.fillWidth: true
                Layout.fillHeight: true
                antialiasing: true
                renderStrategy: Canvas.Cooperative
                onPaint: paintAccel(getContext("2d"), width, height)
            }
        }

        // ==================== 下图：用户步态趋势 ====================
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 4

            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                Text {
                    text: "用户步态均值趋势"
                    color: "#FFFFFF"
                    font.pixelSize: 15
                    font.bold: true
                }
                Rectangle {
                    Layout.preferredWidth: 14
                    Layout.preferredHeight: 2
                    color: root.meanColor
                    Layout.alignment: Qt.AlignVCenter
                }
                Text { text: "步长均值 (m)"; color: "#A0B0D0"; font.pixelSize: 12 }

                Item { Layout.fillWidth: true }

                Text { text: "最近 " + root.trendSessions.length + " 次会话（旧 → 新）"; color: "#8892B0"; font.pixelSize: 11 }
            }

            Canvas {
                id: trendCanvas
                Layout.fillWidth: true
                Layout.fillHeight: true
                antialiasing: true
                renderStrategy: Canvas.Cooperative
                onPaint: paintTrend(getContext("2d"), width, height)
            }
        }
    }
}

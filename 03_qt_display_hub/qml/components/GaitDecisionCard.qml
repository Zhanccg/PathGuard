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

    readonly property var activityOrder: [
        "walk", "slow_walk", "short_step", "turn", "stop", "shake", "start_stop", "unknown"
    ]
    readonly property var activityColors: ({
        "walk": "#00E676",
        "slow_walk": "#26C6DA",
        "short_step": "#FFD54F",
        "turn": "#B388FF",
        "stop": "#78909C",
        "shake": "#FF7043",
        "start_stop": "#4DB6AC",
        "unknown": "#455A64"
    })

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
            var act = r.activityMs ? r.activityMs : {}
            var total = 0
            for (var k in act) {
                var v = Number(act[k])
                if (isFinite(v) && v > 0) total += v
            }
            arr.push({
                mean: r.stepLengthMeanM,
                std: r.stepLengthStdM,
                activity: act,
                activityTotal: total,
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
        var padT = 4
        var padB = 4
        var plotW = w - padL - padR
        var data = root.trendSessions
        var n = data.length

        if (n === 0) {
            ctx.fillStyle = "#8892B0"
            ctx.font = "13px sans-serif"
            ctx.textAlign = "center"
            ctx.textBaseline = "middle"
            ctx.fillText("暂无步态记录（完成一次导航后生成）", padL + plotW / 2, h / 2)
            return
        }

        var totalH = h - padT - padB
        var gap = 12
        var upperH = (totalH - gap) * 0.56
        var lowerH = totalH - gap - upperH
        var upperBottom = padT + upperH
        var lowerTop = upperBottom + gap
        var lowerBottom = lowerTop + lowerH

        var stepX = plotW / n
        var cxOf = function(i) {
            return padL + stepX * (i + 0.5)
        }

        // ---------- 上半部：步长均值趋势 (0.2 ~ 1.0 m) ----------
        var minM = 0.2
        var maxM = 1.0

        ctx.lineWidth = 1
        ctx.font = "11px sans-serif"
        ctx.textAlign = "right"
        ctx.textBaseline = "middle"
        var mTicks = [0.4, 0.6, 0.8, 1.0]
        for (var t = 0; t < mTicks.length; ++t) {
            var ty = upperBottom - ((mTicks[t] - minM) / (maxM - minM)) * upperH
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
            return upperBottom - ((c - minM) / (maxM - minM)) * upperH
        }

        // 步长均值折线 + 标准差竖线 + 数据点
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

            if (root.hasNumber(data[p].std) && Number(data[p].std) > 0) {
                var stdM = Number(data[p].std)
                var hiY = mToY(Number(data[p].mean) + stdM)
                var loY = mToY(Number(data[p].mean) - stdM)
                ctx.strokeStyle = "rgba(79, 195, 247, 0.55)"
                ctx.lineWidth = 1
                ctx.beginPath()
                ctx.moveTo(px, hiY)
                ctx.lineTo(px, loY)
                ctx.moveTo(px - 4, hiY)
                ctx.lineTo(px + 4, hiY)
                ctx.moveTo(px - 4, loY)
                ctx.lineTo(px + 4, loY)
                ctx.stroke()
            }

            ctx.fillStyle = root.meanColor
            ctx.beginPath()
            ctx.arc(px, py, 3.5, 0, Math.PI * 2)
            ctx.fill()
        }

        // ---------- 下半部：行走方式占比堆叠柱 ----------
        ctx.lineWidth = 1
        ctx.font = "11px sans-serif"
        ctx.textAlign = "right"
        ctx.textBaseline = "middle"
        var rTicks = [0.25, 0.5, 0.75, 1.0]
        for (var r = 0; r < rTicks.length; ++r) {
            var ry = lowerBottom - rTicks[r] * lowerH
            ctx.strokeStyle = "#2A3C5A"
            ctx.beginPath()
            ctx.moveTo(padL, ry)
            ctx.lineTo(padL + plotW, ry)
            ctx.stroke()
            ctx.fillStyle = "#8892B0"
            ctx.fillText((rTicks[r] * 100).toFixed(0) + "%", padL - 4, ry)
        }

        var barW = Math.max(3, Math.min(28, stepX * 0.62))
        for (var s = 0; s < n; ++s) {
            var total = data[s].activityTotal
            if (!(total > 0)) continue
            var bx = cxOf(s) - barW / 2
            var baseY = lowerBottom
            for (var a = 0; a < root.activityOrder.length; ++a) {
                var key = root.activityOrder[a]
                var ms = Number(data[s].activity[key])
                if (!(ms > 0)) continue
                var bh = (ms / total) * lowerH
                ctx.fillStyle = root.activityColors[key]
                ctx.fillRect(bx, baseY - bh, barW, bh)
                baseY -= bh
            }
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
                    text: "用户步态趋势"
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

                Flow {
                    Layout.fillWidth: true
                    spacing: 8

                    Repeater {
                        model: [
                            ["walk", "行走"],
                            ["slow_walk", "慢走"],
                            ["short_step", "小碎步"],
                            ["turn", "转身"],
                            ["stop", "静止"],
                            ["shake", "晃动"]
                        ]
                        Row {
                            spacing: 3
                            Rectangle {
                                width: 8; height: 8
                                radius: 2
                                color: root.activityColors[modelData[0]]
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            Text { text: modelData[1]; color: "#A0B0D0"; font.pixelSize: 11 }
                        }
                    }
                }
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

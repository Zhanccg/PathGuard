import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: root
    width: 400
    height: 500

    // ================= 主题颜色配置 =================
    readonly property color bgColor:       "#1b2234"
    readonly property color borderColor:   "#2c3a58"
    readonly property color textColor:     "#ffffff"
    readonly property color subTextColor:  "#8892b0"
    readonly property color gridColor:     "#2c3a58"
    readonly property color beamColor:     "#3b82f6"
    readonly property color targetColor:   "#ff3333"
    readonly property color warningBg:     "#3a1a1a"
    readonly property color warningBorder: "#802020"

    property real targetAzimuth: hub.radarAzimuthDeg
    property real targetDistance: hub.radarDistM
    property real maxRange: 4.0
    property real sweepAngle: -halfFov
    property bool showBackground: true

    readonly property real fov: 120.0
    readonly property real halfFov: fov / 2.0

    NumberAnimation {
            target: root
            property: "sweepAngle"
            from: -halfFov
            to: +90
            duration: 2500
            loops: Animation.Infinite
            running: true
            easing.type: Easing.InOutQuad
        }

    // 模拟数据更新定时器
    // Timer {
    //     interval: 500
    //     running: true
    //     repeat: true
    //     onTriggered: {
    //         // 模拟目标在正前方左右轻微摆动
    //         root.targetAzimuth = 10.0 + Math.random() * 15.0;
    //         root.targetDistance = 1.2 + Math.random() * 0.8;
    //     }
    // }
    // ================= 整体背景卡片 =================
    Rectangle {
        anchors.fill: parent
        color: root.showBackground ? root.bgColor : "transparent"
        radius: 8
        border.color: root.showBackground ? root.borderColor : "transparent"
        border.width: root.showBackground ? 1 : 0
        clip: true

        // 雷达绘制区域
        Item {
            id: radarContainer
            anchors.top: parent.top
            anchors.topMargin: 10
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.max(0, Math.min(parent.width - 24, (parent.height - 20) / 0.77))
            height: width * 0.77
            z: 1

            Canvas {
                id: radarCanvas
                anchors.fill: parent
                renderStrategy: Canvas.Immediate
                onWidthChanged: requestPaint()
                onHeightChanged: requestPaint()
                onVisibleChanged: if (visible) requestPaint()

                Timer {
                    interval: 33
                    repeat: true
                    running: radarCanvas.visible
                    onTriggered: radarCanvas.requestPaint()
                }
                
                // 数据变化时重绘
                Connections {
                    target: hub
                    function onNavChanged() {
                        radarCanvas.requestPaint()
                    }
                    function onPoseChanged() {
                        radarCanvas.requestPaint()
                    }
                    function onRadarChanged() {
                        radarCanvas.requestPaint()
                    }
                    function onStatusChanged() {
                        radarCanvas.requestPaint()
                    }
                }

                onPaint: {
                    var ctx = getContext("2d");
                    ctx.clearRect(0, 0, width, height);
                    if (width < 24 || height < 24) return;

                    // 核心坐标系原点：底部中心
                    var cx = width / 2;
                    var cy = height - 10; 
                    var R = Math.max(1, Math.min(width / 2, height - 20)); // 雷达最大可视半径

                    ctx.save();
                    ctx.translate(cx, cy); // 将坐标系原点移动到圆心

                    var startRad = -Math.PI / 2 - root.halfFov * Math.PI / 180;
                    var endRad = -Math.PI / 2 + root.halfFov * Math.PI / 180;

                    // --- A. 画 FOV 视场光幕 (从上往下的渐变光柱) ---
                    var grad = ctx.createRadialGradient(0, 0, 0, 0, 0, R);
                    grad.addColorStop(0, "rgba(255, 255, 255, 0.0)"); // 中心透明
                    grad.addColorStop(1, "rgba(255, 255, 255, 0.0)"); // 边缘透明
                    
                    ctx.beginPath();
                    ctx.moveTo(0, 0);
                    // Canvas 角度：0度在3点钟方向，顺时针。
                    // 我们要画扇形：从 -150 度 到 30 度
                    ctx.arc(0, 0, R, startRad, endRad, false);
                    ctx.closePath();
                    ctx.fillStyle = grad;
                    ctx.fill();

                    ctx.save();
                    // ctx.shadowColor = "rgba(255, 255, 255, 0.5)";
                    // ctx.shadowBlur = 15;
                    ctx.strokeStyle = "rgba(255, 255, 255, 0.4)";
                    ctx.lineWidth = 2;
                    ctx.lineCap = "round";

                    ctx.beginPath();
                    ctx.moveTo(0, 0);
                    ctx.lineTo(R * Math.cos(startRad), R * Math.sin(startRad));
                    ctx.moveTo(0, 0);
                    ctx.lineTo(R * Math.cos(endRad), R * Math.sin(endRad));
                    ctx.moveTo(0, 0);
                    ctx.arc(0, 0, R, startRad, endRad, false);
                    ctx.stroke();
                    ctx.restore();

                    ctx.beginPath();
                    ctx.moveTo(0, 0);
                    ctx.arc(0, 0, R, startRad, endRad, false);
                    ctx.closePath();
                    ctx.clip(); // 限制绘制区域在扇形内

                    ctx.strokeStyle = "rgba(255, 255, 255, 0.4)";
                    ctx.lineWidth = 1;

                    // 1. 距离圈 (120度扇形，5条同心圆)
                    var rings = 5;
                    for (var i = 1; i <= rings; i++) {
                        var r = R * (i / rings);
                        ctx.beginPath();
                        ctx.arc(0, 0, r, startRad, endRad, false);
                        ctx.stroke();
                    }

                    // 2. 角度辐射线 (每 60 度一条，-60 到 +60)
                    for (var angle = -60; angle <= 60; angle += 60) {
                        if (angle === 0) continue; // 0度(正前方)可以单独加深，这里跳过统一画
                        
                        var rad = (angle - 90) * Math.PI / 180; // 转换为 Canvas 角度，正前方在 -90度(即 -Math.PI/2)
                        ctx.beginPath();
                        ctx.moveTo(0, 0);
                        ctx.lineTo(R * Math.cos(rad), R * Math.sin(rad));
                        ctx.stroke();
                    }

                    // 0度正前方线加深
                    ctx.strokeStyle = "rgba(255, 255, 255, 0.5)";
                    ctx.beginPath();
                    ctx.moveTo(0, 0);
                    ctx.lineTo(0, -R);
                    ctx.stroke();

                    // --- B. 画扫描线和拖尾光带 ---
                    // 当前扫描角转成 canvas 角度
                    var sweepRad = root.sweepAngle * Math.PI / 180 - Math.PI / 2;

                    // 拖尾方向：向右扫时拖尾在左（角度减小方向），反之亦然
                    var trailSign = -1;
                    var trailDeg  = 45;   // 拖尾总角度
                    var steps     = 55;   // 分段数，越多越平滑

                    ctx.save();

                    // 拖尾光带：分段扇形，越远离扫描线越透明
                    for (var s = 0; s < steps; s++) {
                        var a1 = sweepRad + trailSign * s * trailDeg * Math.PI / 180 / steps;
                        var a2 = sweepRad + trailSign * (s + 1) * trailDeg * Math.PI / 180 / steps;
                        var aStart = Math.min(a1, a2);
                        var aEnd   = Math.max(a1, a2);
                        var alpha  = 0.30 * (1 - s / steps);

                        ctx.beginPath();
                        ctx.moveTo(0, 0);
                        ctx.arc(0, 0, R, aStart, aEnd, false);
                        ctx.closePath();
                        ctx.fillStyle = "rgba(255, 255, 255, " + alpha + ")";
                        ctx.fill();
                    }

                    // 当前扫描亮线（白色泛光）
                    ctx.beginPath();
                    ctx.moveTo(0, 0);
                    ctx.lineTo(R * Math.cos(sweepRad), R * Math.sin(sweepRad));
                    ctx.strokeStyle = "rgba(255, 255, 255, 0.2)";
                    ctx.lineWidth = 2;
                    ctx.shadowColor = "rgba(255, 255, 255, 1.0)";
                    ctx.shadowBlur = 12;
                    ctx.stroke();
                    ctx.shadowBlur = 0;

                    ctx.restore();
                    

                    // --- C. 画目标点 ---
                    // // 坐标转换：正前方是 0 度，向右为正。
                    // // Math.sin 对应 x 轴，Math.cos 对应 y 轴
                    // var tRad = root.targetAzimuth * Math.PI / 180;
                    // var tDist = (root.targetDistance / root.maxRange) * R;
                    
                    // var tx = tDist * Math.sin(tRad);
                    // var ty = -tDist * Math.cos(tRad); // 负号因为屏幕 Y 轴向下

                    // // 拖尾效果（模拟雷达照射残影）
                    // // ctx.beginPath();
                    // // ctx.moveTo(0, 0);
                    // // ctx.lineTo(tx, ty);
                    // // ctx.strokeStyle = "rgba(255, 51, 51, 0.4)";
                    // // ctx.lineWidth = 2;
                    // // ctx.stroke();

                    // // 目标高亮圆点
                    // ctx.beginPath();
                    // ctx.arc(tx, ty, 6, 0, Math.PI * 2);
                    // ctx.fillStyle = root.targetColor;
                    
                    // // 外发光光晕
                    // ctx.shadowColor = root.targetColor;
                    // ctx.shadowBlur = 15;
                    // ctx.fill();
                    // ctx.shadowBlur = 0; // 重置阴影
                                        // 只有告警时才画目标红点
                    if (hub.radarValidity === 1 && hub.radarDistM < 9.0) {
                        var tRad = root.targetAzimuth * Math.PI / 180;
                        var tDist = Math.min(root.targetDistance, root.maxRange) / root.maxRange * R;
                        var tx = tDist * Math.sin(tRad);
                        var ty = -tDist * Math.cos(tRad);

                        ctx.beginPath();
                        ctx.arc(tx, ty, 6, 0, Math.PI * 2);
                        ctx.fillStyle = hub.alertLevel >= 2 ? "#ff3333"
                            : (hub.alertLevel === 1 ? "#ffaa00" : "#00E5FF");
                        ctx.shadowColor = ctx.fillStyle;
                        ctx.shadowBlur = 15;
                        ctx.fill();
                        ctx.shadowBlur = 0;
                    }

                    // 其他噪点 (模拟背景杂波)
                    // ctx.fillStyle = "rgba(200, 200, 100, 0.6)"; // 淡黄色噪点
                    // ctx.beginPath();
                    // ctx.arc(R*0.6*Math.sin(45*Math.PI/180), -R*0.6*Math.cos(45*Math.PI/180), 2.5, 0, Math.PI*2);
                    // ctx.fill();

                    ctx.restore();

                    // --- D. 绘制文字标识 (使用绝对坐标画在Canvas上) ---
                    ctx.font = "12px sans-serif";
                    ctx.textAlign = "center";
                    var textTop = Math.max(14, cy - R - 36);
                    var textGap = Math.min(16, Math.max(10, R / 6));
                    ctx.fillStyle = (hub.radarValidity >= 2) ? "#FF5252" : root.subTextColor;
                    ctx.fillText("雷达状态: " + hub.radarValidityText, cx, textTop);
                    ctx.fillStyle = root.subTextColor;
                    var distText = (hub.radarValidity >= 2 || hub.radarDistM >= 9.0)
                        ? "--" : hub.radarDistM.toFixed(2) + " m";
                    ctx.fillText("距离: " + distText, cx, Math.min(height - 4, textTop + textGap));
                    ctx.fillText("方位: " + (Math.abs(root.targetAzimuth) < 0.5 ? "正前方" : root.targetAzimuth.toFixed(0) + "°"), cx, Math.min(height - 4, textTop + textGap * 2));
                    ctx.fillText("FOV: " + root.fov.toFixed(0) + "°", Math.min(width - 8, cx + R - 40), Math.max(12, cy - 10));
                    ctx.fillText("最大距离: " + root.maxRange.toFixed(1) + " m", Math.min(width - 8, cx + R - 45), Math.min(height - 2, cy + 5));
                }
            }
        }
    }
    //     // 3. 底部告警卡片
    //     Rectangle {
    //         id: warningCard
    //         anchors.bottom: parent.bottom
    //         anchors.bottomMargin: 16
    //         anchors.horizontalCenter: parent.horizontalCenter
    //         width: parent.width - 32
    //         height: 60
    //         color: root.warningBg
    //         radius: 6
    //         border.color: root.warningBorder
    //         border.width: 1
    //         z:1

    //         // 告警文字
    //         Column {
    //             anchors.left: parent.left
    //             anchors.leftMargin: 16
    //             anchors.verticalCenter: parent.verticalCenter
    //             spacing: 6

    //             Row {
    //                 spacing: 5
    //                 Text {
    //                     text: "前方障碍物:"
    //                     color: "#ffcccc"
    //                     font.pixelSize: 14
    //                 }
    //                 Text {
    //                     text: root.targetDistance.toFixed(2) + "m"
    //                     color: root.targetColor
    //                     font.pixelSize: 14
    //                     font.bold: true
    //                 }
    //             }

    //             Row {
    //                 spacing: 5
    //                 Text {
    //                     text: "方位:"
    //                     color: "#ffcccc"
    //                     font.pixelSize: 14
    //                 }
    //                 Text {
    //                     text: root.targetAzimuth.toFixed(0) + "°"
    //                     color: root.targetColor
    //                     font.pixelSize: 14
    //                     font.bold: true
    //                 }
    //             }
    //         }

    //         // 黄色警告图标 (用Canvas简单画一个三角形感叹号)
    //         Canvas {
    //             width: 30
    //             height: 30
    //             anchors.right: parent.right
    //             anchors.rightMargin: 16
    //             anchors.verticalCenter: parent.verticalCenter

    //             onPaint: {
    //                 var ctx = getContext("2d");
    //                 ctx.clearRect(0, 0, width, height);
                    
    //                 ctx.beginPath();
    //                 ctx.moveTo(width/2, 2);
    //                 ctx.lineTo(width - 2, height - 4);
    //                 ctx.lineTo(2, height - 4);
    //                 ctx.closePath();
    //                 ctx.fillStyle = "#ffcc00";
    //                 ctx.fill();

    //                 ctx.fillStyle = "#000000";
    //                 ctx.font = "bold 16px sans-serif";
    //                 ctx.textAlign = "center";
    //                 ctx.fillText("!", width/2, height - 6);
    //             }
    //         }
    //     }
    // }
}
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick3D
import PathGuardUI 1.0

Item {
    id: mapCanvasView

    property bool show3D: true
    property string cameraMode: "orbit" // "orbit" | "follow" | "free"
    property real orbitYaw: 20
    property real orbitPitch: 38
    property real cameraDistance: 1100

    property real fpYaw: 0
    property real fpPitch: -5.7
    property vector3d freeEye: Qt.vector3d(0, 155, 0)
    property real lastFollowYaw: 0
    property var heldKeys: ({})
    property real lastMoveTime: 0
    property real ceilingRevealPercent: 0
    readonly property bool markersVisible: cloudGeometry.fullPointCount <= 0 ||
                                            ceilingRevealPercent >= 100
    property int projectionTick: 0

    // 俯仰约 -5.7°，对应观察目标比眼睛低 10cm
    readonly property real defaultFpPitch: -Math.atan2(10, 100) * 180 / Math.PI
    // 点云 Z 轴为世界向上方向，地面估计 + 1.55m 作为第一人称眼高
    readonly property real floorZScene: cloudGeometry.fullPointCount > 0
        ? cloudGeometry.floorZ * 100 : 0
    readonly property real eyeHeightScene: cloudGeometry.fullPointCount > 0
        ? floorZScene + 155 : 155
    readonly property vector3d followEye: Qt.vector3d(
        hub.poseX * 100, eyeHeightScene, -hub.poseY * 100)

    readonly property vector3d cloudCenter: cloudGeometry.pointCount > 0
        ? cloudGeometry.center : Qt.vector3d(288, 0, -110)
    readonly property real yawRad: hub.yawDeg * Math.PI / 180.0

    focus: true

    function setCameraMode(mode) {
        if (cameraMode === mode) return
        if (mode === "follow") {
            fpYaw = hub.yawDeg
            fpPitch = defaultFpPitch
            lastFollowYaw = hub.yawDeg
        } else if (mode === "free") {
            freeEye = followEye
            if (cameraMode === "orbit") {
                fpYaw = hub.yawDeg
                fpPitch = defaultFpPitch
            }
        }
        cameraMode = mode
        heldKeys = ({})
        if (mode !== "orbit") mapCanvasView.forceActiveFocus()
    }

    function toggleFollow() {
        setCameraMode(cameraMode === "follow" ? "orbit" : "follow")
    }

    function toggleFreeRoam() {
        setCameraMode(cameraMode === "free" ? "orbit" : "free")
    }

    function isMoveKey(key) {
        return key === Qt.Key_W || key === Qt.Key_A || key === Qt.Key_S ||
               key === Qt.Key_D || key === Qt.Key_Q || key === Qt.Key_E
    }

    function clearMoveKeys() {
        heldKeys = ({})
    }

    function stepFreeRoam() {
        var now = Date.now()
        var dt = Math.min(0.1, (now - lastMoveTime) / 1000)
        lastMoveTime = now
        if (dt <= 0) return

        var keys = heldKeys
        var forward = (keys[Qt.Key_W] ? 1 : 0) - (keys[Qt.Key_S] ? 1 : 0)
        var right = (keys[Qt.Key_D] ? 1 : 0) - (keys[Qt.Key_A] ? 1 : 0)
        var up = (keys[Qt.Key_E] ? 1 : 0) - (keys[Qt.Key_Q] ? 1 : 0)
        if (forward === 0 && right === 0 && up === 0) return

        var yaw = fpYaw * Math.PI / 180.0
        var fx = Math.cos(yaw), fz = -Math.sin(yaw)
        var rx = Math.sin(yaw), rz = Math.cos(yaw)
        var speed = 220.0 * dt
        var verticalSpeed = 160.0 * dt
        var x = freeEye.x + (fx * forward + rx * right) * speed
        var y = freeEye.y + up * verticalSpeed
        var z = freeEye.z + (fz * forward + rz * right) * speed

        if (cloudGeometry.fullPointCount > 0) {
            var margin = 300
            var minX = cloudGeometry.center.x - cloudGeometry.span.x * 0.5 - margin
            var maxX = cloudGeometry.center.x + cloudGeometry.span.x * 0.5 + margin
            var minZ = cloudGeometry.center.z - cloudGeometry.span.z * 0.5 - margin
            var maxZ = cloudGeometry.center.z + cloudGeometry.span.z * 0.5 + margin
            var minY = cloudGeometry.floorZ * 100 + 10
            var maxY = cloudGeometry.zMax * 100 + 100
            x = Math.max(minX, Math.min(maxX, x))
            y = Math.max(minY, Math.min(maxY, y))
            z = Math.max(minZ, Math.min(maxZ, z))
        }
        freeEye = Qt.vector3d(x, y, z)
    }

    function buildPathSegments(path) {
        var segs = []
        if (!path || path.length < 2) return segs
        for (var i = 0; i + 1 < path.length; ++i) {
            var ax = path[i].x, ay = path[i].y
            var bx = path[i + 1].x, by = path[i + 1].y
            var dx = bx - ax, dy = by - ay
            var len = Math.sqrt(dx * dx + dy * dy)
            if (len < 0.01) continue
            segs.push({
                mx: (ax + bx) * 50.0,
                mz: -(ay + by) * 50.0,
                len: len,
                angle: Math.atan2(dy, dx) * 180.0 / Math.PI
            })
        }
        return segs
    }

    property var pathSegments: buildPathSegments(hub.plannedPath)

    function startCeilingReveal() {
        if (cloudGeometry.fullPointCount <= 0) return
        ceilingReveal.stop()
        ceilingRevealPercent = 0
        cloudGeometry.cutoffZ = -1
        ceilingReveal.start()
    }

    onCeilingRevealPercentChanged: {
        if (ceilingReveal.running && cloudGeometry.fullPointCount > 0) {
            var startZ = -1.0
            var endZ = cloudGeometry.zMax
            cloudGeometry.cutoffZ =
                startZ + (endZ - startZ) * ceilingRevealPercent / 100.0
        }
    }

    NumberAnimation {
        id: ceilingReveal
        target: mapCanvasView
        property: "ceilingRevealPercent"
        from: 0
        to: 100
        duration: 3000
        easing.type: Easing.Linear
    }

    Component.onCompleted: {
        var s = cloudGeometry.pointCount > 0
            ? Math.max(cloudGeometry.span.x, cloudGeometry.span.z) : 1000
        cameraDistance = Math.max(700, s * 1.25)
        startCeilingReveal()
    }

    Connections {
        target: hub
        function onPoseChanged() {
            if (mapCanvasView.cameraMode !== "follow") return
            var delta = hub.yawDeg - mapCanvasView.lastFollowYaw
            while (delta > 180) delta -= 360
            while (delta < -180) delta += 360
            mapCanvasView.fpYaw += delta
            mapCanvasView.lastFollowYaw = hub.yawDeg
        }
    }

    Keys.onPressed: (event) => {
        if (!mapCanvasView.show3D || !mapCanvasView.isMoveKey(event.key)) return
        if (mapCanvasView.cameraMode === "orbit") return
        if (mapCanvasView.cameraMode === "follow") {
            mapCanvasView.setCameraMode("free")
        }
        var keys = mapCanvasView.heldKeys
        keys[event.key] = true
        mapCanvasView.heldKeys = keys
        mapCanvasView.lastMoveTime = Date.now()
        event.accepted = true
    }

    Keys.onReleased: (event) => {
        if (!mapCanvasView.isMoveKey(event.key)) return
        var keys = mapCanvasView.heldKeys
        delete keys[event.key]
        mapCanvasView.heldKeys = keys
        event.accepted = true
    }

    onActiveFocusChanged: {
        if (!activeFocus) clearMoveKeys()
    }

    Timer {
        interval: 16
        repeat: true
        running: mapCanvasView.cameraMode === "free"
        onTriggered: mapCanvasView.stepFreeRoam()
    }

    // ==================== 3D 点云地图 ====================
    View3D {
        id: view3D
        anchors.fill: parent
        visible: mapCanvasView.show3D

        environment: SceneEnvironment {
            clearColor: "#0B101E"
            backgroundMode: SceneEnvironment.Color
            antialiasingMode: SceneEnvironment.MSAA
        }

        DirectionalLight {
            eulerRotation.x: -45
            eulerRotation.y: -30
            brightness: 1.1
        }

        PointCloudGeometry {
            id: cloudGeometry
            source: hub.pointCloudPath
        }

        Model {
            geometry: cloudGeometry
            materials: PrincipledMaterial {
                lighting: PrincipledMaterial.NoLighting
                vertexColorsEnabled: true
                pointSize: 2.5
                cullMode: Material.NoCulling
            }
        }

        Node {
            id: cameraPivot
            position: mapCanvasView.cloudCenter
            eulerRotation.y: mapCanvasView.orbitYaw

            PerspectiveCamera {
                id: cameraOrbit
                position: Qt.vector3d(
                    0,
                    Math.sin(mapCanvasView.orbitPitch * Math.PI / 180) * mapCanvasView.cameraDistance,
                    Math.cos(mapCanvasView.orbitPitch * Math.PI / 180) * mapCanvasView.cameraDistance)
                eulerRotation.x: -mapCanvasView.orbitPitch
                fieldOfView: 55
                clipNear: 1
                clipFar: 20000
            }
        }

        Node {
            id: firstPersonNode
            position: mapCanvasView.cameraMode === "follow"
                      ? mapCanvasView.followEye : mapCanvasView.freeEye
            eulerRotation.y: mapCanvasView.fpYaw - 90

            PerspectiveCamera {
                id: firstPersonCamera
                eulerRotation.x: mapCanvasView.fpPitch
                fieldOfView: 70
                clipNear: 5
                clipFar: 20000
            }
        }

        camera: mapCanvasView.cameraMode === "orbit" ? cameraOrbit : firstPersonCamera

        // 规划路径线段
        Repeater3D {
            visible: mapCanvasView.markersVisible
            model: mapCanvasView.pathSegments
            Model {
                source: "#Cube"
                position: Qt.vector3d(modelData.mx, 8, modelData.mz)
                eulerRotation.y: modelData.angle
                scale: Qt.vector3d(modelData.len, 0.06, 0.08)
                materials: PrincipledMaterial {
                    baseColor: "#00E5FF"
                    lighting: PrincipledMaterial.NoLighting
                }
            }
        }

        // 临时障碍物
        Repeater3D {
            visible: mapCanvasView.markersVisible
            model: hub.tempObstacles
            Model {
                source: "#Sphere"
                position: Qt.vector3d(modelData.x * 100, 30, -modelData.y * 100)
                scale: Qt.vector3d(0.3, 0.3, 0.3)
                materials: PrincipledMaterial {
                    baseColor: "#FF3B30"
                    lighting: PrincipledMaterial.NoLighting
                }
            }
        }

        // POI 目的地标记
        Repeater3D {
            visible: mapCanvasView.markersVisible
            model: hub.pois
            Model {
                source: "#Sphere"
                position: Qt.vector3d(modelData.xM * 100, 40, -modelData.yM * 100)
                scale: Qt.vector3d(0.22, 0.22, 0.22)
                materials: PrincipledMaterial {
                    baseColor: "#FFD740"
                    lighting: PrincipledMaterial.NoLighting
                }
            }
        }

        // 当前定位点与朝向
        Model {
            visible: mapCanvasView.markersVisible
            source: "#Sphere"
            position: Qt.vector3d(hub.poseX * 100, 30, -hub.poseY * 100)
            scale: Qt.vector3d(0.24, 0.24, 0.24)
            materials: PrincipledMaterial {
                baseColor: "#00A8FF"
                lighting: PrincipledMaterial.NoLighting
            }
        }
        Model {
            visible: mapCanvasView.markersVisible
            source: "#Cube"
            position: Qt.vector3d(
                (hub.poseX + 0.25 * Math.cos(mapCanvasView.yawRad)) * 100,
                30,
                -(hub.poseY + 0.25 * Math.sin(mapCanvasView.yawRad)) * 100)
            eulerRotation.y: hub.yawDeg
            scale: Qt.vector3d(0.5, 0.06, 0.08)
            materials: PrincipledMaterial {
                baseColor: "#00E5FF"
                lighting: PrincipledMaterial.NoLighting
            }
        }
    }

    Item {
        id: poiLabelLayer
        anchors.fill: parent
        z: 20
        visible: mapCanvasView.show3D && mapCanvasView.markersVisible &&
                 hub.pois.length > 0

        Repeater {
            model: hub.pois
            Text {
                id: poiNameLabel
                property vector3d screenPos: {
                    mapCanvasView.projectionTick
                    return view3D.mapFrom3DScene(
                        Qt.vector3d(modelData.xM * 100, 40, -modelData.yM * 100))
                }
                visible: screenPos.z >= 0 &&
                         screenPos.x >= 0 && screenPos.x <= mapCanvasView.width &&
                         screenPos.y >= 0 && screenPos.y <= mapCanvasView.height
                x: screenPos.x - width / 2
                y: screenPos.y - height - 10
                text: modelData.name
                color: "#FFD740"
                font.pixelSize: 12
                font.bold: true
                style: Text.Outline
                styleColor: "#0B101E"
            }
        }
    }

    Timer {
        interval: 33
        repeat: true
        running: mapCanvasView.show3D && mapCanvasView.markersVisible &&
                 hub.pois.length > 0
        onTriggered: mapCanvasView.projectionTick++
    }

    MouseArea {
        id: view3DMouse
        anchors.fill: parent
        visible: mapCanvasView.show3D
        acceptedButtons: Qt.LeftButton
        property point lastPos

        onPressed: (mouse) => {
            mapCanvasView.forceActiveFocus()
            lastPos = Qt.point(mouse.x, mouse.y)
        }
        onPositionChanged: (mouse) => {
            if (!pressed) return
            var dx = mouse.x - lastPos.x
            var dy = mouse.y - lastPos.y
            if (mapCanvasView.cameraMode === "orbit") {
                mapCanvasView.orbitYaw -= dx * 0.4
                mapCanvasView.orbitPitch = Math.max(5, Math.min(85, mapCanvasView.orbitPitch + dy * 0.3))
            } else {
                mapCanvasView.fpYaw -= dx * 0.25
                mapCanvasView.fpPitch = Math.max(-85, Math.min(85, mapCanvasView.fpPitch - dy * 0.25))
            }
            lastPos = Qt.point(mouse.x, mouse.y)
        }
        onWheel: (wheel) => {
            if (mapCanvasView.cameraMode !== "orbit") return
            mapCanvasView.cameraDistance = Math.max(
                1, Math.min(4000, mapCanvasView.cameraDistance * (wheel.angleDelta.y > 0 ? 0.9 : 1.1)))
        }
    }

    // ==================== 2D 栅格地图 ====================
    MapQuickItem {
        id: mapView
        anchors.fill: parent
        anchors.margins: 4
        visible: !mapCanvasView.show3D
        mapImage: hub.mapImage
        plannedPath: hub.plannedPath
        tempObstacles: hub.tempObstacles
        pose: Qt.point(hub.poseX, hub.poseY)
        yawDeg: hub.yawDeg
        radarDistM: hub.radarDistM
        alertLevel: hub.alertLevel
        posStdM: hub.posStdM
        originXM: hub.mapOriginXM
        originYM: hub.mapOriginYM
        worldWidthM: hub.mapWorldWidthM
        worldHeightM: hub.mapWorldHeightM
        pois: hub.pois
    }

    MouseArea {
        anchors.fill: mapView
        visible: !mapCanvasView.show3D
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        cursorShape: Qt.CrossCursor
        onClicked: (mouse) => {
            const pt = mapView.pixelToWorld(mouse.x, mouse.y)
            if (mouse.button === Qt.LeftButton) {
                hub.startNavTo(pt.x, pt.y, "地图目标")
            } else if (mouse.button === Qt.RightButton) {
                hub.injectMockObstacle(pt.x, pt.y)
            }
        }
    }

    Row {
        id: cameraControls
        visible: mapCanvasView.show3D
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.margins: 10
        spacing: 8
        z: 30

        Button {
            text: mapCanvasView.cameraMode === "follow" ? "返回轨道视角" : "第一人称 / 跟随视角"
            font.pixelSize: 12
            focusPolicy: Qt.NoFocus
            onClicked: mapCanvasView.toggleFollow()
        }
        Button {
            text: mapCanvasView.cameraMode === "free" ? "退出自由漫游" : "自由漫游"
            font.pixelSize: 12
            focusPolicy: Qt.NoFocus
            onClicked: mapCanvasView.toggleFreeRoam()
        }
        Button {
            text: "切换到 2D 栅格"
            font.pixelSize: 12
            focusPolicy: Qt.NoFocus
            onClicked: {
                mapCanvasView.clearMoveKeys()
                mapCanvasView.show3D = false
            }
        }
    }

    Button {
        visible: !mapCanvasView.show3D
        text: "切换到 3D 点云"
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.margins: 10
        z: 30
        focusPolicy: Qt.NoFocus
        onClicked: {
            mapCanvasView.show3D = true
            mapCanvasView.forceActiveFocus()
        }
    }

    Rectangle {
        id: ceilingPanel
        visible: mapCanvasView.show3D
        anchors.top: cameraControls.bottom
        anchors.topMargin: 8
        anchors.right: cameraControls.right
        width: 290
        height: 42
        radius: 6
        color: "#CC141A2B"
        border.color: "#2A3C5A"
        z: 30

        RowLayout {
            anchors.fill: parent
            anchors.margins: 8
            spacing: 8

            Text {
                text: "天花板裁切"
                color: "#A0B0D0"
                font.pixelSize: 11
            }

            Slider {
                id: ceilingSlider
                Layout.fillWidth: true
                Layout.preferredHeight: 22
                focusPolicy: Qt.NoFocus
                from: cloudGeometry.zMin
                to: cloudGeometry.zMax
                value: cloudGeometry.cutoffZ
                enabled: cloudGeometry.fullPointCount > 0 &&
                         cloudGeometry.zMax > cloudGeometry.zMin
                onPressedChanged: {
                    if (pressed) ceilingReveal.stop()
                }
                onMoved: {
                    ceilingReveal.stop()
                    cloudGeometry.cutoffZ = value
                }
            }

            Text {
                Layout.preferredWidth: 62
                horizontalAlignment: Text.AlignRight
                text: cloudGeometry.fullPointCount > 0 &&
                      cloudGeometry.cutoffZ >= cloudGeometry.zMax - 0.001
                      ? "全部"
                      : cloudGeometry.cutoffZ.toFixed(2) + " m"
                color: "#E0E6F0"
                font.pixelSize: 11
            }
        }
    }

    Connections {
        target: cloudGeometry
        function onCutoffZChanged() {
            if (!ceilingSlider.pressed)
                ceilingSlider.value = cloudGeometry.cutoffZ
        }
        function onSourceInfoChanged() {
            ceilingSlider.value = cloudGeometry.cutoffZ
            mapCanvasView.startCeilingReveal()
        }
    }

    Text {
        visible: mapCanvasView.show3D
        text: mapCanvasView.cameraMode === "orbit"
              ? "拖动旋转 · 滚轮缩放"
              : (mapCanvasView.cameraMode === "follow"
                 ? "第一人称跟随 · 拖动转向 · WASD 移动 / Q 降 E 升"
                 : "自由漫游 · 拖动转向 · WASD 前后左右 / Q 降 E 升")
        color: "#8892B0"
        font.pixelSize: 11
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: 12
        z: 30
    }
}

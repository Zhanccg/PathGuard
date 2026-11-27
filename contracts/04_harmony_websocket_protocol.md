# 接口契约四：Qt 数据中转中心（成员 3）与鸿蒙 App（成员 4）通信协议

> **协议制定**：成员 1  
> **服务端实现**：成员 3（`03_qt_display_hub/src/network/HarmonyWsHub`，监听 **`ws://0.0.0.0:9001`**）  
> **客户端实现**：成员 4（`04_harmony_blind_app/`，鸿蒙 ArkTS 界面、语音/震动助盲交互、以及 0 成本手机 IMU 上传）  
> **ArkTS 强类型文件**：[`04_harmony_blind_app/entry/src/main/ets/models/ProtocolTypes.ts`](../04_harmony_blind_app/entry/src/main/ets/models/ProtocolTypes.ts)

---

## 一、 通信架构与消息分类总表

采用 **WebSocket 单一长连接（端口 `9001`）** 承载全部双向 JSON 消息，共 **4 种消息类型（以 `"type"` 字段区分）**：

| 方向 | `"type"` 值 | 发送时机 / 频率 | 核心用途 |
| :--- | :--- | :--- | :--- |
| **PC $\rightarrow$ 鸿蒙** | `"scene_meta"` | 连接成功时或切换地图时发 1 次 | 下发 2D 栅格地图 Base64 图像、比例尺与可选目的地列表 |
| **PC $\rightarrow$ 鸿蒙** | `"nav_state"` | 常规 `10 Hz`；触发避障重规划时立即推送 | 同步当前位置、规划路线、临时障碍物、障碍距离、**语音播报词与震动指令** |
| **鸿蒙 $\rightarrow$ PC** | `"cmd"` | 用户点击手机按钮时按需发送 | 盲人选择目的地、校准起点朝向、取消导航 |
| **鸿蒙 $\rightarrow$ PC** | `"phone_imu"` | 仅在开启“0成本手机 IMU 定位”模式时 `50 Hz` | 上传鸿蒙手机自带加速度计 + 陀螺仪/方向角数据供电脑端 PDR 定位使用 |

---

## 二、 PC $\rightarrow$ 鸿蒙 下行 JSON 格式详解

### 1. 场景与地图同步帧（`type: "scene_meta"`）
```json
{
  "type": "scene_meta",
  "sceneId": "corridor_demo",
  "sceneName": "实验楼三层L型走廊演示区",
  "mapInfo": {
    "widthPx": 320,
    "heightPx": 200,
    "resolutionM": 0.05,
    "originXM": 0.0,
    "originYM": 0.0
  },
  "mapPngBase64": "iVBORw0KGgoAAAANSUhEUgAA...",
  "pois": [
    { "id": "poi_elevator", "name": "无障碍电梯口", "xM": 8.50, "yM": 1.50 },
    { "id": "poi_room_302", "name": "302软件实验室", "xM": 13.50, "yM": 6.50 }
  ]
}
```
> **成员 4 渲染技巧**：直接将 `"data:image/png;base64," + mapPngBase64` 传给鸿蒙 `Image` 组件即可完整显示 2D 栅格地图，再调用 `ProtocolTypes.ts` 中的 `worldToGridPixel(xM, yM, mapInfo)` 把路线和位置画在同尺寸透明 `Canvas` 上！

---

### 2. 实时导航与助盲交互帧（`type: "nav_state"`）
```json
{
  "type": "nav_state",
  "timestampMs": 1732680012345,
  "pose": {
    "xM": 4.25,
    "yM": 1.52,
    "yawDeg": 0.5,
    "stepCount": 12
  },
  "obstacle": {
    "frontDistM": 1.50,
    "alertLevel": 2
  },
  "navigation": {
    "status": "replanning",
    "goalName": "302软件实验室",
    "remainDistM": 14.2,
    "pathPoints": [
      [4.25, 1.52],
      [5.10, 0.95],
      [13.50, 1.50],
      [13.50, 6.50]
    ],
    "tempObstacles": [
      [5.75, 1.50]
    ],
    "tts": {
      "eventId": 15,
      "speakNow": true,
      "priority": "urgent",
      "text": "前方 1.5 米有障碍物，请向右绕行"
    },
    "vibrationMode": "avoid_right"
  }
}
```

#### 成员 4 助盲交互执行约定
1. **TTS 语音播报防重与抢占**：
   - 记录本地 `lastEventId`；仅当 `tts.speakNow == true && tts.eventId > lastEventId` 时触发朗读；
   - 若 `tts.priority == "urgent"`（遇到突发障碍重规划或 `< 0.5m` 紧急停步），立即打断上一句未念完的语音，优先播报最新避障指令！
2. **分级震动提示编码（`vibrationMode`）**：
   - `"none"`：不震动；
   - `"pulse_notice"`：轻震 `80ms`（前方 2 米内进入注意距离）；
   - `"avoid_left"`：`短震 100ms -> 停 80ms -> 长震 250ms`（提示向左绕行）；
   - `"avoid_right"`：`长震 250ms -> 停 80ms -> 短震 100ms`（提示向右绕行）；
   - `"stop_danger"`：连续强震 `400ms * 2`（`< 0.5m` 立即停步预警）。

---

## 三、 鸿蒙 $\rightarrow$ PC 上行 JSON 格式详解

### 1. 助盲操作指令帧（`type: "cmd"`）
```json
{
  "type": "cmd",
  "action": "set_destination",
  "payload": {
    "poiId": "poi_room_302",
    "poiName": "302软件实验室",
    "targetXM": 13.50,
    "targetYM": 6.50
  }
}
```
支持 `action`：`"set_destination"`（选目的地发起规划）、`"calibrate_origin"`（在起点校准坐标与朝向）、`"cancel_navigation"`（结束导航）。

### 2. 0 成本备选定位方案：手机自带 IMU 实时上传帧（`type: "phone_imu"`，`50 Hz`）
当团队采用或演示“0 成本鸿蒙手机自带 IMU 定位方案”时，成员 4 调用 `@ohos.sensor` 监听 `ACCELEROMETER`、`GYROSCOPE` 与 `ORIENTATION`，每 `20ms` 发送一帧：
```json
{
  "type": "phone_imu",
  "ts": 1732680012360,
  "ax": 0.05,
  "ay": 0.11,
  "az": 1.02,
  "gz": -4.2,
  "r": 1.5,
  "p": -25.0,
  "y": 89.6
}
```
- **单位约定**：加速度 `ax, ay, az` 统一除以 `9.80665` 换算为 **`g`**（与契约 02 的 JY61P 完全一致！），`gz` 为 **`deg/s`**，`r, p, y` 为 **`deg`**。成员 3 收到后直接喂入成员 1 的同一套 PDR 算法即可！

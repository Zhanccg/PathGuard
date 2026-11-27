# 接口契约四：PC 中心端与鸿蒙移动端 WebSocket 9001 双向协议（04_harmony_websocket_protocol）

> **服务端（PC 中心）**：成员 C（`03_pc_nav_center_qt/src/network/HarmonyWsServer`）  
> **客户端（鸿蒙手机）**：成员 D（`04_harmony_blind_app/entry/src/main/ets/services/WsSyncClient.ets`）  
> **配套强类型定义文件**：[`04_harmony_blind_app/entry/src/main/ets/models/ProtocolTypes.ts`](../04_harmony_blind_app/entry/src/main/ets/models/ProtocolTypes.ts)

---

## 一、 连接与握手流程

1. **服务端地址**：`ws://<PC局域网IP>:9001`（例如手机开热点时 PC IP 为 `192.168.43.100`，则连接 `ws://192.168.43.100:9001`）。
2. **连接建立后首包同步（`scene_meta`）**：
   鸿蒙客户端每次连上 WebSocket（或 PC 端切换了新地图场景）时，PC 端**立即主动下发 1 帧 `scene_meta` 消息**，将当前场地的尺寸、分辨率与可选无障碍 POI 目的地列表同步给手机，手机据此自动渲染无障碍目的地大按钮！

---

## 二、 PC -> 鸿蒙手机 下行消息定义（共 2 种 `type`）

### 1. 场景元数据帧（`type: "scene_meta"`，连接建立或切换地图时发送 1 次）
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
  "pois": [
    { "id": "poi_elevator", "name": "无障碍电梯口", "category": "facility", "xM": 8.50, "yM": 1.50 },
    { "id": "poi_room_302", "name": "302软件实验室", "category": "room", "xM": 13.50, "yM": 6.50 },
    { "id": "poi_restroom", "name": "无障碍洗手间", "category": "restroom", "xM": 13.50, "yM": 1.50 }
  ]
}
```

---

### 2. 实时导航与避障状态同步帧（`type: "nav_state"`）
- **推送频率约定**：
  - 常规行走状态：节流至 **`10 Hz`**（每 `100 ms` 1 帧，省电且足够鸿蒙 `Canvas` 流畅绘制）；
  - 发生突发障碍触发重规划或紧急刹停时：**`0 ms` 延迟立即插队推送**！

```json
{
  "type": "nav_state",
  "timestampMs": 1732680012345,
  "caneOnline": true,
  "pose": {
    "xM": 4.25,
    "yM": 8.60,
    "walkYawDeg": 90.5,
    "caneYawDeg": 78.2,
    "stepCount": 18
  },
  "radar": {
    "horizDistM": 1.32,
    "alertLevel": 2
  },
  "navigation": {
    "status": "replanning",
    "goalName": "302软件实验室",
    "remainDistM": 11.4,
    "pathPoints": [
      [4.25, 8.60],
      [3.80, 9.50],
      [3.80, 14.20],
      [6.50, 14.20]
    ],
    "tempObstacles": [
      [4.28, 9.90]
    ],
    "tts": {
      "eventId": 42,
      "speakNow": true,
      "priority": "urgent",
      "text": "前方一点三米发现突发障碍物，已重新规划，请向左前方绕行"
    },
    "vibrationMode": "avoid_left"
  }
}
```

#### 成员 D（鸿蒙端）字段消费规则说明
1. **`navigation.status` 枚举值**：
   - `"idle"`：待机未开启导航；
   - `"navigating"`：正常沿路径引导中；
   - `"replanning"`：刚刚因突发障碍触发了动态绕行重规划（UI 顶部闪烁橙红提示条）；
   - `"arrived"`：距离终点 `< 0.60m`，导航完成；
   - `"blocked"`：通道被完全封死无路可绕，提示原地等待求助。
2. **语音防重复与高优抢占规则（`tts.eventId` & `tts.priority`）**：
   - 只有当 `tts.speakNow == true` **且 `tts.eventId` 大于手机本地上次已播报的 `lastSpokenEventId`** 时才触发 TTS 朗读（彻底避免 `10Hz` 状态帧重复朗读同一句话！）；
   - 当 `priority == "urgent"`（突发避障 / 紧急停步 / 到达终点）时，调用鸿蒙 TTS `stop()` 立即打断当前未念完的普通播报，立刻插播本条新语音；
   - 当 `priority == "normal"`（常规直行与路口预告）时，若当前正在播报紧急语音则排队或忽略。
3. **`vibrationMode` 震动编码枚举表**：
   - `"none"`：不震动；
   - `"pulse_notice"`：单次轻柔短震 `80ms`（注意前方 2m 内有物体）；
   - `"avoid_left"`：`[震100ms - 停80ms - 震250ms]`（短-长节奏，代表向左绕行）；
   - `"avoid_right"`：`[震250ms - 停80ms - 震100ms]`（长-短节奏，代表向右绕行）；
   - `"stop_danger"`：`[震400ms - 停100ms - 震400ms]` 强震动（距离 `< 0.5m` 立即停步！）。

---

## 三、 鸿蒙手机 -> PC 上行控制指令帧（`type: "cmd"`）

用户在鸿蒙手机点击无障碍大按钮时发送：

### 1. 选择无障碍 POI 发起导航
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

### 2. 一键起点归零与航向校准
```json
{
  "type": "cmd",
  "action": "calibrate_origin",
  "payload": {}
}
```

### 3. 重播最近一条导航语音 / 取消当前导航
```json
{
  "type": "cmd",
  "action": "cancel_navigation",
  "payload": {}
}
```
（注：`repeat_tts` 可直接在鸿蒙本地缓存最近一条 `tts.text` 直接重播，响应速度 0ms，也可同步发 `"action": "repeat_tts"` 给 PC 记录日志。）

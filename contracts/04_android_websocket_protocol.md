# 接口契约四：Qt 数据中转中心（成员 3）与 Android 移动端（成员 4）通信协议

> **协议制定**：成员 1  
> **版本状态**：`v2.2 Frozen`（100% 兼容成员 4 实际交付的 `04_Android_blind_app/PathGuard-Android` 与 `PathGuard2-Android` 原生 Java 工程）  
> **服务端实现**：成员 3（`03_qt_display_hub/src/network/`，监听 **`ws://0.0.0.0:9001`**）  
> **客户端实现**：成员 4（`04_Android_blind_app/`：`Protocol.java`、`WsClient.java`、`ImuCollector.java`、`AmapPanel.java`）

---

## 一、 通信架构与消息分类总表

采用 **WebSocket 单一长连接（端口 `9001`）** 承载双向 JSON 消息（所有字段名严格保持驼峰写法，与队友 `Protocol.java` 一致）：

| 方向 | `"type"` 值 | 发送时机 / 频率 | 核心用途 |
| :--- | :--- | :--- | :--- |
| **PC $\rightarrow$ Android** | `"scene_meta"` | 连接成功时或切换地图时发 1 次（支持仅发图或仅发 POI 增量保留） | 下发 2D 栅格地图纯 Base64 图像、比例尺与可选目的地列表 |
| **PC $\rightarrow$ Android** | `"nav_state"` | 常规 `10 Hz`；触发避障重规划时立即推送 | 同步融合后位置、规划路线、临时障碍物、障碍距离、**语音播报词与震动指令** |
| **Android $\rightarrow$ PC** | `"cmd"` | 用户点击大按钮、音量键盲操或大模型解析出目的地时按需发送 | 选目的地（`set_destination`）、校准起点（`calibrate_origin`）、取消导航（`cancel_navigation`） |
| **Android $\rightarrow$ PC** | `"phone_imu"` | 开启平板/手机「定位 开」时 `50 Hz`（`ImuCollector.java` 已实现） | 上报 Android 9 轴 `TYPE_ROTATION_VECTOR` + 加速度/角速度，供 PC 端 `PdrMapMatcher::updateWithDualImu()` 与 JY61P 做**室内双 IMU 互补融合与断连互备** |
| **Android $\rightarrow$ PC** *(可选扩展)* | `"amap_location"` | 室外高德定位回调时 `0.5 Hz`（`AmapPanel.java` 间隔 `2000ms`） | 向 PC 端 `IIndoorOutdoorFusionEngine` 上报高德经纬度与精度，触发室内外自动平滑切换与入室自动初始化 MCL-PDR（未接入时完全向后兼容） |
| **Android $\rightarrow$ PC** *(扩展)* | `"user_sync"` | 连接建立、登录/切换账号、常去地点或偏好变化、注销账号时按需发送 | 用户档案（昵称、个性化偏好、常去地点）保存 / 拉取 / 删除，由 PC 端按账号落盘，用于大屏展示与换机恢复 |
| **PC $\rightarrow$ Android** *(扩展)* | `"user_profile"` | 收到 `user_sync` 且 `action="pull"` 时回 1 次 | 回传电脑端保存的该账号档案（未找到时 `found:false`） |
| **PC $\rightarrow$ Android** *(扩展)* | `"user_sync_ack"` | 收到 `user_sync` 的 `save/delete` 并落盘后回 1 次 | 确认电脑端已保存 / 已删除，附当前常去地点数量 |
| **PC $\rightarrow$ Android** *(扩展)* | `"user_stats"` | 收到 `user_sync(save)` 落盘后、每次步态会话保存后 | 下发该账号的步态统计摘要，供平板「我的」页展示步态档案并用于个性化 |

---

## 二、 PC $\rightarrow$ Android 下行 JSON 格式详解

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
> **兼容说明**：`mapPngBase64` 传纯 Base64 字符串（不带 `data:image/png;base64,` 前缀）；队友 `Protocol.java` 与 `MainActivity.applySceneMeta()` 已实现自动替换底图/POI 并持久化至 `scene_cache.json`。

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
- **状态枚举（与 `Protocol.java` / `VoiceHaptic.java` 严格一致）**：
  - `status`：`idle` / `navigating` / `replanning` / `arrived` / `blocked`
  - `alertLevel`：`0`（安全） / `1`（注意） / `2`（绕行重规划） / `3`（紧急停步）
  - `tts.priority`：`normal` / `urgent`（`eventId` 递增防重，`urgent` 立即打断播报）
  - `vibrationMode`：`none` / `pulse_notice` / `avoid_left` / `avoid_right` / `stop_danger`

---

## 三、 Android $\rightarrow$ PC 上行 JSON 格式详解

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
支持 `action`：`"set_destination"`、`"calibrate_origin"`、`"cancel_navigation"`。

### 2. Android 9 轴融合 IMU 上行帧（`type: "phone_imu"`，`50 Hz`，`ImuCollector.java` 已实现）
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
- **单位与坐标系约定（关键！）**：
  - `ts`：Android `System.currentTimeMillis()`（Unix 毫秒），PC 端 `PdrMapMatcher` 已按独立时钟域维护，与 Hi3861 开机毫秒完全解耦；
  - `ax, ay, az`：重力倍数 `g`；`gz`：`deg/s`；`r, p, y`：`deg`；
  - **`y`（方位角符号）**：`ImuCollector.java` 来自 `SensorManager.getOrientation()[0]`，为**顺时针为正**；成员 3 直接原样填入 `ImuSample.yaw_deg` 即可，成员 1 算法层默认 `cfg.android_yaw_clockwise = true` 会自动取反并与 JY61P / 地图逆时针坐标系对齐，绝无需修改安卓端源码！

### 3. 室外高德定位上行帧（`type: "amap_location"`，可选扩展，`0.5 Hz`）
当成员 3 / 成员 4 需要把 `AmapPanel.java` 的 `AMapLocation` 回传 PC 端参与室内外融合切换时，统一采用以下可选扩展 JSON：
```json
{
  "type": "amap_location",
  "ts": 1732680014000,
  "lat": 29.563010,
  "lon": 106.551550,
  "accuracyM": 5.5,
  "bearingDeg": 90.0,
  "speedMS": 1.15,
  "locationType": 1,
  "errorCode": 0,
  "address": "重庆市某教学楼西门"
}
```
成员 3 收到后直接填入 `AmapLocationSample` 喂给 `IIndoorOutdoorFusionEngine::update()` 即可实现建筑出入口滞回切换、室外 50Hz 步态平滑插值及室外入室自动初始化 MCL-PDR。

### 4. 用户档案同步帧（上行 `type:"user_sync"`，下行 `type:"user_profile"` / `type:"user_sync_ack"`，扩展）

平板端每个本地账号（`userId = local_<用户名 SHA-256 前 6 字节>`，同名账号在任意设备一致）拥有独立的常去地点与偏好。连上 Qt 中控端后，平板作为**主存储**，把当前账号档案同步一份到中控端做**账号级备份与换机/重装恢复**。

**上行 `user_sync`（Android → PC）**
```json
{
  "type": "user_sync",
  "action": "save",
  "ts": 1767160000000,
  "userId": "local_6c94e35ccc35",
  "username": "2002",
  "nickname": "张同学",
  "loginType": "local",
  "prefs": {
    "ttsRate": 1.0,
    "verbosity": 1,
    "defaultOutdoor": false,
    "welcomeEnabled": true,
    "autoRemember": true,
    "hapticLevel": 1,
    "voiceCancelDirect": true,
    "smartSuggest": true
  },
  "aliases": { "开会的地方": "讲台" },
  "places": [
    { "name": "讲台", "poiId": "poi_podium", "xM": 3.2, "yM": 4.5, "count": 5, "lastAt": 1767150000000, "hours": [0,0,0,0,0,0,0,0,2,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0] }
  ],
  "updatedAt": 1767160000000
}
```
`action` 取值：
- `"save"`：全量快照 upsert（平板每次连接建立、登录/切换账号、改昵称、改偏好、增删/清空常去地点、导入备份、从设置页返回时发送）；`pull` / `delete` 只需 `type/action/ts/userId/username/nickname/loginType`。
- `"pull"`：本机没有常去地点（新装、重装或用同名账号重建）时，连上电脑端后请求恢复该 `userId` 的档案。
- `"delete"`：注销账号时通知电脑端删除该账号档案。

**PC 端落盘（成员 3：`DisplayHubController::onAndroidUserSync`）**
- 数据目录：`PATHGUARD_USER_DIR` 环境变量指定数据根目录；未设置时为 `QStandardPaths::AppDataLocation`（Windows 约 `%APPDATA%/PathGuard/PathGuardHub/`）。账号档案写入 `<数据根目录>/users/<userId>.json`，使用 `QSaveFile` 原子写入；同一目录下的 `pathguard.db`（SQLite）按同一 `userId` 保存步态会话，供大屏个人步态趋势图使用。
- 只保存 `userId/username/nickname/loginType/prefs/places/updatedAt/serverSavedAt`；**密码盐值与哈希永不上行**。
- 收到 `save` 后更新当前用户属性（`currentUserId/currentUserLabel/currentUserPlaceCount`，QML 顶部状态栏显示 `currentUserLabel`，步态趋势图按当前 `userId` 查询）并回 `user_sync_ack`；归档中的步态会话随当前 `userId` 归属，切换账号会自动结束旧用户的会话并按新用户重新开始。
- 收到 `delete` 时同时删除 `<userId>.json` 与 `pathguard.db` 中该 `userId` 的全部步态会话记录（`GaitSessionStore::deleteUserSessions`），再回 `user_sync_ack`。

**下行 `user_profile`（PC → Android，仅响应 `pull`）**
```json
{
  "type": "user_profile",
  "found": true,
  "userId": "local_6c94e35ccc35",
  "username": "2002",
  "nickname": "张同学",
  "loginType": "local",
  "prefs": { "ttsRate": 1.0, "verbosity": 1, "defaultOutdoor": false, "welcomeEnabled": true, "autoRemember": true },
  "places": [
    { "name": "讲台", "poiId": "poi_podium", "xM": 3.2, "yM": 4.5, "count": 5, "lastAt": 1767150000000 }
  ],
  "updatedAt": 1767160000000,
  "serverSavedAt": 1767160000123
}
```
未命中时返回 `{"type":"user_profile","found":false,"userId":"..."}`。平板端只接受与当前登录账号 `userId` 一致的档案，按“同名地点取较大使用次数与最近时间、偏好字段覆盖”的规则合并，并通过语音/提示告知“已从电脑端恢复个人数据”，随后回写一份 `save` 保持两端一致。

**下行 `user_sync_ack`（PC → Android）**
```json
{ "type": "user_sync_ack", "userId": "local_6c94e35ccc35", "ok": true, "places": 3, "serverSavedAt": 1767160000123 }
```
平板「我的 → 账号与个人数据」弹窗据此显示“电脑端备份：已同步（N 个常去地点）”或“未连接，仅本机保存”。未接入该扩展时，平板端发送的 `user_sync` 会被旧版 Hub 静默忽略，本地功能不受影响（向后兼容）。

> **字段扩展说明**：`prefs` 新增 `hapticLevel`（震动强度 0/1/2）、`voiceCancelDirect`（语音“取消导航”是否免二次确认）、`smartSuggest`（是否按时段推荐常去地点）；`places[]` 新增 `hours`（24 小时使用分布，用于时段推荐）；顶层新增 `aliases`（个人别称，别名→地点名，仅运行时注入本地模型，不训练）。PC 端按整包保存 JSON 的方式无需改动即可透传这些字段，`pull` 时原样回传。

### 5. 步态统计摘要帧（下行 `type:"user_stats"`，扩展）

平板端已解析该帧，电脑端在 `user_sync(save)` 落盘后、以及每次步态会话写入 SQLite 后发送（广播即可）；缺失时平板「我的」页显示“步态档案：连接电脑端并完成导航后自动生成”。

```json
{
  "type": "user_stats",
  "userId": "local_6c94e35ccc35",
  "ts": 1767160005000,
  "gait": {
    "sessions": 6,
    "totalSteps": 420,
    "totalDistanceM": 312.5,
    "totalDurationMs": 305000,
    "meanStepLenM": 0.58,
    "meanCadenceSpm": 106.2,
    "avgSpeedMps": 1.02,
    "stepLenCv": 0.078,
    "lastSessionAtMs": 1767160000000
  }
}
```
字段口径（均来自 `GaitSessionStore` 已存数据，无需新增表）：
- `sessions`：会话数；`totalSteps` / `totalDistanceM`：累计步数、累计距离；`totalDurationMs`：累计时长。
- `meanStepLenM`：按步数加权的平均步长；`meanCadenceSpm`：平均步频（步/分）。
- `avgSpeedMps`：`totalDistanceM / (totalDurationMs/1000)`（无时长记 0）。
- `stepLenCv`：步长变异系数，取 `AVG(step_length_std_m / step_length_mean_m)`（仅统计非空，无量记 0）。
- `lastSessionAtMs`：最近一次会话开始时间（无会话可缺省）。
- 无会话时返回 `"sessions": 0`，其余数值置 0 即可。平板只接受与当前登录账号一致 `userId` 的统计并存入该账号偏好，不影响离线使用。

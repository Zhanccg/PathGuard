# 团队四人分工与全局数据/坐标系总约（00_team_division_and_coords）

> **维护负责人**：成员 1（SLAM + 路径规划 + 动态避障 + 步态模型 + 多源定位融合 + 全队协议总控）  
> **版本状态**：`v2.2 Frozen`（完全兼容成员 4 实际交付的 `04_Android_blind_app/` 原生 Android Java 工程，升级支持 **室内双 IMU 融合** 与 **室内 MCL-PDR × 室外高德 AMap 无缝融合**）

---

## 一、 四人模块边界与数据流闭环图

```mermaid
flowchart TB
    subgraph M2["成员 2：02_hi3861_radar_cane<br/>(Hi3861 + 毫米波雷达 + 外置 JY61P)"]
        Radar["MS60-1211S80M 雷达测距 + 5点中值滤波"]
        ExtImu["外置 JY61P 六轴姿态/四元数采集 (高频主源)"]
        WifiTx["Wi-Fi UDP 发送端"]
        Radar --> WifiTx
        ExtImu --> WifiTx
    end

    subgraph M1["成员 1：01_slam_and_algo<br/>(SLAM 建图 + 步态模型 + 多源融合定位 + 动态避障)"]
        SLAM["Astra Pro + RTAB-Map<br/>导出 .pgm + .yaml + _pois.json"]
        AlgoLib["pathguard_algo 核心算法库 (C++17) + ONNX 步态模型<br/>1. 室内双 IMU 融合 (JY61P + Android 9轴) + MCL-PDR<br/>2. 室内外融合 (MCL-PDR × 高德 AMap 滞回切换与自动入室初始化)<br/>3. 雷达动态障碍物投影 + A* 毫秒级重规划"]
    end

    subgraph M3["成员 3：03_qt_display_hub<br/>(Qt 电脑端监控大屏与数据中转调度)"]
        HubNet["网络收发中转层<br/>UDP(:8888) 接收 + WebSocket(:9001) 服务"]
        QtUI["Qt6 (C++/QML/JS) 监控大屏<br/>渲染 2D 栅格地图 / 实时位置 / 双IMU状态 /<br/>规划路线 / 动态障碍标记 / 距离预警"]
        HubNet <--> QtUI
    end

    subgraph M4["成员 4：04_Android_blind_app<br/>(原生 Android Java 盲用交互 + ImuCollector + AmapPanel + 大模型)"]
        AndroidUI["Android 盲用四页签界面<br/>同步地图、路线、语音/震动、离线/云端/本地 Qwen 大模型"]
        AndroidImu["ImuCollector.java (50Hz)<br/>9轴 TYPE_ROTATION_VECTOR 上传 phone_imu"]
        AmapLoc["AmapPanel.java (高德 SDK)<br/>室外街道地图与高精度 GPS/网络定位"]
    end

    SLAM == "契约01: map.pgm + map.yaml + pois.json" ==> QtUI
    WifiTx == "契约02: UDP :8888 JSON v2.1 (50Hz)" ==> HubNet
    HubNet == "契约03: C++ 函数调用 + ONNX Runtime" ==> AlgoLib
    AlgoLib == "契约03: 融合位姿 + 路线 + 临时障碍 + 预警词" ==> HubNet
    HubNet == "契约04 (下行): WebSocket :9001<br/>scene_meta / nav_state" ==> AndroidUI
    AndroidUI == "契约04 (上行): WebSocket :9001<br/>cmd (目的地/校准/取消)" ==> HubNet
    AndroidImu -. "契约04 (上行): phone_imu (50Hz)<br/>室内双IMU互补融合与断连互备" .-> HubNet
    AmapLoc -. "契约04 (可选扩展): amap_location<br/>室内外滞回切换与出入口平滑交接" .-> HubNet
```

---

## 二、 两套多源定位融合机制（v2.2 核心升级）

### 1. 室内双 IMU 融合（外置 JY61P + Android 自带 9 轴 IMU）
- **物理互补**：成员 2 的外置 **JY61P**（腰部/杖载 6 轴）高频低噪、不受铁门/电梯磁干扰，但缺少磁力计存在慢速航向漂移；成员 4 安卓端 `ImuCollector.java` 通过 `TYPE_ROTATION_VECTOR` 上报的 `phone_imu` 含磁力计融合，长期无陀螺漂移，但易受瞬时磁干扰。
- **算法治理**：成员 1 在 C++17 `PdrMapMatcher::updateWithDualImu()` 中自动完成 **Android 顺时针方位角 → ROS 逆时针航向符号对齐**、**跨时钟域（Hi3861 开机 ms 与 Android Unix 毫秒）独立维护**、**对称低通磁干扰门控（`+35°` 铁门磁干扰自动隔离归零）**，以及 **JY61P 断连时继承个人步长的无感切至安卓兜底、重连无跳变恢复**。

### 2. 室内 MCL-PDR × 室外高德 AMap 融合与无缝切换
- **地理锚定**：成员 1 新增 `IIndoorOutdoorFusionEngine`（`IndoorOutdoorFusion.cpp`），通过建筑地理锚点 `GeoAnchorConfig`（经纬度 + 地图 `+X` 轴正北方位角）实现 GCJ-02 经纬度与室内 2D 地图右手坐标系 `{W}` 双向亚毫米级换算。
- **滞回状态机与自动入室初始化**：综合高德精度、定位类型（GPS/Wi-Fi）、建筑出入口门户 `EntrancePortal` 与雷达室内封闭特征，实现 `Indoor <-> Transition <-> Outdoor` 防乒乓平滑交接；室外步入建筑入口时自动重初始化室内 MCL-PDR，室内 25~150m 粗精度高德信号严格屏蔽、绝不拉偏室内分米级定位。

---

## 三、 全局物理单位与坐标系黄金法则（全员严守！）

### 1. 统一单位标准

| 物理量 | Hi3861 / Android 上传原始 JSON | C++ 算法接口内部 (`core_types.h`) | PC 下发 Android 状态 JSON (`契约 04`) |
| :--- | :--- | :--- | :--- |
| **平面坐标 `(x, y)`** | — | **米 (`m`)**，`double` | **米 (`m`)**，保留 2 位小数 |
| **障碍物距离** | **厘米 (`cm`)**，`int`（无障碍固定传 `999`） | **米 (`m`)**，`double`（无障碍为 `9.99`） | **米 (`m`)**，保留 2 位小数 |
| **姿态角 / 航向角** | **角度 (`deg`)**：JY61P 逆时针为正；**Android `ImuCollector` 顺时针为正**（算法层已设 `android_yaw_clockwise=true` 自动对齐） | 字段显式带 `_rad` 或 `_deg` 后缀（统一逆时针为正） | **角度 (`deg`)**，`[-180, 180]` |
| **三轴加速度** | **重力倍数 (`g`)**（平放静止时模长约 `1.0`） | **`g`**（`1g = 9.80665 m/s²`） | — |
| **三轴角速度** | **度每秒 (`deg/s`)**，`gx, gy, gz` | **`deg/s`**（步态模型输入前转 `rad/s`） | — |
| **四元数** | 无量纲单位四元数 `q0, q1, q2, q3` | `double q0..q3`（重力对齐用） | — |
| **时间戳** | **毫秒 (`ms`)**（允许 Hi3861 开机 ms 与 Android Epoch ms 不同源） | **毫秒 (`ms`)**，`uint64_t` | **毫秒 (`ms`)** |

---

### 2. 世界物理坐标系 `{W}` 与图像像素坐标系 `{G}` 换算公式

- **世界物理坐标系 `{W}`（ROS 右手系，规划路线与定位坐标唯一标准）**：
  - 左下角物理原点 `(origin_x, origin_y)` 由 `map.yaml` 定义；
  - `+X` 向右，`+Y` **向上**；航向角以 `+X` 为 `0°`，**逆时针为正**。
- **图像像素坐标系 `{G}`（`map.pgm`、Qt 界面画布、Android `MapView` 像素坐标）**：
  - 左上角为 `(col = 0, row = 0)`，`+col` 向右，`+row` **向下**（图像宽 `width`、高 `height`、比例尺 `resolution` 米/像素）。

**成员 1、成员 3、成员 4 必须统一使用以下公式进行坐标转换（严禁漏掉 `height - 1 - ...` 翻转 Y 轴！）**：

```cpp
// 1. 世界物理坐标 (x_m, y_m) -> 图像像素行列 (col, row)
int col = static_cast<int>(std::floor((x_m - origin_x) / resolution));
int row = height - 1 - static_cast<int>(std::floor((y_m - origin_y) / resolution));

// 2. 图像像素中心 (col, row) -> 世界物理坐标 (x_m, y_m)
double x_m = origin_x + (col + 0.5) * resolution;
double y_m = origin_y + (height - 1 - row + 0.5) * resolution;
```

---

## 四、 赛场局域网与通信端口约定

演示时统一由 **便携 2.4GHz 路由器或 Android 设备热点** 组成局域网（推荐 SSID：`PathGuard_Net`，密码：`12345678`），Hi3861、笔记本电脑与 Android 平板/手机连接同一局域网：

| 链路方向 | 协议 | 监听端与端口 | 数据频率 |
| :--- | :--- | :--- | :--- |
| `成员 2 (Hi3861 + JY61P + 雷达) -> 成员 3 (Qt 中转)` | **UDP** | PC 监听 `0.0.0.0:8888`（支持 `255.255.255.255` 广播） | **`50 Hz`**（每 `20 ms` 一包） |
| `成员 3 (Qt 中转) <-> 成员 4 (Android App)` | **WebSocket** | PC 监听 `ws://0.0.0.0:9001` | 下行 `nav_state` 常规 `10 Hz`（遇重规划立即推）；上行 `cmd` 按需、`phone_imu` `50 Hz`、`amap_location` `0.5 Hz`（可选） |

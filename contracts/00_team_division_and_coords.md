# 团队四人分工与全局坐标系总约（00_team_division_and_coords）

> **状态**：`v1.0 Frozen`（修改任何跨模块字段须在群内同步并更新 `contracts/` 对应文档）

---

## 一、 四人开发边界与协作流

```mermaid
flowchart LR
    subgraph MemberA["成员 A：嵌入式与建图"]
        A1["01_slam_mapping<br/>Astra Pro + RTAB-Map"]
        A2["02_cane_firmware_hi3861<br/>MS60雷达 + JY61P + UDP"]
    end

    subgraph MemberB["成员 B：C++ 核心算法"]
        B1["Costmap2D 地图膨胀"]
        B2["CanePDR + 地图匹配纠偏"]
        B3["SafetyAStar 动态重规划"]
    end

    subgraph MemberC["成员 C：Qt6/QML 大屏与通信中枢"]
        C1["CaneUdpServer (:8888)<br/>+ VirtualCaneSim"]
        C2["AppController + MapQuickItem"]
        C3["QML/JS 监控大屏"]
        C4["HarmonyWsServer (:9001)"]
    end

    subgraph MemberD["成员 D：鸿蒙移动端 (ArkTS)"]
        D1["WsSyncClient"]
        D2["MiniMapCanvas 同步视图"]
        D3["分级 TTS 语音 + 震动引擎"]
    end

    A1 == "契约01: map.pgm/yaml + pois.json" ==> B1
    A2 == "契约02: UDP JSON (50Hz)" ==> C1
    C1 == "契约03: CaneRawSample" ==> B2
    B1 <--> B2
    B1 <--> B3
    B2 == "契约03: PoseEstimate" ==> C2
    B3 == "契约03: NavPlanResult" ==> C2
    C2 <--> C3
    C2 --> C4
    C4 == "契约04: WebSocket JSON (双向)" ==> D1
    D1 --> D2
    D1 --> D3
```

### Git 协作分支约定
1. `main` 分支保持随时可编译状态。
2. 每人使用功能分支开发后发起合并（或按各自专属目录提交，互不触碰他人源码目录）：
   - 成员 A：`feat/slam-*` 或 `feat/hi3861-*`（仅改 `01_slam_mapping/`、`02_cane_firmware_hi3861/`）
   - 成员 B：`feat/algo-*`（仅改 `03_pc_nav_center_qt/src/{map,localization,planning}/` 及 `tests/`）
   - 成员 C：`feat/qt-ui-*`（仅改 `03_pc_nav_center_qt/src/{core,network,ui_bridge}/` 及 `qml/`）
   - 成员 D：`feat/harmony-*`（仅改 `04_harmony_blind_app/`）
3. 公共契约文件（`contracts/*` 与 `03_pc_nav_center_qt/include/pathguard/*`）变更须经对接双方确认。

---

## 二、 全局物理单位与坐标系黄金法则（全员严守！）

多端联调最常见的 Bug 是**单位混用（厘米 vs 米、角度 vs 弧度）**以及**图像 Y 轴向下导致上下颠倒**。全系统严格统一如下：

### 1. 物理量单位约定

| 物理量 | 导盲杖 UDP 原始包 (`契约02`) | PC 核心算法内部 (`契约03`) | 鸿蒙 WebSocket 帧 (`契约04`) |
| :--- | :--- | :--- | :--- |
| **平面坐标 $(x, y)$** | — | **米 (`m`)**，`double` | **米 (`m`)**，保留 2 位小数 |
| **雷达距离** | **厘米 (`cm`)**，`uint16`（无障碍传 `999`） | **米 (`m`)**，`double` | **米 (`m`)**，保留 2 位小数 |
| **姿态角 / 航向角** | **度 (`deg`)**，`[-180, 180]` | **弧度 (`rad`)**，`(-π, π]` | **度 (`deg`)**，`[-180, 180]` |
| **三轴加速度** | **重力加速度倍数 (`g`)**（静止平放 `az ≈ 1.0`） | **米/二次方秒 (`m/s²`)** 或归一化 `g` | — |
| **时间戳** | **毫秒 (`ms`)**，`uint32`（开机相对时间） | **毫秒 (`ms`)**，`uint64` | **毫秒 (`ms`)**，Unix 时间戳 |

> **关键边界职责**：由 **成员 C 的 `CaneUdpServer`** 在收到 UDP 包转换成 `CaneImuRadarSample` 结构体传给成员 B 之前，统一将角度转为弧度（或按 `core_types.h` 字段后缀 `_deg` / `_rad` 明确标注，杜绝歧义！我们在 `core_types.h` 中所有字段名均强制带单位后缀，如 `dist_m`、`yaw_rad`、`pitch_deg`）。

---

### 2. 三大坐标系与精确换算公式

1. **世界物理坐标系 $\{W\}$（ROS 右手系，核心算法与跨端传输唯一标准坐标！）**
   - 原点：`map.yaml` 中定义的左下角物理坐标 `(origin_x, origin_y)`。
   - 方向：`+X` 向右（东），`+Y` **向上（北）**。
   - 航向角 `yaw`：以 `+X` 轴为 `0° (0 rad)`，**逆时针旋转为正**（即正上方 `+Y` 为 `+90° (+π/2 rad)`，正左方 `-X` 为 `180° (π rad)`，正下方 `-Y` 为 `-90° (-π/2 rad)`）。

2. **栅格像素坐标系 $\{G\}$（`map.pgm` 图像存储及 QML / 鸿蒙 Canvas 绘制坐标）**
   - 原点：图像**左上角**为 `(col = 0, row = 0)`。
   - 方向：`+col`（水平像素 `u`）向右，`+row`（垂直像素 `v`）**向下**。
   - 设图像总宽为 `width` 像素，总高为 `height` 像素，分辨率为 `resolution`（米/像素，典型值 `0.05`）。

3. **双向换算标准公式（成员 B、C、D 必须使用完全一致的公式）**：

   - **世界物理坐标 `(x_m, y_m)` $\rightarrow$ 栅格像素 `(col, row)`**：
     ```cpp
     int col = static_cast<int>(std::floor((x_m - origin_x) / resolution));
     int row = height - 1 - static_cast<int>(std::floor((y_m - origin_y) / resolution));
     ```
   - **栅格像素中心 `(col, row)` $\rightarrow$ 世界物理坐标 `(x_m, y_m)`**：
     ```cpp
     double x_m = origin_x + (col + 0.5) * resolution;
     double y_m = origin_y + (height - 1 - row + 0.5) * resolution;
     ```

---

## 三、 局域网端口与 IP 约定

赛场演示统一使用 **演示用鸿蒙手机开启 `2.4GHz` 个人热点**（推荐热点名称：`PathGuard_Net`，密码：`12345678`），避免赛场公共路由器隔离广播包：

| 通信链路 | 传输协议 | 监听端与端口 | 说明 |
| :--- | :--- | :--- | :--- |
| `Hi3861 导盲杖 -> PC 中心` | **UDP** | PC 监听 `0.0.0.0:8888` | Hi3861 支持向 PC IP 单播或向局域网 `255.255.255.255:8888` 广播（免去每次重烧录修改 PC IP！） |
| `PC 中心 <-> 鸿蒙手机 App` | **WebSocket** | PC 监听 `ws://0.0.0.0:9001` | 鸿蒙 App 输入或自动扫描局域网 `:9001` 端口建立长连接 |

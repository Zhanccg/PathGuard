# 团队四人分工与全局数据/坐标系总约（00_team_division_and_coords）

> **维护负责人**：成员 1（SLAM + 路径规划 + 动态避障 + 全队协议与联调总控）  
> **版本状态**：`v2.0 Frozen`

---

## 一、 四人模块边界与数据流闭环图

```mermaid
flowchart TB
    subgraph M2["成员 2：02_hi3861_radar_cane<br/>(Hi3861 + 毫米波雷达 + 外置 IMU)"]
        Radar["MS60-1211S80M 雷达测距 + 简单滤波"]
        ExtImu["外置 JY61P 姿态/加速度采集 (可选/主推)"]
        WifiTx["Wi-Fi UDP 发送端"]
        Radar --> WifiTx
        ExtImu --> WifiTx
    end

    subgraph M1["成员 1：01_slam_and_algo<br/>(SLAM 建图 + 路径规划 + 动态避障 + 协议联调)"]
        SLAM["Astra Pro + RTAB-Map<br/>导出 .pgm + .yaml 地图"]
        AlgoLib["pathguard_algo 核心算法库 (C++17)<br/>1. PDR + 地图防穿墙匹配定位<br/>2. 雷达距离 -> 临时障碍物投影<br/>3. A* 全局规划与动态重规划"]
    end

    subgraph M3["成员 3：03_qt_display_hub<br/>(Qt 电脑端监控大屏与数据中转调度)"]
        HubNet["网络收发中转层<br/>UDP(:8888) 接收 + WebSocket(:9001) 服务"]
        QtUI["Qt6 (C++/QML/JS) 监控大屏<br/>渲染 2D 栅格地图 / 实时位置 /<br/>规划路线 / 动态障碍标记 / 距离预警"]
        HubNet <--> QtUI
    end

    subgraph M4["成员 4：04_harmony_blind_app<br/>(鸿蒙 ArkTS 界面 + 助盲交互 + 备选手机 IMU)"]
        HmUI["鸿蒙移动端界面<br/>同步显示地图、路线、障碍物距离"]
        HmA11y["助盲核心交互<br/>分级 TTS 语音播报 + 马达震动提示"]
        PhoneImu["[0成本定位方案备选]<br/>调用手机自带 IMU 上传传感数据"]
    end

    SLAM == "契约01: map.pgm + map.yaml + pois.json" ==> QtUI
    WifiTx == "契约02: UDP :8888 JSON (50Hz)" ==> HubNet
    HubNet == "契约03: C++ 函数调用" ==> AlgoLib
    AlgoLib == "契约03: 位姿 + 路线 + 临时障碍 + 预警词" ==> HubNet
    HubNet == "契约04 (下行): WebSocket :9001<br/>同步底图、位置、路线、障碍距离与播报指令" ==> HmUI
    HubNet ==> HmA11y
    PhoneImu -. "契约04 (上行): WebSocket :9001<br/>phone_imu JSON (双模定位切换)" .-> HubNet
```

---

## 二、 双模 IMU 定位无缝兼容机制（全队重点对齐！）

为了同时支持 **“方案一：导盲杖内置 JY61P 一体化采集（成员 2）”** 与 **“方案二：0 成本调用鸿蒙手机自带 IMU（成员 4）”**，系统在协议层和算法层做了标准化统一：
1. 成员 3 的中转中心提供 `imuSourceMode` 开关（`"cane_imu"` 或 `"phone_imu"`，默认优先采用 `"cane_imu"`，若导盲杖 JSON 中 `"has_imu": false` 则自动切换为接收成员 4 上传的 `"phone_imu"`）。
2. 无论数据来自成员 2 的 Hi3861 还是成员 4 的鸿蒙手机，成员 3 均将其填入同一个 `ImuSample` 结构体喂给成员 1 的 PDR 定位函数，**成员 1 的定位与避障算法无需改一行代码即可兼容两种硬件形态**！

---

## 三、 全局物理单位与坐标系黄金法则（全员严守！）

### 1. 统一单位标准

| 物理量 | Hi3861 / 手机上传原始 JSON | C++ 算法接口内部 (`core_types.h`) | PC 下发鸿蒙状态 JSON |
| :--- | :--- | :--- | :--- |
| **平面坐标 `(x, y)`** | — | **米 (`m`)**，`double` | **米 (`m`)**，保留 2 位小数 |
| **障碍物距离** | **厘米 (`cm`)**，`int`（无障碍固定传 `999`） | **米 (`m`)**，`double`（无障碍为 `9.99`） | **米 (`m`)**，保留 2 位小数 |
| **姿态角 / 航向角** | **角度 (`deg`)**，`[-180, 180]` | 字段显式带 `_rad` 或 `_deg` 后缀 | **角度 (`deg`)**，`[-180, 180]` |
| **三轴加速度** | **重力倍数 (`g`)**（平放静止时模长约 `1.0`） | **`g`**（`1g = 9.80665 m/s²`） | — |
| **时间戳** | **毫秒 (`ms`)** | **毫秒 (`ms`)**，`uint64_t` | **毫秒 (`ms`)** |

---

### 2. 世界物理坐标系 `{W}` 与图像像素坐标系 `{G}` 换算公式

- **世界物理坐标系 `{W}`（ROS 右手系，规划路线与定位坐标唯一标准）**：
  - 左下角物理原点 `(origin_x, origin_y)` 由 `map.yaml` 定义；
  - `+X` 向右，`+Y` **向上**；航向角以 `+X` 为 `0°`，**逆时针为正**。
- **图像像素坐标系 `{G}`（`map.pgm`、Qt 界面画布、鸿蒙 `Canvas` 像素坐标）**：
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

演示时统一由**鸿蒙手机开启 `2.4GHz` 个人热点**（推荐 SSID：`PathGuard_Net`，密码：`12345678`），Hi3861 与笔记本电脑连接同一热点组成零外网依赖的低延迟局域网：

| 链路方向 | 协议 | 监听端与端口 | 数据频率 |
| :--- | :--- | :--- | :--- |
| `成员 2 (Hi3861) -> 成员 3 (Qt 中转)` | **UDP** | PC 监听 `0.0.0.0:8888`（支持 `255.255.255.255` 广播） | `20 ~ 50 Hz` |
| `成员 3 (Qt 中转) <-> 成员 4 (鸿蒙 App)` | **WebSocket** | PC 监听 `ws://0.0.0.0:9001` | 状态推送常规 `10Hz`（遇突发重规划立即推送）；手机 IMU 模式上行 `50Hz` |

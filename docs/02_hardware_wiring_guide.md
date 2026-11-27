# 智能导盲杖硬件接线与多端通信协议规范

本文档定义了 **一体化智能导盲杖（Hi3861 + MS60-1211S80M + JY61P）** 的底层硬件引脚分配、传感器原始帧解析格式、坐标系对齐标准，以及 **导盲杖 $\leftrightarrow$ PC（C++/QML） $\leftrightarrow$ 鸿蒙手机（ArkTS）** 之间的局域网通信协议。

---

## 一、 智能导盲杖硬件接线规范

### 1. Hi3861 外设引脚分配（避坑指南）

> [!WARNING] Hi3861 串口使用注意
> Hi3861 芯片共有 3 个硬件 UART，其中 **UART0（GPIO3 / GPIO4）已被开发板板载 USB 转串口芯片（CH340）占用**，用于固件烧录与 `printf` 日志调试，切勿挂载传感器。本项目采用 **UART1 挂载毫米波雷达** + **UART2 挂载 JY61P 姿态模块** 的双独立硬件串口方案，互不抢占总线、实时性最高。

| 外设模块 | 外设引脚 | 连接至 Hi3861 引脚 | 复用功能配置 (`hi_io_set_func`) | 电气与通信参数 |
| :--- | :--- | :--- | :--- | :--- |
| **MS60-1211S80M**<br/>(60GHz 毫米波雷达) | `VCC` | 开发板 `3V3` 或 `5V`（视底板规格） | 电源供电 | $3.3\text{V} \sim 5\text{V}$，平均电流 $\approx 50\text{mA}$ |
| | `GND` | `GND` | 共地 | 必须与 Hi3861 共地 |
| | `TX` | **`GPIO_01`** | `HI_IO_FUNC_GPIO_1_UART1_RXD` | 3.3V TTL，`115200 bps`, 8N1 |
| | `RX` | **`GPIO_00`** | `HI_IO_FUNC_GPIO_0_UART1_TXD` | 用于下发雷达配置/灵敏度指令 |
| **JY61P**<br/>(卡尔曼六轴姿态模块) | `VCC` | 开发板 `3V3` | 电源供电 | $3.3\text{V} \sim 5\text{V}$，工作电流 $< 20\text{mA}$ |
| | `GND` | `GND` | 共地 | 必须共地 |
| | `TX` | **`GPIO_12`** | `HI_IO_FUNC_GPIO_12_UART2_RXD` | 3.3V TTL，建议上位机预置为 `115200 bps`（出厂默认或为 `9600 bps`） |
| | `RX` | **`GPIO_11`** | `HI_IO_FUNC_GPIO_11_UART2_TXD` | 可选：发送 `0xFF 0xAA 0x52` 硬归零航向角 |

*(备选接线：若 GPIO11/12 被底板其他功能占用，JY61P 也支持直接改接 `GPIO_13 (I2C0_SDA)` 与 `GPIO_14 (I2C0_SCL)`，I2C 从机地址 `0x50`。)*

### 2. 导盲杖供电拓扑与续航测算

```mermaid
flowchart LR
    Bat["3.7V 1500mAh 锂聚合物条形电池<br/>（塞入导盲杖手柄管腔）"] --> Charge["Type-C 充放电保护板<br/>(TP4056 + 5V 升压)"]
    Charge --> Switch["杖柄船型/按键电源总开关"]
    Switch --> Hi3861["Hi3861 核心板<br/>(~110mA Wi-Fi 活跃态)"]
    Hi3861 -- "3.3V / 5V" --> MS60["MS60-1211S80M 雷达 (~55mA)"]
    Hi3861 -- "3.3V" --> JY61P["JY61P 姿态模块 (~15mA)"]
```

- **总平均工作电流**：$110 + 55 + 15 = 180\text{ mA}$
- **单次满电理论续航**：$1500\text{ mAh} \times 0.85 / 180\text{ mA} \approx 7.0\text{ 小时}$（完全满足全天比赛调试与多轮答辩演示）。

---

## 二、 嵌入式底层传感器协议解析要点

### 1. JY61P 串口协议快速解析（维特智能标准 11 字节帧）
JY61P 每帧固定 `11 Bytes`，帧头固定为 `0x55`，校验和 `Sum = (0x55 + TYPE + DATA[0..7]) & 0xFF`：
- **加速度包（`TYPE = 0x51`）**：
  $$a_x = \frac{\text{ (int16)(AxH << 8 | AxL) }}{32768.0} \times 16g \quad (\text{单位：}g, \ 1g \approx 9.8\text{ m/s}^2)$$
- **角速度包（`TYPE = 0x52`）**：
  $$\omega_z = \frac{\text{ (int16)(WzH << 8 | WzL) }}{32768.0} \times 2000^\circ/\text{s}$$
- **欧拉角包（`TYPE = 0x53`）**：
  $$\text{Roll} / \text{Pitch} / \text{Yaw} = \frac{\text{ (int16)(High << 8 | Low) }}{32768.0} \times 180.0^\circ$$

> [!TIP] JY61P Z轴零漂抑制技巧
> JY61P 采用 **六轴融合模式（不依赖磁力计）**，优势是**完全不受室内钢筋混凝土、电梯、配电箱与笔记本强磁场干扰**（九轴磁力计在室内极易突变几十度！），轻微的时漂由 PC 端的 **2D 栅格地图走廊方向匹配算法** 自动闭环消除。

### 2. MS60-1211S80M 雷达串口解析要点
- 在 Hi3861 的 `UART1` 接收任务中建立环形缓冲区（Ring Buffer），按觅感固件帧头、帧长与校验字节提取：
  - `target_state`：`0`=无目标，`1`=运动目标，`2`=微动/静止存在目标；
  - `distance_cm`（或 `distance_mm`）：最近有效障碍物的径向距离；
  - `signal_energy`：回波能量强度（可设最低能量门限过滤地板杂波虚警）。

---

## 三、 全局坐标系与空间变换定义

多端协同最容易出错的地方是**坐标系方向不一致**（尤其是地图图像 Y 轴向下，而物理数学坐标系 Y 轴向上）。全系统统一遵循以下标准：

### 1. 三大坐标系定义
1. **世界物理坐标系 $\{W\}$（ROS 标准右手系，单位：米 $\text{m}$）**：
   - 原点由 `map.yaml` 中的 `origin: [x0, y0, yaw0]` 定义（对应地图左下角物理位置）。
   - $+X_W$ 指向地图正右方，$+Y_W$ 指向地图正上方，航向角 $\psi \in (-\pi, \pi]$ 以 $+X_W$ 为 $0^\circ$，**逆时针为正**。
2. **栅格像素坐标系 $\{G\}$（QML / PGM 图像坐标系，单位：像素 `px`）**：
   - 左上角为 $(0, 0)$，$+u$（列 `col`）向右，$+v$（行 `row`）**向下**，图像宽高为 $(W_{\text{img}}, H_{\text{img}})$，分辨率为 $r$（$\text{m/px}$）。
3. **导盲杖本体坐标系 $\{C\}$**：
   - 杖身向前指向为 $+X_C$，向左为 $+Y_C$，垂直杖面向天为 $+Z_C$。

### 2. 世界物理坐标 $\{W\} \leftrightarrow$ 栅格像素坐标 $\{G\}$ 双向转换公式

- **物理坐标 $(x_W, y_W) \rightarrow$ 像素行列 $(u, v)$**（用于 C++ 碰撞查询与 QML 绘制定位点）：
  $$\begin{cases} u = \left\lfloor \dfrac{x_W - x_0}{r} \right\rfloor \\[8pt] v = H_{\text{img}} - 1 - \left\lfloor \dfrac{y_W - y_0}{r} \right\rfloor \end{cases}$$

- **像素行列 $(u, v) \rightarrow$ 物理坐标 $(x_W, y_W)$**（用于 QML 大屏鼠标点击选起点/终点转物理坐标）：
  $$\begin{cases} x_W = x_0 + (u + 0.5) \cdot r \\ y_W = y_0 + (H_{\text{img}} - 1 - v + 0.5) \cdot r \end{cases}$$

### 3. 起点航向一键对齐校准（Heading Offset Calibration）
每次导航开始时，演示者站在已知起点，将导盲杖指向预定义初始通道方向 $\psi_{\text{init\_map}}$（如走廊正北 $+90^\circ$），点击 PC 大屏或鸿蒙手机上的 **“校准起点与朝向”** 按钮，PC 端记录当前 JY61P 原始偏航角 $\psi_{\text{jy61p, 0}}$，此后所有实时角度统一换算为：
$$\psi_{\text{cane}}(t) = \text{WrapToPi}\left(\psi_{\text{jy61p}}(t) - \psi_{\text{jy61p, 0}} + \psi_{\text{init\_map}}\right)$$

---

## 四、 赛场抗干扰网络拓扑与通信协议设计

### 1. 赛场网络部署建议
比赛现场往往有上百个 Wi-Fi 信号，公共路由器极易拥塞丢包。**强烈建议由演示者的鸿蒙手机直接开启 `2.4GHz` 个人热点（固定 SSID 与密码）**，让 **Hi3861 导盲杖** 与 **PC 笔记本电脑** 同时连入鸿蒙手机热点：
- 三端构成封闭私有局域网，UDP 往返延迟稳定在 **`2ms ~ 8ms`**，零外网依赖！

```mermaid
sequenceDiagram
    participant Cane as 智能导盲杖 (Hi3861)
    participant PC as PC 算法中心 & QML大屏 (C++)
    participant Phone as 鸿蒙手机端 (HarmonyOS ArkTS)

    Note over Cane,Phone: 接入同一 2.4GHz 局域网 (手机热点)
    loop 50Hz (每 20ms 一帧)
        Cane->>PC: UDP 单播/广播上报 (IMU姿态 + 毫米波测距)
        PC->>PC: 步态检测 + PDR递推 + 栅格纠偏 + 雷达障碍判别
        alt 检测到突发障碍阻挡当前路线
            PC->>PC: 注入临时障碍层 + 改进 A* 局部重规划 (<2ms)
            PC-->>Phone: WebSocket 立即推送告警帧 (新路径 + 高优语音 + 震动等级)
        else 常规行进状态更新 (10Hz 节流推送)
            PC-->>Phone: WebSocket 推送实时位姿、偏航角与常规导航指令
        end
    end
    Phone->>PC: WebSocket 反向指令 (选择目的地 / 校准起点 / 重播提示)
```

---

### 2. 协议一：`Hi3861 导盲杖 -> PC 中心端`（UDP 端口 `8888`，50Hz）

为兼顾嵌入式端 `snprintf` 调试直观性与 C++ `QJsonDocument` / 快速解析性能，采用**超紧凑单行 JSON 报文**（总长约 110 字节，单包远小于 MTU 1472 字节，绝不粘包分片）：

```json
{
  "seq": 1042,
  "ts": 20840,
  "ax": 0.12,
  "ay": -0.04,
  "az": 1.03,
  "gz": -12.5,
  "r": 2.1,
  "p": -41.8,
  "y": 87.4,
  "d": 135,
  "st": 1
}
```

| 字段名 | 类型 | 单位 / 范围 | 含义说明 |
| :--- | :--- | :--- | :--- |
| `seq` | `uint32` | 递增序号 | 包序列号，PC 端用于统计实时丢包率并在大屏展示 |
| `ts` | `uint32` | `ms` | Hi3861 系统启动毫秒时间戳（用于精确积分与步频计算） |
| `ax, ay, az` | `float` | $g$ | JY61P 三轴加速度 |
| `gz` | `float` | $^\circ/\text{s}$ | Z 轴角速度（辅助识别快速扫杖动作与静止判别） |
| `r, p, y` | `float` | $^\circ$ | JY61P 卡尔曼滤波欧拉角（Roll 横滚、Pitch 俯仰、Yaw 偏航） |
| `d` | `uint16` | `cm` | MS60-1211S80M 前向障碍物距离（无障碍时传 `999`） |
| `st` | `uint8` | `0 / 1 / 2` | 雷达状态：`0`=安全无目标，`1`=有效障碍回波，`2`=微动目标 |

---

### 3. 协议二：`PC 中心端 -> 鸿蒙手机端`（WebSocket 端口 `9001`）

#### （1）下行实时状态与导航同步帧（`type: "nav_state"`，常规 `10Hz`，重规划时立即触发）
```json
{
  "type": "nav_state",
  "timestamp": 1732680012345,
  "pose": {
    "x": 4.25,
    "y": 8.60,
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
    "remainDistM": 11.4,
    "pathPoints": [[4.25, 8.60], [3.80, 9.50], [3.80, 14.20], [6.50, 14.20]],
    "tempObstacles": [[4.28, 9.90]],
    "tts": {
      "speakNow": true,
      "priority": "urgent",
      "text": "前方一点三米发现突发障碍物，请向左前方绕行"
    },
    "vibrationMode": "avoid_left"
  }
}
```

- `alertLevel`：`0`=畅通，`1`=注意（2m内），`2`=规避重规划（1.5m内），`3`=紧急停步（0.5m内）。
- `vibrationMode`：`none` | `pulse_slow` | `avoid_left`（左转节奏震动）| `avoid_right`（右转节奏震动）| `stop_danger`（急促长震）。

#### （2）鸿蒙手机上行控制指令帧（`type: "cmd"`）
```json
{
  "type": "cmd",
  "action": "set_destination",
  "payload": {
    "poiId": "room_302",
    "poiName": "302会议室",
    "targetX": 12.40,
    "targetY": 18.50
  }
}
```
支持的标准 `action` 列表：
- `"calibrate_origin"`：重置当前位置至默认起点并对齐初始航向角；
- `"set_destination"`：选择预设盲人无障碍语义兴趣点（POI）发起全局规划；
- `"repeat_tts"`：盲人未听清时单指双击屏幕重播最近一条导航语音；
- `"emergency_stop"`：结束当前导航。

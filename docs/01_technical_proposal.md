# 基于智能导盲杖与多端协同的室内低成本助盲导航及动态避障系统——竞赛技术方案书

> **面向赛道**：软件开发赛道  
> **核心理念**：**低成本边缘硬件采集 + 高含金量中心软件算法 + 多端低延迟协同展示**  
> **技术栈概览**：`ROS + RTAB-Map`（离线三维建图） · `Hi3861 + MS60-1211S80M + JY61P`（智能导盲杖采集端） · `Qt 6 (C++ / QML / JS)`（PC 算法中心与监控大屏） · `HarmonyOS ArkTS`（随身语音/震动交互与同步渲染）

---

## 一、 项目背景与核心痛点剖析

我国视障群体规模超 1700 万人。在室外场景中，GNSS（北斗/GPS）配合商业地图已能提供基础引导；但在**商场、医院、地铁站、政务大厅、教学楼等大型室内空间**中，卫星信号严重遮挡失效，传统助盲方案面临明显的两难困境：

1. **纯高端穿戴式视觉/激光 SLAM 方案（过重、过贵、功耗高）**：随身携带激光雷达（LiDAR）、RGB-D 深度相机与边缘 GPU 计算盒（如 Jetson 系列），整套硬件成本数千元至上万元，续航短、发热大、佩戴笨重，视障人士日常根本无法负担与穿戴。
2. **传统超声波/红外电子导盲杖（有避障、无全局导航）**：虽然成本低廉，但属于“盲人摸象”式的近距反射提醒——**只知道面前 1 米有障碍物，不知道自己在建筑物的哪个位置，更不知道遇到突发路障后该往左还是往右绕行才能通向目的地**。
3. **室内基站定位方案（UWB / iBeacon 蓝牙信标）**：需要提前在整栋建筑密集铺设定位基站并持续维护供电，场地改造成本极高，难以快速推广。

### 本项目破局思路

本项目紧扣软件开发赛道“**硬件极简化、价值软件化**”的核心逻辑，创新性地提出**“离线视觉建图先验 + 智能导盲杖微传感器融合定位 + 中心动态重规划 + 鸿蒙多端无障碍协同”**的解耦架构：
- **赛前一次扫描，日常零负重通行**：昂贵且耗算力的奥比中光 **Astra Pro** 结构光深度相机仅用于赛前/部署前扫描场地生成标准 2D 占据栅格地图；实际使用时盲人无需佩戴任何摄像头。
- **百元级一体化智能导盲杖（新硬件形态创新）**：在普通导盲杖内部嵌入 **Hi3861 物联网芯片 + 觅感 MS60-1211S80M（60GHz 毫米波雷达）+ JY61P（内置卡尔曼滤波姿态模块）**。遵循盲人原有的持杖习惯，零学习成本，整杖电子元器件BOM成本控制在百元以内。
- **软件算法补齐低成本传感器短板**：通过 **导盲杖摆动姿态解耦算法 + PDR 行人航位推算 + 2D 栅格地图几何约束纠偏 + 改进型安全膨胀动态 A\* 重规划**，用高含金量 C++ 核心算法将百元级微传感器的定位与避障体验提升至准专业级水平。

---

## 二、 系统总体架构设计

为彻底规避嵌入式微控制器的算力瓶颈，同时消除 PC 端与移动端的算法逻辑重复，系统采用 **“边缘轻量化采集 $\rightarrow$ PC 中心集中解算 $\rightarrow$ 双端实时同步渲染与无障碍交互”** 的四层解耦架构：

```mermaid
flowchart TB
    subgraph Stage0["阶段一：赛前离线建图（仅部署期使用）"]
        Cam["奥比中光 Astra Pro<br/>RGB-D 结构光深度相机"] --> ROS["ROS + RTAB-Map<br/>视觉里程计与点云切片投影"]
        ROS --> MapFiles["标准二维栅格地图<br/>map.pgm + map.yaml"]
    end

    subgraph Stage1["阶段二：边缘感知层（一体化智能导盲杖）"]
        Radar["MS60-1211S80M<br/>60GHz 1T2R 毫米波雷达"] -- "UART1 (115200bps)<br/>前方障碍物实时测距" --> MCU["Hi3861 主控芯片<br/>双源时间戳对齐与数据封包"]
        IMU["JY61P 六轴姿态传感器<br/>硬件卡尔曼滤波"] -- "UART2 / I2C (100Hz)<br/>三轴加速度 + 精确欧拉角" --> MCU
    end

    subgraph Stage2["阶段三：中心计算与监控层（PC 端 Qt6 C++ / QML / JS）"]
        CppNet["C++ 网络通信引擎<br/>QUdpSocket + QWebSocketServer"]
        MapMgr["C++ 多层栅格地图引擎<br/>静态层 / 安全膨胀层 / 动态障碍层"]
        PDR["C++ 融合定位引擎<br/>杖体摆动解耦 + PDR + 地图匹配纠偏"]
        Planner["C++ 动态规划引擎<br/>安全代价改进 A* + 局部实时重规划"]
        QmlUI["QML + JavaScript 监控大屏<br/>多层地图动态渲染 / 搜索树动画 / 传感器波形"]

        MapFiles --> MapMgr
        CppNet --> PDR
        CppNet --> MapMgr
        MapMgr <--> PDR
        MapMgr <--> Planner
        PDR --> Planner
        PDR --> QmlUI
        Planner --> QmlUI
    end

    subgraph Stage3["阶段四：随身交互层（HarmonyOS 鸿蒙手机端）"]
        HmSync["WebSocket 实时状态同步"]
        HmCanvas["ArkTS 轻量化地图与路径同步视图"]
        HmVoice["分级 TTS 语音导航播报<br/>（直行 / 转向角度 / 突发避障提示）"]
        HmVib["分级线性马达震动提醒<br/>（多频段距离预警 / 左右引导编码）"]
        HmSync --> HmCanvas
        HmSync --> HmVoice
        HmSync --> HmVib
    end

    MCU == "Wi-Fi UDP 高频低延迟上报 (50Hz)" ==> CppNet
    Planner == "Wi-Fi WebSocket 实时下发位姿/路径/语音指令" ==> HmSync
    HmSync -. "目的地选择 / 起点校准指令" .-> CppNet
```

### 各端职责边界划分

| 子系统模块 | 核心硬件 / 运行环境 | 核心职责 | 设计优势 |
| :--- | :--- | :--- | :--- |
| **离线建图端** | 笔记本电脑 + Astra Pro + Ubuntu ROS | 室内三维环境扫描、闭环检测、输出二维占据栅格地图（`map.pgm` / `map.yaml`） | 赛场演示完全脱离相机，降低穿戴负担与算力消耗 |
| **边缘采集端（智能导盲杖）** | Hi3861 + MS60-1211S80M + JY61P + 锂电池 | 厘米级毫米波前向测距、高精度卡尔曼姿态与加速度采集、Wi-Fi UDP 毫秒级透传 | 一体化隐藏于杖身内，无需复杂物体分类，专注低延迟测距与姿态感知 |
| **中心计算与大屏端** | 笔记本电脑（Windows / Linux）+ `Qt 6 (C++ / QML / JS)` | 承载全部核心算法（PDR、地图匹配、动态障碍物投影、A* 重规划）及评委监控大屏可视化 | C++ 保障毫秒级重规划性能，QML/JS 提供高颜值流畅动画与直观调试面板 |
| **随身交互端** | 鸿蒙智能手机（HarmonyOS ArkTS） | 盲人目的地选择、TTS 语音转向引导、分级震动危险预警、移动端同步路径展示 | 零额外交互硬件成本，充分发挥鸿蒙原生无障碍与多端协同特性 |

---

## 三、 智能导盲杖硬件集成方案设计（创新亮点）

相比将传感器绑在胸口或完全依赖手机手持（盲人行走时可能将手机揣在兜里或拿在手中晃动），本项目将 **Hi3861、MS60-1211S80M 与 JY61P 一体化集成于导盲杖内部**，兼具实用性与工程巧思。

### 1. 核心元器件选型依据

1. **主控与无线传输：海思 Hi3861 开发板**
   - 内置高性能 32bit 微处理器（最高工作频率 160MHz）与原生 2.4GHz Wi-Fi 基带，完美契合鸿蒙生态（OpenHarmony 轻量系统）。
   - 具备丰富的外设接口（UART0 调试口 + **UART1** + **UART2** + **I2C0/I2C1**），恰好无冲突挂载毫米波雷达与姿态模块，无需额外串口扩展芯片。
2. **前向避障传感器：觅感科技 MS60-1211S80M（60GHz 毫米波雷达）**
   - **体积极致微缩**：模组尺寸仅约 `12mm × 11mm`，可直接嵌入直径 16~22mm 的标准铝合金/碳纤维导盲杖管壁开窗处（透波塑料盖板封装，外观无凸起）。
   - **穿透与抗干扰强**：基于 $59 \sim 64\text{ GHz}$ FMCW（调频连续波）与 1T2R 天线架构，不受室内强光、阴影、玻璃反光、烟雾或表面颜色影响（结构光/红外遇透明玻璃落地窗易失效，60GHz 毫米波可稳定检出玻璃门与突发站立行人）。
   - **接口简洁**：3.3V TTL 串口（UART1，115200bps）直出前方最近障碍物距离 $d_{\text{radar}}$ 与运动存在状态。
3. **姿态与步态感知：维特智能 JY61P 六轴姿态模块（替代裸片 MPU6050）**
   - **硬件级算力卸载**：相比裸片 MPU6050 需要主控以高采样率运行软件 DMP 或四元数互补滤波且零漂严重，JY61P 板载独立协处理器与**动态卡尔曼滤波算法**，静态姿态精度达 $0.05^\circ$（X/Y 轴），动态精度 $0.1^\circ$，有效抑制长时积分发散。
   - **接口灵活**：支持 UART（115200bps）与 I2C 双模式，直接以 `100Hz` 输出三轴加速度 $(a_x, a_y, a_z)$、三轴角速度 $(\omega_x, \omega_y, \omega_z)$ 与解算好的欧拉角 $(\text{Roll}, \text{Pitch}, \text{Yaw})$。

### 2. 导盲杖物理布局结构

```mermaid
flowchart LR
    Handle["杖柄握持区<br/>18650/锂聚合物电池 + 电源开关"] --- Upper["中上段电子舱（距手柄 25cm）<br/>Hi3861 主板 + JY61P 刚性贴合固定"]
    Upper --- Mid["中段前视窗（距地面约 50~65cm）<br/>MS60-1211S80M 毫米波雷达<br/>（带补偿仰角安装，朝向正前方水平面）"]
    Mid --- Tip["杖尖触地区<br/>防滑耐磨万向滚轮杖头"]
```

> [!TIP] 雷达安装倾角工程细节
> 盲人正常持杖行走时，导盲杖杆身与地面呈约 $\alpha_0 \approx 40^\circ \sim 45^\circ$ 夹角。我们在杖身中段采用 **$42^\circ$ 斜面支架固定 MS60-1211S80M 雷达**，使持杖自然状态下雷达法线恰好**平行于水平地面**向前探测腰腿高度（$0.5\text{m} \sim 1.2\text{m}$）的障碍物（如座椅、纸箱、行人、玻璃门），避免波束直接打向地面产生虚警！

---

## 四、 核心软件算法深度设计（软件赛道核心竞争力）

本项目的核心技术含金量集中在 PC 中心端（C++ 实现）的四大算法模块，针对低成本硬件的物理局限性进行了专门的数学建模与工程优化。

### 算法一：离线三维建图与多层二维栅格地图构建（SLAM + Multi-Layer Costmap）

1. **RGB-D 离线建图流程**
   - 赛前使用笔记本连接 **Astra Pro**，在 ROS 环境下启动 `astra_camera` 驱动与 `rtabmap_ros` 节点。
   - 融合 RGB 视觉特征（ORB/GFTT）与结构光深度图进行视觉里程计递推与词袋模型（Bag-of-Words）回环检测，消除走廊长距离建图累积误差。
   - 通过 `proj_map` 三维点云高度切片滤波（截取距地面 $0.15\text{m} \sim 1.8\text{m}$ 区间的点云投影，滤除地面噪点与天花板），导出标准 ROS 栅格地图：
     - `map.pgm`：8 位无符号灰度图（像素值 `254` 白色为自由可通行区 Free，`0` 黑色为墙体静态障碍 Occupied，`205` 灰色为未知区域 Unknown）。
     - `map.yaml`：记录地图分辨率 $r$（如 $0.05\text{ m/pixel}$，即每格代表 $5\text{cm} \times 5\text{cm}$）、左下角物理原点 $(x_0, y_0, \theta_0)$ 及占据阈值。
2. **C++ 四层动态代价地图（Multi-Layer Grid Map）设计**
   为保证盲人安全通行（绝不能让规划出的路线紧贴墙壁或桌角擦碰），C++ 后端加载 `map.pgm` 后自动构建四层数据结构：
   - **Layer 0（静态基础层 Static Layer）**：原始建筑墙体、柱子、固定展台。
   - **Layer 1（安全膨胀层 Inflation Layer）**：以盲人半肩宽 + 导盲杖摆幅安全余量 $R_{\text{safe}} = 0.35\text{m}$（对应分辨率 $0.05\text{m}$ 下 $7$ 个栅格）进行距离变换（Distance Transform）。距离障碍物 $\le R_{\text{core}} (0.20\text{m})$ 标记为**禁行碰撞区**；$0.20\text{m} < d \le 0.60\text{m}$ 赋予指数衰减的安全惩罚代价：
     $$C_{\text{inflate}}(d) = C_{\text{max}} \cdot \exp\left(-\lambda \cdot (d - R_{\text{core}})\right)$$
     从而使后续 A* 规划天然具备**“自动居中走走廊中央”**的拟人化安全特性。
   - **Layer 2（突发临时障碍物层 Temporal Obstacle Layer）**：存储毫米波雷达实时探测并投影的突发障碍栅格，每个栅格附带**置信度权重 $w \in [0, 1]$ 与生存时间戳 TTL（如 $15\text{s}$）**——连续多帧测到同一位置障碍物才确认为有效阻挡（防噪点闪烁），超时后缓慢衰减清除（适应行人走开后的通道恢复）。

---

### 算法二：导盲杖姿态解耦与改进型 PDR 行人航位推算

这是将 JY61P 放入导盲杖后**最具创新性和答辩区分度的算法设计**。普通手持手机 PDR 假设传感器航向等于人体前进航向，但导盲杖在行走中存在**左右探路扫动（Sweeping）**与**杖尖触地冲击（Tapping）**两大干扰：

#### 1. 杖体扫动航向解耦（Cane-Swing Heading Decoupling）
设 JY61P 输出的实时偏航角（经上电初始对准地图坐标系偏置校准后）为 $\psi_{\text{cane}}(t)$。盲人左右扫杖呈现准周期对称摆动特征：
$$\psi_{\text{cane}}(t) = \psi_{\text{walk}}(t) + A_{\text{swing}} \sin(\omega_s t + \phi)$$
- **双通道航向分离策略**：
  - **瞬时杖头朝向 $\psi_{\text{cane}}(t)$**：不做强平滑，直接保留用于**毫米波雷达测距点的空间坐标投影**（杖头指哪，雷达测到的障碍物就精准标在地图对应角度上！）。
  - **人体行进主航向 $\psi_{\text{walk}}(t)$**：采用**极值包络中线提取 + 自适应低通滤波**。当检测到 $\dot{\psi}_{\text{cane}}(t)$ 周期性过零反转（处于扫杖状态）时，提取相邻左摆极值 $\psi_{\max}$ 与右摆极值 $\psi_{\min}$ 的中值：
    $$\hat{\psi}_{\text{walk}} = \alpha \cdot \frac{\psi_{\max} + \psi_{\min}}{2} + (1 - \alpha) \cdot \psi_{\text{walk, prev}}$$
    当角速度方差低于阈值（持杖静止直行）时，平滑切换为 JY61P 实时滤波航向。

#### 2. 抗敲击干扰步态检测与 Weinberg 非线性步长估计
- **三轴合加速度与带通滤波**：计算消除重力分量后的三轴合加速度模值：
  $$a_{\text{mag}}(t) = \sqrt{a_x^2(t) + a_y^2(t) + a_z^2(t)} - g$$
  杖尖敲击地面会产生高频尖峰脉冲（持续时间 $< 40\text{ms}$，频段 $> 15\text{Hz}$），而人体迈步重心起伏频率集中在 $0.8\text{Hz} \sim 3.0\text{Hz}$。通过二阶 **Butterworth 低通滤波器（截止频率 $3.5\text{Hz}$）** 彻底滤除杖尖触地高频毛刺，再结合**双门限峰值检测（最小步间间隔 $\Delta t_{\min} = 0.35\text{s}$ + 动态峰谷幅值门限）**精准识别真实迈步时刻 $t_k$。
- **Weinberg 自适应步长模型**：根据当前步周期内的垂直/合加速度最大值 $a_{\max}$ 与最小值 $a_{\min}$ 动态估算步长 $L_k$（步子迈得急则步幅自动变大）：
  $$L_k = K_{\text{weinberg}} \cdot \sqrt[4]{a_{\max, k} - a_{\min, k}}$$
  其中 $K_{\text{weinberg}}$ 为个体标定系数（默认值 $0.45$，可在 PC 端面板一键标定微调），并限制在合理生理区间 $L_k \in [0.35\text{m}, 0.85\text{m}]$。
- **PDR 航位递推公式**：
  $$\begin{cases} x_k^{\text{raw}} = x_{k-1} + L_k \cos(\hat{\psi}_{\text{walk}, k}) \\ y_k^{\text{raw}} = y_{k-1} + L_k \sin(\hat{\psi}_{\text{walk}, k}) \end{cases}$$

---

### 算法三：基于 2D 栅格地图的几何约束与雷达测距融合纠偏（Map Matching）

纯 IMU 航位推算在行走数十米后必然因航向微小漂移出现“穿墙”现象。本项目利用已知高精度 2D 栅格地图先验与毫米波雷达距离观测，设计了**三级渐进式地图匹配纠偏机制**：

```mermaid
flowchart LR
    Raw["PDR 原始推算步<br/>(x_k-1, y_k-1) -> (x_raw, y_raw)"] --> Ray["1. Bresenham 线段穿墙检测"]
    Ray -- "未穿墙且处于安全区" --> RadarCheck["3. 雷达静态墙距一致性微调"]
    Ray -- "发生穿墙 / 踏入障碍格" --> Snap["2. BFS 最近可通行域投影拉回<br/>+ 走廊主方向航向自校准"]
    Snap --> RadarCheck
    RadarCheck --> Final["输出修正后最优位姿<br/>(x_k, y_k, ψ_corrected)"]
```

1. **Bresenham 连线穿墙拦截（防穿墙硬约束）**
   每迈出一步，不仅检查落点 $(x_k^{\text{raw}}, y_k^{\text{raw}})$ 所在栅格是否为障碍物，还对 $(x_{k-1}, y_{k-1}) \rightarrow (x_k^{\text{raw}}, y_k^{\text{raw}})$ 整条位移线段执行 **Bresenham 栅格光线追踪**（防止一步跨过薄隔断墙）。
2. **最近可通行点几何投影与走廊航向自修正**
   一旦检测到线段触碰静态墙体（Static Layer）或禁行膨胀区：
   - **位置拉回（Position Clamping）**：沿墙体法向量方向或通过局部广度优先搜索（BFS），将坐标投影回距离墙面保持安全间距 $R_{\text{safe}}$ 的最近自由栅格 $(x_k^{\text{corr}}, y_k^{\text{corr}})$。
   - **走廊方向航向纠偏（Corridor Heading Alignment）**：若连续 $N=3$ 步均向同一侧墙面挤压（典型如直走走廊但陀螺仪慢漂了 $5^\circ$），算法提取局部墙体边缘主方向 $\psi_{\text{wall}}$，对航向偏置 $\Delta\psi_{\text{bias}}$ 施加柔和的比例修正：
     $$\Delta\psi_{\text{bias}} \leftarrow \Delta\psi_{\text{bias}} + \eta \cdot (\psi_{\text{wall}} - \hat{\psi}_{\text{walk}}), \quad (\eta = 0.15)$$
     实现**“越走越准、顺走廊自动回正”**的惊艳效果！
3. **毫米波雷达墙距匹配 vs. 突发障碍判别（一箭双雕的核心逻辑！）**
   这是连接“定位纠偏”与“动态避障”的关键枢纽！设导盲杖当前瞬时姿态为 $(\text{Pitch}, \psi_{\text{cane}})$，雷达安装补偿角为 $\alpha_0$，实测距离为 $d_{\text{radar}}$：
   - 首先计算水平投影有效距离（过滤杖头过度抬高朝天或过度压低戳地时的无效帧，仅在 $|\text{Pitch} - \alpha_0| \le 20^\circ$ 时有效）：
     $$d_{\text{horiz}} = d_{\text{radar}} \cdot \cos(\text{Pitch} - \alpha_0)$$
   - 在已有静态栅格地图上，从当前定位点 $(x_k, y_k)$ 沿瞬时杖头方向 $\psi_{\text{cane}}$ 进行**虚拟射线投射（Raycasting）**，求出地图已知静态墙体的理论距离 $d_{\text{map}}$：
     - **情形 A（静态墙面辅助纠偏）**：若 $|d_{\text{horiz}} - d_{\text{map}}| < \varepsilon_{\text{match}}$（如 $0.30\text{m}$），说明雷达打到了地图上已有的墙面！此时可直接利用高精度雷达测距消除沿射线方向的定位纵向累积误差。
     - **情形 B（突发动态障碍物检出！）**：若 $d_{\text{horiz}} < d_{\text{map}} - 0.45\text{m}$ 且 $0.25\text{m} \le d_{\text{horiz}} \le 2.50\text{m}$，说明在原本空旷的可通行区域内**出现了原地图没有的突发障碍物（如临时摆放的纸箱、座椅、驻足路人）**！

> [!IMPORTANT] 导盲杖自然扫动 = 虚拟扇形激光雷达（Virtual Sector Scan）
> 当盲人左右自然摆动导盲杖时，C++ 后端将连续高频上报的 $(d_{\text{horiz}}(t), \psi_{\text{cane}}(t))$ 极坐标序列实时投射到世界坐标系：
> $$\begin{cases} x_{\text{obs}} = x_k + d_{\text{horiz}} \cos(\psi_{\text{cane}}) \\ y_{\text{obs}} = y_k + d_{\text{horiz}} \sin(\psi_{\text{cane}}) \end{cases}$$
> 单颗几十元的点测距毫米波雷达配合 JY61P 偏航角，瞬间在软件端合成出**前向 $\pm 45^\circ$ 扇形区域的二维障碍轮廓点云**，准确刻画出障碍物的宽度与可绕行侧！

---

### 算法四：安全感知改进型 A* 全局规划与毫秒级局部动态避障

#### 1. 安全感知代价函数改进 A* 算法
在二维栅格图上采用 **8 邻域搜索**，综合路径长度、离墙安全距离与拐弯平滑度构造评估函数：
$$f(n) = g(n) + h(n)$$
- **启发函数 $h(n)$**：采用完美匹配 8 邻域网格的 **Octile 对角距离**（比曼哈顿距离更平滑，比欧氏距离计算更快且满足可采纳性）：
  $$h(n) = D \cdot (\Delta x + \Delta y) + (\sqrt{2}D - 2D) \cdot \min(\Delta x, \Delta y)$$
- **累积移动代价 $g(n)$**：引入安全膨胀层代价 $C_{\text{inflate}}(n)$ 与转向惩罚代价 $C_{\text{turn}}(n_{\text{prev}}, n)$（减少频繁锯齿状折线拐弯，降低盲人听觉指令负担）：
  $$g(n) = g(n_{\text{prev}}) + \text{dist}(n_{\text{prev}}, n) \cdot \left(1 + \beta \cdot C_{\text{inflate}}(n)\right) + \gamma \cdot C_{\text{turn}}$$

#### 2. 视线简化（Line-of-Sight Path Pruning）与语义转向指令提取
原始栅格 A* 输出的是密集像素折线，若直接用于语音播报会产生大量琐碎提示。我们通过**膨胀层无碰撞视线裁剪算法**将百余个像素点压缩为稀疏的关键导航路标点（Waypoints）序列 $\{W_0, W_1, \dots, W_m\}$，并根据当前人体朝向 $\hat{\psi}_{\text{walk}}$ 与下一路标方位角差 $\Delta\theta$ 生成符合盲人直觉的**钟点制 / 角度制语音语义指令**：
- $|\Delta\theta| \le 15^\circ$：`"请保持直行，距离下一路口 X 米"`
- $15^\circ < \Delta\theta \le 60^\circ$：`"请向左前方微调（11点钟方向）绕行"`
- $\Delta\theta > 60^\circ$：`"前方路口请左转"`

#### 3. 突发障碍注入与实时局部重规划闭环
1. 当毫米波雷达连续 $K=3$ 帧（约 $60\text{ms}$）在同一栅格邻域触发**情形 B（突发障碍物）**时，将该栅格及其周围安全膨胀半径 $R_{\text{temp}} = 0.30\text{m}$ 写入 **Layer 2（临时障碍物层）**。
2. **按需重规划触发器（On-Demand Replanning）**：仅当新增临时障碍膨胀区**与当前剩余规划路径发生空间交集（遮挡了既定路线）**时，立即以盲人当前实时坐标 $(x_k, y_k)$ 为新起点触发改进 A* 重规划（典型室内 $400 \times 400$ 栅格地图在 C++ 优先队列优化下耗时 **$< 2\text{ms}$**）。
3. 系统自动对比左右两侧可通行余量，选择最优绕行侧，同步刷新 PC 大屏与鸿蒙手机视图，并高优先级抢占播报语音预警与急促震动提示：`"注意！前方 1.2 米发现突发障碍物，已重新规划路线，请向右前方绕行"`。

---

## 五、 多端协同软件工程架构

### 1. PC 中心与大屏监控端（Qt 6：`C++` + `QML` + `JavaScript`）

采用现代 **Qt Quick 前后端彻底分离架构**，既发挥 C++ 极致运算效率，又利用 QML 硬件加速渲染与 JS 灵活脚本打造极具视觉冲击力的竞赛答辩监控大屏：

```mermaid
classDiagram
    class AppController {
        +Q_PROPERTY currentPose
        +Q_PROPERTY radarDistance
        +Q_PROPERTY navInstruction
        +loadMap(yamlPath)
        +setStartPose(x, y, yaw)
        +setGoalPosition(x, y)
        +injectSimObstacle(x, y)
    }
    class CaneUdpReceiver {
        -QUdpSocket socket
        +parsePacket(datagram)
        +caneDataReceived(ax, ay, az, roll, pitch, yaw, distMm)
    }
    class GridMapEngine {
        -vector~uint8~ staticLayer
        -vector~float~ inflationLayer
        -vector~TempObs~ temporalLayer
        +raycastDistance(x, y, rad) float
        +isLineCollisionFree(p1, p2) bool
        +addTemporalObstacle(x, y, ttl)
    }
    class PdrMapMatcher {
        +processImuSample(...)
        +detectStepAndHeading(...)
        +applyMapConstraints(...)
    }
    class DynamicAStarPlanner {
        +planPath(start, goal) QVariantList
        +pruneWaypoints(rawPath) QVariantList
        +checkPathBlocked(currentPath) bool
    }
    class HarmonySyncServer {
        -QWebSocketServer wsServer
        +broadcastStateJson(pose, path, alertLevel, ttsText)
    }
    class MapCanvasItem {
        <<QQuickPaintedItem / QML Canvas>>
        +renderLayers()
        +renderSearchTreeAnimation()
        +renderRadarFovCone()
    }

    AppController --> CaneUdpReceiver
    AppController --> GridMapEngine
    AppController --> PdrMapMatcher
    AppController --> DynamicAStarPlanner
    AppController --> HarmonySyncServer
    AppController <.. MapCanvasItem : Q_PROPERTY & Signals 绑定 QML/JS
```

#### QML + JavaScript 监控大屏四大功能分区设计
1. **中央主视口（交互式 2D 多层战术导航沙盘）**：
   - 支持鼠标滚轮无级缩放、拖拽平移，点击地图直接设置起点朝向、导航终点或**手动点击注入虚拟障碍物（用于无硬件离线演示与压力测试）**。
   - 叠加渲染：底图（黑白灰栅格）$\rightarrow$ 半透明蓝色安全膨胀带 $\rightarrow$ 红色闪烁临时障碍物块 $\rightarrow$ 绿色全局原规划虚线 vs. 亮青色动态绕行实线 $\rightarrow$ 导盲杖实时位置图标与橙色半透明毫米波扇形探测波束。
2. **左侧状态栏（智能导盲杖数字孪生面板）**：
   - 使用 QML + JS 绘制导盲杖俯仰角（Pitch）与扫动偏航角（Yaw）实时罗盘动画、步数统计、当前行进速度、地图纠偏触发次数统计。
3. **底部实时波形示波器（JS Canvas 滚动曲线）**：
   - 双通道同步滚动绘制：**合加速度步态波峰检测曲线**（直观向评委展示每迈一步一个红点标记，敲击毛刺被平滑滤除）与 **MS60 毫米波雷达实时距离曲线**（遇到障碍物曲线骤降越过红色预警线）。
4. **右侧调试与赛事演示控制台**：
   - 一键切换“实机硬件模式 / 轨迹回放模式 / 纯软件仿真模式”；实时调节 Weinberg 步长系数 $K$、膨胀安全半径 $R_{\text{safe}}$、雷达触发距离阈值；实时滚动输出语音播报日志与鸿蒙客户端在线状态。

---

### 2. 鸿蒙移动端（HarmonyOS NEXT / ArkTS）设计

移动端围绕**视障友好（Accessibility-First）**与**评委同屏观摩**双重视角设计：
- **极简高对比度无障碍交互区**：下半屏采用超大尺寸高对比度（黑底亮黄/亮白）网格按钮（如“前往服务台”、“前往电梯口”、“前往洗手间”、“紧急求助/重播当前指令”），全面适配鸿蒙 TalkBack 屏幕朗读与全屏手势盲操。
- **实时同步沙盘缩略视图**：上半屏通过 ArkTS `Canvas` 组件实时绘制 PC 端通过 WebSocket 下发的轻量化位姿与重规划路径（供协助家属或答辩评委在手机端直观验证双端毫秒级同步效果）。
- **多模态感官反馈编码（语音 + 触觉）**：
  - **语音引擎（`@ohos.multimedia.tts`）**：设置正常导航播报（普通优先级，防刷屏冷却 $3\text{s}$）与突发避障告警（最高优先级，立即打断旧播报插播绕行方向）。
  - **分级触觉震动（`@ohos.vibrator`）**：
    - 前方无突发障碍：静默不打扰；
    - $1.2\text{m} < d \le 2.0\text{m}$（注意级）：低频轻柔脉冲震动（每 $1\text{s}$ 一次）；
    - $d \le 1.2\text{m}$ 且触发重规划（规避级）：连续两次短促左/右节奏编码震动 + 语音引导；
    - $d \le 0.5\text{m}$（紧急刹停级）：高频持续急促强震动，提示立即停步。

---

## 六、 赛场现场答辩演示流程设计（高分脚本）

为了在 5~8 分钟的比赛答辩与现场演示环节最大化展现系统稳定性与算法深度，设计如下**三幕递进式演示流程**：

1. **第一幕：展示赛前建图成果与系统连接（30秒）**
   - 在 PC 端 Qt/QML 大屏一键加载提前用 Astra Pro 扫描赛场走廊/教室生成的 `map.pgm` 与 `map.yaml`，开启膨胀层开关，向评委展示算法自动生成的走廊居中安全代价场；导盲杖上电、鸿蒙手机打开 App，大屏右上角双绿灯亮起显示毫秒级连接成功。
2. **第二幕：正常助盲导航与地图匹配防穿墙验证（90秒）**
   - 演示者佩戴眼罩（或模拟视障状态）手持智能导盲杖站在起点，在鸿蒙手机盲操点击“前往终点 B”。
   - QML 大屏瞬间生成居中全局路径，手机播报出发指令。演示者沿途自然左右轻扫导盲杖迈步前行，评委可在 PC 大屏实时看到：**步态波峰精准计数、导盲杖扫动航向被平稳解耦、即使故意轻微走偏靠近墙边，Map Matching 算法也会自动修正漂移防止穿墙**。
3. **第三幕：突发动态障碍拦截与毫秒级局部重规划（核心高潮，90秒）**
   - 在演示者行进路线正前方 $1.8\text{m}$ 处，另一名队员**突然放置一个大纸箱或直接站到路中间充当突发障碍物**。
   - 导盲杖上的 `MS60-1211S80M` 毫米波雷达瞬间检出距离突变 $\rightarrow$ QML 大屏上橙色雷达扇区立即在对应坐标打上**红色闪烁“临时障碍物”栅格** $\rightarrow$ 原路线瞬间切换为绕过纸箱左侧的亮青色重规划路线（耗时 $< 2\text{ms}$） $\rightarrow$ 鸿蒙手机同步震动并播报“前方1.5米发现障碍物，请向左前方绕行”，引导演示者丝滑绕过障碍抵达终点！

---

## 七、 项目核心创新点与获奖竞争力总结

1. **架构解耦，兼顾超低硬件成本与旗舰级算法表现**：将昂贵的视觉 SLAM 剥离至部署期一次性离线完成，运行期仅靠百元级智能导盲杖 + 中心软件算法实现室内全局定位导航与动态避障闭环，极具商业落地性价比。
2. **导盲杖微传感器运动学解耦与“虚拟扇形雷达”合成**：针对 JY61P 与 MS60-1211S80M 嵌入导盲杖的真实物理场景，首创**扫杖摆动航向中轴分离算法**与**单点毫米波测距随杖摆动合成二维扇形避障点云机制**，变“导盲杖晃动干扰”为“宽视场空间扫描优势”。
3. **双向互哺的定位—避障耦合判别机制**：通过栅格地图虚拟射线投射对比 $d_{\text{radar}}$ 与 $d_{\text{map}}$，同一颗雷达在无遮挡时充当“墙距定位纠偏尺”，遇遮挡时秒变“动态避障触发器”，一器两用。
4. **现代全栈跨端技术融合（OpenHarmony + ROS + Qt6 C++/QML/JS）**：打通嵌入式物联网（Hi3861）、机器人建图生态（ROS RTAB-Map）、高性能桌面可视化引擎（C++/QML）与国产鸿蒙移动操作系统（ArkTS），工程完整度高、演示视觉效果直观震撼。

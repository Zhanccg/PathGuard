# Hi3861 端侧步态模型资源占用与耗时实测报告

> **编译工具链**：OpenHarmony LiteOS-M Docker (`hispark_pegasus` / `riscv32-unknown-elf-gcc 7.3.0`)
> **对比方式**：同一份固件源码严格 A/B 对照（仅切换 `src/cane_main_app.c` 中 `CANE_ENABLE_GAIT_MODEL` 为 `0` 与 `1`），使用 `riscv32-unknown-elf-size` 与 `riscv32-unknown-elf-nm` 精确统计字节级增量。
> **部署配置**：统一来源于 [`deploy_config.json`](deploy_config.json)（`shallow_rf`，12 棵树 / 深度 4，`threshold = 0.710`，零 `<math.h>` 依赖，含 `step_ts`/`step_span` 输出与 `hi_get_us()` 计时插桩）。

---

## 一、精确 Flash 与静态 RAM 占用（RISC-V ELF 实测）

| 统计口径 | `GAIT_MODEL = 0`（基线） | `GAIT_MODEL = 1`（含模型+计步+插桩） | **净增量（实测）** | 占 Hi3861 总资源比例 |
| :--- | :---: | :---: | :---: | :---: |
| **整机 ELF `.text`（代码 + 常量）** | `916,820 B` | `925,716 B` | **`+8,896 B`（`+8.69 KB`）** | `0.42%`（/ 2 MB Flash） |
| **整机 ELF `.data`（初始化静态区）** | `6,288 B` | `6,288 B` | **`0 B`** | `0.00%` |
| **整机 ELF `.bss`（静态 RAM）** | `60,388 B` | `61,668 B` | **`+1,280 B`（`+1.25 KB`）** | `0.35%`（/ 352 KB SRAM） |
| **整机可烧录 `.bin` 镜像体积** | `712,228 B` | `721,124 B` | **`+8,896 B`（`+8.69 KB`）** | `0.42%`（/ 2 MB Flash） |
| `cane_main_app.o` `.text` | `3,116 B` | `12,916 B` | `+9,800 B`（`+9.57 KB`） | — |
| `cane_main_app.o` `.bss` | `56 B` | `1,336 B` | `+1,280 B`（`+1.25 KB`） | — |

### 关键符号明细（`riscv32-unknown-elf-nm -S`）
- `s_gait_tracker`（`.bss` 全局静态状态机，含 6×50 滑窗、投票队列、波峰检测与 `step_ts`/`step_span`）：**`1,280 B`（`0x500`）**，不占任务栈。
- `GAIT_DFT_COS` + `GAIT_DFT_SIN`（`.rodata` 1~3 Hz 三角查找表）：`600 B + 600 B = 1,200 B`。
- `gait_sqrtf`（零 `<math.h>` 依赖单精度开方）：`266 B`。
- `cane_append_gait_json`（UDP 5 字段追加）：`198 B`。
- **单次推理瞬时栈峰值（确定性估算）**：约 `1.7 KB`（6 通道连续窗拷贝 `1,200 B` + `amag/d` `400 B` + 16 维特征 `64 B` + 标量），远低于 `CaneMainTask` 分配的 `8,192 B` 任务栈。

---

## 二、开发板实机推理耗时测量（`hi_get_us()` 硬件微秒计时）

固件 `src/cane_main_app.c` 已内置基于海思底层微秒定时器 `hi_get_us()` 的实测插桩，每次实际触发 50 帧特征提取 + 12 棵随机森林推理（每 10 帧 / 200 ms 一次）均精确累计 `last / avg / max` 微秒耗时，并在 UART0（`115200 bps`）串口日志实时输出：

```text
[PathGuard][...,g_us=<最近一次us>/<平均us>/<峰值us>] {"seq":...,"mv":1,"mvp":0.92,"steps":12,"step_ts":24680,"step_span":0.374}
```

- **当前状态**：代码插桩与镜像编译已完成，待烧录至 Hi3861 实体开发板并连接 JY61P 采集 10 秒串口日志后，将实测 `g_us` 均值/峰值填入下表：

| 指标 | 实测值（Hi3861 160 MHz RISC-V） | 说明 |
| :--- | :---: | :--- |
| 单次 50 帧特征提取 + 12 树推理平均耗时 | *待烧录板子读取串口 `g_us` 第 2 项* | 每 200 ms 执行 1 次（50 Hz 周期裕量 `20,000 us`） |
| 单次推理峰值耗时 | *待烧录板子读取串口 `g_us` 第 3 项* | 实测应远小于单周期 `20,000 us` |
| Python vs C 20 窗盲测最大概率偏差 | **`0.000000`**（`0/20` 类别错配） | `gcc -O2 -Wall -Wextra -Werror` 实测通过 |

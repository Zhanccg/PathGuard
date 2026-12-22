# PathGuard2（AI 赛道）— 助盲导航安卓端 + 本地部署微调大模型

PathGuard2 是 PathGuard 完整客户端的 **AI 赛道版本**：保留主赛道全部功能（WebSocket 9001 连接队友电脑端、`scene_meta` / `nav_state` 实时数据、盲用大按钮、音量键盲操作、语音/震动提示、室内地图、收藏、IMU、离线演示、场景自动缓存），并把**语音理解层替换为平板本地部署的微调大模型**：

```
按住说话 / 三连击音量上键（VAD 自动结束）
   → sherpa-onnx + Paraformer 离线语音识别（本地 CPU，约 0.1 秒）
   → 本地微调 Qwen2.5-1.5B-Instruct（QLoRA 合并 → GGUF Q5_K_M，llama.cpp JNI，CPU 本地推理，KV 前缀缓存）
   → 意图 JSON（navigation / query_location / query_remaining_* / query_obstacle / pause / cancel / reject+澄清）
   → 映射到主赛道动作：匹配当前 scene_meta POI → set_destination 发给电脑端；距离/步数/时间/障碍/位置直接读实时 nav_state 回答；取消走二次确认
   → 系统 TTS 中文播报 + 震动
```

**全程不联网、不调用云端大模型**（已移除云端地址与密钥）；模型权重固定，可复现、现场不受网络影响。

## 界面（横屏四页签，盲用优先）

| 页签 | 说明 |
|---|---|
| **导航（默认）** | 盲用主界面：顶栏连接胶囊（点击可改导航服务 IP）+「● 本地模型」胶囊（就绪绿/加载中灰/失败红）+ 室内/室外切换；中间大块「按住说话」；底部「播报 / 常去 / 结束」大按钮；顶部大状态与上次回答大字显示；全语音播报 + 震动 |
| **完整（模型后台数据）** | 给开发者/答辩看模型后台：模型信息（线程/上下文/耗时/调用次数）、最近 ASR 文本、原始输出、解析 JSON、执行动作、实时 scene_meta / nav_state 快照、5 个快速测试例句、文本测试输入框 |
| **地图** | 全屏自制室内地图（`MapView`）：队友 scene_meta 下发的底图与 POI、nav_state 的路线/位姿/障碍点；不使用高德 |
| **收藏** | 常去地点（点击发送 set_destination），本地持久化 |

盲用交互与主赛道一致：三连击音量上键唤醒（相邻松手 ≤0.5s，开口后停顿约 1.1s 或 4s 未开口/12s 上限自动结束）、按住屏幕大区域或按住音量下键说话、短按音量上键重播、长按音量上键结束导航、`使用说明` 弹窗含预设例句与键盘兜底（麦克风异常时可用）。设备控制类指令（打开地图/帮助/静音/演示/重连/退出等）走规则快路径，不占用模型推理。

## 效果与验证（已实测）

- **模型**：Qwen2.5-1.5B-Instruct + QLoRA（4bit，r=8，α=16，dropout 0.05，lr 2e-4，epoch 3，bs 1×梯度累积 8，max_len 512）；数据为教室场景 8 地点模板 2500 条 + 动态场景增强，指令模板中的 `{{POIS}}` 在 App 运行时用 `scene_meta` 实时地点列表替换（训练时也教模型从给定列表里找目的地）。
- **GGUF Q5_K_M 复测**：独立测试集 250 条完全匹配 **249/250（99.6%）**，意图 99.6% / JSON 100% / 目的地 100% / 澄清 100% / 拒答 100%；未用 Q4_K_M（掉 2 条，含“三楼实训室”误选）。
- **模拟器联调（x86_64，CPU 较慢）**：连接 mock 电脑端，收到 8 POI 的 `scene_meta` 自动替换；“带我去靠窗座位区”→本地模型输出 `navigation`→电脑端收到 `set_destination`；“还有多远”“前面有障碍吗”→读实时 `nav_state` 回答；同一会话第二次提问约 **1.9 秒**（KV 前缀缓存）；首次提问因预填充约数十秒（模拟器；真机平板明显更快，实测为准）。
- **真机平板速度/麦克风 VAD 阈值** 需在目标平板实测微调（阈值集中在 `SttRecorder` 顶部，见 `修改指南.md`）。

截图见 [`docs/screenshots/`](docs/screenshots)：盲用主界面、模型后台数据页、室内地图页、三连击唤醒。

## 目录结构

```
PathGuard2-Android/
├─ app/src/main/java/com/pathguard2/app/
│   ├─ MainActivity.java    四页签、盲用交互、本地模型路由（processNaturalLanguage / routeLocalIntent）、后台页刷新
│   ├─ LocalModel.java      模型文件准备、llama JNI 加载与生成、JSON 提取
│   ├─ LlamaEngine.java     本地推理引擎封装
│   ├─ OfflineStt.java / SttRecorder.java / TtsSpeaker.java  离线识别、录音(VAD)、系统 TTS
│   ├─ WsClient.java / Protocol.java / MapView.java / VoiceHaptic.java / Narrator.java
│   ├─ ImuCollector.java / LocalSim.java / MemoryStore.java / DemoScene.java
│   ├─ VoiceCommandParser.java / AppConfig.java
├─ native/llama_jni.cpp + CMakeLists.txt   llama.cpp JNI（arm64-v8a / x86_64）
├─ app/src/main/assets/instruction.txt     系统提示词（含 {{POIS}} 占位符）
├─ app/src/main/res/layout/                activity_main + view_blind / view_map / view_backend / view_memory
├─ 修改指南.md                              参数、提示词、换地点名单、编译原生库说明
└─ docs/screenshots/                       界面截图
```

## 构建前准备（二进制与模型不随仓库提交）

源码之外需要补齐以下文件（均已在对应目录放 README 说明）：

| 文件 | 放置位置 | 获取方式 |
|---|---|---|
| `sherpa-onnx-2.0.4.aar` | `app/libs/` | GitHub release `k2-fsa/sherpa-onnx v2.0.4` |
| `model.int8.onnx`（约 78MB） | `app/src/main/assets/sherpa/` | `csukuangfj/sherpa-onnx-paraformer-zh-small-2024-03-09`（`tokens.txt` 已在仓库） |
| `pathguard-qwen2.5-1.5b-q5km.gguf`（约 1.1GB） | `app/src/main/assets/models/` | 由配套仓库 `PathGuard2-ML` 的数据生成 → QLoRA 训练 → 合并 → 转 GGUF → Q5_K_M 量化得到；或复用已训练适配器导出 |
| `third_party/llama.cpp` | 仓库根目录 `third_party/llama.cpp` | `git clone https://github.com/ggml-org/llama.cpp` |
| `libllama_jni.so` | `app/src/main/jniLibs/arm64-v8a/`（及可选 `x86_64/`） | 用 Android NDK + CMake 编译 `native/`（`app/src/main/jniLibs/README.md` 有完整命令） |
| `local.properties` | 仓库根目录 | 指向本机 Android SDK |

默认电脑端地址在 `AppConfig.DEFAULT_SERVER_URL`（占位符 `ws://192.168.1.100:9001`），安装后可点连接胶囊改为队友电脑实际 IP（会持久化）。

## 构建与运行

```bat
:: 1) 编译原生库（NDK r27 + CMake + Ninja），把 .so 拷到 jniLibs
:: 2) 准备模型/语音模型/AAR（见上）
:: 3) 打包
gradlew.bat assembleDebug
:: 或一键（需已连设备；平板序列号作为第一个参数）
run_debug.bat <serial>
```

模型未放进 APK 时也可编译，只是运行时模型加载失败并提示；本地模型首次启动会把 GGUF 从 assets 复制到应用私有目录（之后复用），并预热离线识别。

## 模型与数据（配套仓库 PathGuard2-ML）

- 数据集：教室 8 点模板 2500 条（8 类与队友方案一致：目的地 500 / 位置 300 / 距离步数时间 300 / 暂停取消 200 / 模糊澄清 300 / 障碍 300 / 口语错字 300 / 拒答 300）+ 动态场景泛化训练 500 条；`dataset_classroom/` 内另有 9 类 162 个地点、735 条别称的**地点命名库**（`地点命名库.md` / `poi_pool.json`）与按最终名单重生成脚本 `build_dataset_from_pool.py`。
- 训练：`training/train_classroom_qlora.py`（Transformers + PEFT + bitsandbytes）；RTX 5060 Laptop 8GB 约 80 分钟 / 939 步。
- 评测：`eval/evaluate.py` + `make_report.py`；PC 端演示软件为 PySide6（`app/`），同样支持离线语音（Paraformer + 本地 Qwen + Windows TTS）。

## 已知限制（如实说明）

- 1.5B 小模型是**领域专用语义解析器**：在已定义的意图/地点/泛化场景内稳定；开放闲聊、复杂多意图长句、完全未录入的地点会拒答或需澄清，不会编造路线/距离。
- 回答里的距离、步数、时间、障碍均来自电脑端实时 `nav_state`；未连接电脑时（无演示模式数据）相关查询会提示“导航服务未连接”。
- 换现场地点名单后需按 `PathGuard2-ML` 的流程重新生成数据、重训并替换 GGUF（约 80 分钟），或在 `App` 侧用规则兜底匹配；运行时注入 `{{POIS}}` 能覆盖同名地点，但按真实名单训练最稳。
- 真机平板推理延时与 VAD 阈值需实测校准。

## 相关仓库

- `PathGuard-Android`：主赛道完整安卓端（云端 Omni + 离线兜底）
- `PathGuard2-ML`：数据生成、QLoRA 训练、评测、PC 端软件

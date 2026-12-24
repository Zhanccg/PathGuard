# PathGuard2 安卓版（AI 赛道 · 完整助盲导航客户端 + 本地部署微调大模型）

> 位置：`PathGuard2/`（安卓工程；PC 端训练/评测/桌面版在 `..\PathGuard2-PC`）
> 产物：`pathguard2-debug.apk`（约 1.41GB，模型已打进 APK，装完即用、全程不联网）
> 包名 `com.pathguard2.app`，横屏，支持平板 `arm64-v8a` 与模拟器 `x86_64`；与主赛道 PathGuard 可同时安装。

## 1. 它是什么

以主赛道 PathGuard 的完整客户端为底板（WebSocket 9001 连接队友电脑端，收 `scene_meta` / `nav_state`，发 `cmd` / `phone_imu`，真实避障播报与震动），把**语音理解层替换为平板本地部署的微调大模型**：

```
按住说话 / 三连击音量上键（VAD 自动结束）
   → sherpa-onnx + Paraformer 离线语音识别（本地 CPU，约 0.1 秒）
   → 本地微调 Qwen2.5-1.5B-Instruct（QLoRA 合并 → GGUF Q5_K_M，llama.cpp JNI，CPU 本地推理，KV 前缀缓存）
   → 意图 JSON（navigation / query_location / query_remaining_* / query_obstacle / pause / cancel / reject+澄清）
   → 映射到主赛道动作：匹配当前 scene_meta POI → set_destination 发给电脑端；距离/步数/时间/障碍/位置直接读实时 nav_state 回答；取消走二次确认
   → 系统 TTS 中文播报 + 震动
```

- **已去掉云端百炼**：`AppConfig.AI_BASE_URL` / `AI_API_KEY` 为空，模型权重固定，不依赖外网；
- **场景自动同步**：`scene_meta` 到达后自动替换地图/POI 并缓存到 `scene_cache.json`；系统提示词含 `{{POIS}}` 占位符，运行时自动填入实时 POI 名单；
- **设备控制指令**（打开地图/帮助/静音/演示/重连/退出等）走原规则快路径，不占用模型推理；查询/导航/取消/拒答走本地模型。

## 2. 界面（横屏四页签）

| 页签 | 说明 |
|---|---|
| **导航（默认，盲用主界面）** | 连接胶囊（点击可改电脑 IP）+「● 本地模型」胶囊（就绪绿/加载中灰/失败红）+ 室内/室外；大块「按住说话」；底部「播报/常去/结束」；全语音播报 + 震动 |
| **完整（模型后台数据）** | 给开发者/答辩展示：模型信息（线程/上下文/载入耗时/调用次数）、最近 ASR 文本、原始输出、解析 JSON、执行动作、实时 scene_meta/nav_state、5 个快速测试按钮、文本测试框 |
| **地图（地图 · 导航控制）** | 原主赛道「完整」仪表盘整体并入：顶部「返回 / 打字 / 播报 / 演示 / 本地模型胶囊 / 连接胶囊（点改 IP）」+ 状态/延迟行 + 场地行；左侧地图卡片含「室外地图 / 室内地图」并列切换（与盲用页室内/室外联动）：室内为 self-made MapView（scene_meta 底图+POI、nav_state 路线/位姿/障碍），室外为高德街道地图 + 高德定位（0.5 Hz 上报 `amap_location`，需自行在 `strings.xml` 填 `amap_api_key`）；右侧「剩余/障碍」卡片 + 目的地按钮列表 + 底部「校准 / 定位（IMU 开·关）/ 结束」 |
| **收藏** | 常去地点（点击发送 `set_destination`），本地持久化 |

盲用交互与主赛道一致：三连击音量上键唤醒（相邻松手 ≤0.5s；开口后停顿约 1.1s 自动结束，4s 未开口/12s 上限自动结束）、按住屏幕大区或按住音量下键说话、短按音量上重播、长按音量上结束导航、「使用说明」含预设例句与键盘兜底。

## 3. 模型与实测

- 训练数据（`..\PathGuard2-PC\dataset_classroom`）：教室 8 地点模板 2500 条（8 类，train 2000 / val 250 / test 250）+ 动态场景增强 500 条 + 未见场景测试 150 条；另有 9 类 162 个地点/735 条别称的**地点命名库**与按最终名单重生成脚本 `build_dataset_from_pool.py`。
- 微调：Qwen2.5-1.5B-Instruct + QLoRA 4bit（r=8、α=16、dropout 0.05、lr 2e-4、epoch 3、bs 1×累积 8、max_len 512）；939 步；RTX 5060 Laptop 8GB 约 80 分钟；`eval_loss` 0.00151→0.00065→**0.00039**；适配器 37MB（`training/output/pathguard2-classroom-lora/final`）。
- 导出：合并 LoRA → HF bf16 → GGUF f16 → **Q5_K_M（1,125,056,672 字节）** → `app/src/main/assets/models/pathguard-qwen2.5-1.5b-q5km.gguf`。
- **教室测试集 250 条（llama.cpp 本地复测）**：整体完全匹配 **99.2%（248/250）**；意图 99.2% / JSON 100% / 目的地 100% / 导航全字段 100% / 模糊澄清 100% / 安全拒答 100%；平均耗时 634ms。2 条错误都是“……怎么走”被分成 navigation（目的地正确）。
- **未见场景泛化测试 150 条（展厅）**：完全匹配 89.3%；意图 100% / JSON 100% / 目的地 88.7% / 澄清 38.9% / 拒答 94.4%。说明全新场景下泛称澄清较弱，最终现场 POI 名单到手后按流程重训最稳。
- **真机平板（PA2573，arm64-v8a，4 线程）实测**：模型载入 0.54 秒、APK 更新后模型重拷 1.34 秒（同文件名/同大小也按安装包时间戳自动重拷）；首次提问 10.7 秒（含 364 token 系统提示预填充），同会话第二问 **0.55 秒**、第三问 **1.46 秒**；实测 “带我去靠窗座位区”→`navigation 靠窗座位区`；“还有多远”→`query_remaining_distance`；“去门口”→澄清 `["教室前门","教室后门"]`。内置演示场景已改为与训练一致的教室 8 地点（`DemoScene.java`），未连电脑也能直接演示。
- 模拟器完整联调（x86_64，mock 9001 Hub）：收到 8 POI scene_meta 自动替换；“带我去靠窗座位区”→本地模型→`set_destination`；“还有多远”“前面有障碍吗”→读实时 nav_state 回答；同会话第二问约 1.9 秒（首问预填充在模拟器上很慢）。
- 截图与验证明细见 `报告/`（`安卓_blind主界面_已连接本地模型.png`、`安卓_完整页_模型后台数据.png`、`安卓_室内地图页.png`、`教室测试集250_Q5KM_验证.json`、`动态场景泛化测试150_Q5KM_验证.json`、`05_模型重训_教室场景.md`）与 `地点命名库.md`。

## 4. 目录结构

```
PathGuard2/
├─ app/src/main/java/com/pathguard2/app/
│   ├─ MainActivity.java    四页签、盲用交互、本地模型路由（processNaturalLanguage/routeLocalIntent）、后台页
│   ├─ LocalModel.java      模型文件准备（assets→filesDir）、llama JNI 加载与生成、JSON 提取
│   ├─ LlamaEngine.java     本地推理引擎封装
│   ├─ OfflineStt.java / SttRecorder.java / TtsSpeaker.java  离线识别、录音(VAD)、系统 TTS
│   ├─ WsClient.java / Protocol.java / MapView.java / VoiceHaptic.java / Narrator.java
│   ├─ ImuCollector.java / LocalSim.java / MemoryStore.java / DemoScene.java
│   ├─ VoiceCommandParser.java / AppConfig.java
├─ app/src/main/res/layout/        activity_main + view_blind / view_map / view_backend / view_memory
├─ app/src/main/assets/instruction.txt  系统提示词（含 {{POIS}} 占位符）
├─ native/llama_jni.cpp + CMakeLists.txt  llama.cpp JNI（.tools/llama-src 为本机 llama.cpp 源码）
├─ 报告/                            验证 JSON、重训报告、界面截图、地点命名库
├─ 修改指南.md                      参数、提示词、换地点名单流程、常见问题
└─ README.md
```

## 5. 构建与运行

**本机构建（已配置好 `.tools/llama-src`、`app/libs/sherpa-onnx-2.0.4.aar`、`assets/sherpa/model.int8.onnx`、两个 ABI 的 `libllama_jni.so`）：**
```bat
cd /d PathGuard2/
gradlew.bat assembleDebug
copy /Y app\build\outputs\apk\debug\app-debug.apk pathguard2-debug.apk
```
- 一键编译+安装+启动（平板/模拟器已连接；多设备时第一个参数传序列号）：`run_debug.bat <serial>`
- 默认导航服务地址：`AppConfig.DEFAULT_SERVER_URL = ws://192.168.1.100:9001`（占位符，现场在盲用页点连接胶囊改实际局域网 IP 并持久化）
- 首次启动：后台把 GGUF 从 assets 复制到应用私有目录（约 1.1GB，几秒~十几秒，之后复用），预热离线识别与本地模型；等顶部「● 本地模型」变绿 + 语音“本地模型已就绪”。
- 平板需预留约 **2.5GB** 空间（APK 1.4GB + 内部模型 1.1GB）；安装后建议接充电/保持前台首次启动，等模型准备完成。

**如果改了 `native/llama_jni.cpp` 需要重编原生库**：用 Android NDK r27 + CMake + Ninja，见 `报告/` 或 `GitHub上传` 中 README；`libllama_jni.so` 分别放 `app/src/main/jniLibs/arm64-v8a/` 与 `x86_64/`。

**如果换了地点名单/重训了模型**：按 `修改指南.md` 第 3 节与 `..\PathGuard2-PC\dataset_classroom\README_命名库与换名单流程.md` 操作；新 GGUF 覆盖同名文件即可，`assets/instruction.txt` 保持同一份含 `{{POIS}}` 的模板，重打包。

## 6. 已知限制（如实说明）

- 1.5B 模型是领域专用语义解析器：已定义意图 / 已给地点列表内稳定；开放闲聊、复杂多意图长句、未录入地点会拒答或澄清，不编造路线与距离。
- 距离、步数、时间、障碍全部来自队友电脑端实时 `nav_state`；未连接电脑时相关查询提示“导航服务未连接”（本地演示模式 `LocalSim` 可做界面演示）。
- 全新场景的泛称澄清准确率偏低（见上 38.9%），现场若使用与教室模板差异大的新名单，建议用最终名单重训后再打 APK。
- 平板真机推理速度与麦克风 VAD 阈值需实测；阈值在 `SttRecorder.java` 顶部（`VAD_SPEECH_THRESHOLD`、`VAD_SILENCE_MS` 等）。
- 测试集与训练集同分布，99.2% 不代表开放域泛化。

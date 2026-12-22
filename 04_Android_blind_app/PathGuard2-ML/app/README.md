# PathGuard2 · PC 端演示软件（PySide6 桌面程序）

## 启动

在 `PathGuard2` 目录下双击 `PathGuard2.bat`，或：

```bat
set USE_HUB_KERNELS=NO
set PYTHONPATH=
.venv\Scripts\python.exe app\main.py
```

启动后首次加载本地 4bit 模型约 10~20 秒（顶栏「微调模型」胶囊由“加载中…”变绿后可用）。**全程不联网**。

## 三个页面

1. **智能交互（答辩主场）**
   - **离线语音交互（全本地，不联网）**：按住蓝绿色「🎤 按住说话（离线语音识别）」按钮说话，松开后 → 本机麦克风录音 → sherpa-onnx + Paraformer 中文模型（与安卓端同款离线模型，`models/sherpa-paraformer/`）本地识别成文字 → 自动交给微调模型 → 输出 JSON → 右侧模拟导航状态更新 → 回复用 Windows 自带中文语音（Huihui）朗读（「朗读回复」勾选框可关；再次说话会立即打断上一句朗读）；
   - 左侧：对话记录（语音输入显示“你（语音）：…”）+ 8 个预设例句按钮 + 输入框（打字也可用）；
   - 中间：微调后模型输出的结构化 JSON（美化显示）+ 原始输出 + 推理耗时；勾选「同时显示微调前基座模型的输出」可同屏对比（首次勾选会额外加载基座，约 10~20 秒，占额外显存）；
   - 右侧：模拟导航状态（当前位置/导航状态/目的地/剩余距离/预计步数/预计时间/前方障碍）+ 可选地点表；底部状态行显示语音时长与识别耗时；
   - 模型输出 `need_confirmation=true` 时，右侧出现澄清候选按钮，点选后软件自动发一句“去XX”再走一遍模型；**语音说候选全名（如“三楼卫生间”）或“第一个/第二个”也可直接消歧**（`Navigator.match_pending` → 转成“去XX”再进模型）；
   - 回复逻辑在 `dialog.py`：navigation → 开始模拟导航；query_remaining_* → 读模拟状态回答；query_obstacle / query_location / pause / cancel / reject 各有对应自然语言回复。

2. **模型评测**
   - 读 `eval/results/metrics_compare.json`、`comparison.md`、`metrics_compare.png`、`per_category.png`；
   - 顶部 4 张指标卡（意图识别 / JSON 合规 / 目的地提取 / 澄清命中：微调前 → 微调后 + 变化）；
   - 下方完整对比表 + 两张柱状图 + 明细。

3. **数据与训练**
   - 数据集统计（2500 条 / 8 类 / 8:1:1）、类别分布图 `dataset/category_dist.png`；
   - 数据样例表（「换一批」随机刷新）；
   - QLoRA 配置摘要、训练日志摘要与损失曲线 `training/logs/loss_curve.png`。

## 文件

| 文件 | 作用 |
|---|---|
| `main.py` | 主窗口 + 三个页签 + 后台加载/推理线程 |
| `engine.py` | 本地推理引擎：`LLMEngine(adapter=None/路径)`，4bit 加载 Qwen2.5-1.5B-Instruct，可叠加 LoRA；`USE_HUB_KERNELS=NO` 已内置 |
| `voice.py` | 离线语音链路：`MicRecorder`（sounddevice 16k 麦克风，按住说话，最长 15s）、`OfflineAsr`（sherpa-onnx + Paraformer 识别，约 0.1s/句）、`OfflineTts`（调 `tts.ps1` 用 Windows SAPI 中文语音朗读，可立即打断） |
| `tts.ps1` | Windows System.Speech 中文朗读脚本（自动选 zh 语音，如 Huihui；文本 base64 传入避免编码问题） |
| `dialog.py` | 模拟导航状态（`Navigator`）与 JSON → 动作/自然语言回复 |
| `make_plots.py` | 生成 `dataset/category_dist.png` 与 `training/logs/loss_curve.png` |

> 显存提示：单加载微调模型 4bit 约占 1.5GB 显存；同时勾选对比会再加载一份基座（合计约 3GB+），8GB 显存足够。若同时开着训练/其他占显存程序，建议先关闭对比开关。

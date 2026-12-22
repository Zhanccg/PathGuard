# ONNX Runtime Qt 联调示例包（`onnx_demo_bundle`）

> ⚠️ **数据来源声明**：本目录下的 `gait_model.onnx` 与 `model_meta.json` 导出自 `SYNTHETIC_SANITY_ONLY` 仿真冒烟权重，**仅用于供成员 3（Qt 大屏中转端）提前打通 ONNX Runtime C++ 推理与 `ILocalizationEngine::updateWithGait()` 接口联调，严禁作为真实比赛实测成绩**。  
> 真实 4 名队员 JY61P 数据训练完成后，执行 `scripts/export_onnx.py` 生成新版 `gait_model.onnx` 与 `model_meta.json` 直接覆盖本目录即可零代码切换。

## 包含文件

- `gait_model.onnx`（~846 KB，opset 14，支持动态 Batch，`onnx.checker` 已通过，对比 PyTorch `B=1` 最大偏差 `1.43e-6`，单线程 CPU P95 `0.304 ms`）
- `model_meta.json`（包含 `channel_mean`、`channel_std`、采样率 `50Hz`、窗口 `50`、步长 `5`、断流阈值 `200ms` 与动作标签顺序）
- `onnx_verification_report.md`（完整数值精度、CPU 延迟对比及 C++ 接入契约）

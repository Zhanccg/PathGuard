# 模型文件（不随仓库提交）

1) 基座模型 **Qwen2.5-1.5B-Instruct**（约 2.9GB），放到 `models/Qwen2.5-1.5B-Instruct/`：
   ```bash
   # 国内可用 hf-mirror
   huggingface-cli download Qwen/Qwen2.5-1.5B-Instruct --local-dir models/Qwen2.5-1.5B-Instruct --endpoint https://hf-mirror.com
   ```
2) 离线语音识别模型（与安卓端同款 Paraformer-zh-small，约 78MB），放到 `models/sherpa-paraformer/`：
   - `model.int8.onnx`: https://hf-mirror.com/csukuangfj/sherpa-onnx-paraformer-zh-small-2024-03-09/resolve/main/model.int8.onnx
   - `tokens.txt`: 同仓库 `tokens.txt`
3) 训练好的 LoRA 适配器（约 37MB）在 `training/output/pathguard-qwen-lora/final/` 与 `training/output/pathguard2-classroom-lora/final/`，
   体积不大，可自行从训练产出；如未训练，按 `training/README.md` 先跑数据与训练。

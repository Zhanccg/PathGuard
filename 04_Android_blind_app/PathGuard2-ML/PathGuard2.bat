@echo off
set "USE_HUB_KERNELS=NO"
set "PYTHONPATH="
cd /d "%~dp0"
if not exist ".venv\Scripts\python.exe" (
  echo [ERROR] .venv not found. Please install dependencies first.
  pause
  exit /b 1
)
if not exist "training\output\pathguard-qwen-lora\final\adapter_config.json" (
  echo [WARN] LoRA adapter not found. The app will start with base model only.
  pause
)
echo Starting PathGuard2 ...
".venv\Scripts\python.exe" "app\main.py"
if errorlevel 1 pause

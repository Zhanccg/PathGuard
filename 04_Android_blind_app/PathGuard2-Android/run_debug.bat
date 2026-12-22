@echo off
setlocal
set "JAVA_HOME=C:/Android/jbr"
set "ADB=C:/Android_SDK/platform-tools/adb.exe"
cd /d "%~dp0"
set "SERIAL=%~1"
echo [1/3] Building PathGuard2 debug APK ...
call gradlew.bat assembleDebug --console=plain
if errorlevel 1 (
  echo Build FAILED. See messages above.
  pause
  exit /b 1
)
copy /Y "app\build\outputs\apk\debug\app-debug.apk" "pathguard2-debug.apk" >nul
echo [2/3] Installing to tablet/emulator ...
if "%SERIAL%"=="" (
  "%ADB%" install -r "pathguard2-debug.apk"
) else (
  "%ADB%" -s %SERIAL% install -r "pathguard2-debug.apk"
)
if errorlevel 1 (
  echo Install FAILED. Check: adb devices, and if multiple devices pass serial as first argument.
  pause
  exit /b 1
)
echo [3/3] Launching PathGuard2 ...
if "%SERIAL%"=="" (
  "%ADB%" shell am force-stop com.pathguard2.app
  "%ADB%" shell am start -n com.pathguard2.app/.MainActivity
) else (
  "%ADB%" -s %SERIAL% shell am force-stop com.pathguard2.app
  "%ADB%" -s %SERIAL% shell am start -n com.pathguard2.app/.MainActivity
)
echo Done.
pause

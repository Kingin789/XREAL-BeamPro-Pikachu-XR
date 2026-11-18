@echo off
chcp 65001 >nul
"%LOCALAPPDATA%\Android\Sdk\platform-tools\adb.exe" shell am start -n com.xreal.pikachuxr/.MainActivity
pause

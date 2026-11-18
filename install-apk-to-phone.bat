@echo off
chcp 65001 >nul
powershell -ExecutionPolicy Bypass -File "%~dp0build_apk.ps1" -Install
pause

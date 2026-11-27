@echo off
cd /d "%~dp0"
if not exist "%~dp0SavedProfile" mkdir "%~dp0SavedProfile"
start "" "%~dp0Addiction_Demo.exe" -dx12 -UserDir="%~dp0SavedProfile"

@echo off
set PATH=C:\Programs\w64devkit\bin;%PATH%
cd /d "%~dp0"
g++.exe -std=c++17 -O3 -Os -s -ffunction-sections -fdata-sections -Wl,--gc-sections ^
  -fno-exceptions -fno-rtti -mwindows -municode -Wall -Wextra ^
  main.cpp -o AudioSwitch.exe -lole32 -loleaut32 -lshell32 -ldwmapi -lgdi32 -user32
if errorlevel 1 exit /b 1
echo Built: %~dp0AudioSwitch.exe

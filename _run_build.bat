@echo off
setlocal
cd /d "%~dp0"
if not defined IDF_PATH (
  echo Run this script from the ESP-IDF 5.5.4 command prompt.
  exit /b 1
)
idf.py build

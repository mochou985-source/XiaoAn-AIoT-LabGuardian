@echo off
setlocal
set "BASE=E:\Data\LabGuardianGateway"
set "VENV=%BASE%\gateway\venv"
set "LABGUARDIAN_DATA_DIR=%BASE%\data"
set "LABGUARDIAN_KNOWLEDGE_DIR=%BASE%\knowledge"
set "LABGUARDIAN_REPORT_DIR=%BASE%\reports"
set "OLLAMA_MODEL=qwen3:4b"
set "OLLAMA_URL=http://127.0.0.1:11434"

echo.
echo === LabGuardian LAN Gateway ===
echo Web/API: http://127.0.0.1:8000/health
echo Local Qwen endpoint: %OLLAMA_URL%
echo.
if not exist "%VENV%\Scripts\python.exe" (
  echo [ERROR] Run setup_gateway.cmd first.
  pause
  exit /b 1
)
pushd "%~dp0"
"%VENV%\Scripts\python.exe" -m uvicorn app:app --host 0.0.0.0 --port 8000
popd
pause

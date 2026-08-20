@echo off
setlocal
set "BASE=E:\Data\LabGuardianGateway"
set "VENV=%BASE%\gateway\venv"
set "LABGUARDIAN_DATA_DIR=%BASE%\data"
set "LABGUARDIAN_KNOWLEDGE_DIR=%BASE%\knowledge"
set "LABGUARDIAN_REPORT_DIR=%BASE%\reports"
set "OLLAMA_MODEL=qwen3:4b"
set "OLLAMA_URL=http://127.0.0.1:11434"
set "LOG=%BASE%\logs\gateway.log"

if not exist "%VENV%\Scripts\python.exe" exit /b 1
pushd "%~dp0"
:restart
echo [%date% %time%] starting LAN gateway>>"%LOG%"
"%VENV%\Scripts\python.exe" -m uvicorn app:app --host 0.0.0.0 --port 8000 >>"%LOG%" 2>&1
echo [%date% %time%] gateway exited; retrying in 5 seconds>>"%LOG%"
timeout /t 5 /nobreak >nul
goto restart

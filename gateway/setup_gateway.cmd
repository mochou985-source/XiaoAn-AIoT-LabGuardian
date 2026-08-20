@echo off
setlocal
set "BASE=E:\Data\LabGuardianGateway"
set "PYTHON=C:\Users\1\miniconda3\python.exe"
set "VENV=%BASE%\gateway\venv"
set "PIP_CACHE_DIR=%BASE%\pip-cache"

echo.
echo === LabGuardian LAN Gateway: setup ===
if not exist "%PYTHON%" (
  echo [ERROR] Python was not found: %PYTHON%
  echo Edit PYTHON in this file, then run it again.
  pause
  exit /b 1
)

for %%D in ("%BASE%\data" "%BASE%\knowledge" "%BASE%\reports" "%BASE%\logs" "%PIP_CACHE_DIR%") do if not exist %%~D md %%~D

if not exist "%VENV%\Scripts\python.exe" (
  echo Creating the virtual environment on E drive...
  "%PYTHON%" -m venv "%VENV%"
  if errorlevel 1 goto :failed
)

echo Installing gateway dependencies. Pip cache stays on E drive...
"%VENV%\Scripts\python.exe" -m pip install --upgrade pip --retries 8 --timeout 90 --no-cache-dir
if errorlevel 1 goto :failed
"%VENV%\Scripts\python.exe" -m pip install --prefer-binary --retries 8 --timeout 90 --no-cache-dir -r "%~dp0requirements.txt"
if errorlevel 1 goto :failed

echo.
echo Setup complete. Run run_gateway.cmd next.
pause
exit /b 0

:failed
echo.
echo [ERROR] Setup did not finish. Keep this window open and send me the error.
pause
exit /b 1

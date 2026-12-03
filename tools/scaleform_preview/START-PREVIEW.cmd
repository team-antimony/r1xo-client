@echo off
setlocal
set "SCRIPT_DIR=%~dp0"
set "PORT=8765"
if not "%~1"=="" set "PORT=%~1"

echo Starting CoDOL Scaleform UI Preview Workbench on http://127.0.0.1:%PORT%
start "" "http://127.0.0.1:%PORT%"
python "%SCRIPT_DIR%preview_server.py" --port %PORT%
endlocal

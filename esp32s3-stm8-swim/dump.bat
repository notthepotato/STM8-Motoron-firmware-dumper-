@echo off
REM Save the STM8's memory to files. Double-click this file; it asks which chip it is.
setlocal
cd /d "%~dp0"
set "PY=python"
if exist "%USERPROFILE%\.platformio\penv\Scripts\python.exe" set "PY=%USERPROFILE%\.platformio\penv\Scripts\python.exe"
"%PY%" dump.py %*
echo.
pause
exit /b

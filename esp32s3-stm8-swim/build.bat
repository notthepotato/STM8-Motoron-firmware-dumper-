@echo off
REM Build the firmware (no upload). Double-click this file.
setlocal
cd /d "%~dp0"
call :find_pio
echo Using: %PIO%
%PIO% run
echo.
pause
exit /b %ERRORLEVEL%

:find_pio
where pio >nul 2>&1 && (set "PIO=pio" & exit /b)
if exist "%USERPROFILE%\.platformio\penv\Scripts\platformio.exe" (
  set "PIO=%USERPROFILE%\.platformio\penv\Scripts\platformio.exe" & exit /b
)
set "PIO=python -m platformio"
exit /b

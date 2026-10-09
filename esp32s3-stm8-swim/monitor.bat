@echo off
REM Open the serial monitor. Once it's connected, press  ?  then Enter to run
REM the SWIM self-test. Close with Ctrl+C.
setlocal
cd /d "%~dp0"
call :find_pio
echo Using: %PIO%
%PIO% device monitor
pause
exit /b %ERRORLEVEL%

:find_pio
where pio >nul 2>&1 && (set "PIO=pio" & exit /b)
if exist "%USERPROFILE%\.platformio\penv\Scripts\platformio.exe" (
  set "PIO=%USERPROFILE%\.platformio\penv\Scripts\platformio.exe" & exit /b
)
set "PIO=python -m platformio"
exit /b

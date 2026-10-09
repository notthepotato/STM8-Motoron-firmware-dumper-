@echo off
REM Build AND flash the Cardputer over USB. Double-click this file.
REM If it can't find the board: hold the Cardputer's G0 button while plugging
REM in USB, release, then run this again.
setlocal
cd /d "%~dp0"
call :find_pio
echo Using: %PIO%
%PIO% run -t upload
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

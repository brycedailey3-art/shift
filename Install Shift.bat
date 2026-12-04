@echo off
REM Install Shift.bat — installs "Shift v2.vst3" into the system VST3 folder.
REM Run from the unzipped shift-v2.zip folder. Requests admin if needed.

set "DEST=C:\Program Files\Common Files\VST3"
set "SRC=%~dp0Shift v2.vst3"

REM --- Ask for admin if we do not have it ---
net session >nul 2>&1
if %errorlevel% neq 0 (
    echo Requesting admin rights...
    powershell -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)

if not exist "%SRC%" (
    echo ERROR: "Shift v2.vst3" was not found next to this file.
    echo Unzip shift-v2.zip first, then run this file from that folder.
    pause
    exit /b 1
)

REM --- Warn if Studio One is running (it may hold the old file) ---
tasklist /FI "IMAGENAME eq Studio One.exe" 2>nul | find /I "Studio One.exe" >nul
if %errorlevel% equ 0 (
    echo WARNING: Studio One is running.
    echo Close Studio One before you install, or the old Shift file
    echo may stay locked and the install will fail.
    echo.
    pause
)

REM --- Remove any old Shift version ---
for /d %%D in ("%DEST%\Shift v*.vst3") do (
    echo Removing old %%~nxD ...
    rmdir /s /q "%%D"
)

REM --- Copy the new version ---
echo Installing "Shift v2.vst3" to %DEST% ...
xcopy /E /I /Y "%SRC%" "%DEST%\Shift v2.vst3" >nul
if %errorlevel% neq 0 (
    echo ERROR: copy failed. Studio One may still hold the old file.
    echo Close Studio One and run this file again.
    pause
    exit /b 1
)

echo.
echo Done. Open Studio One and rescan plugins.
pause

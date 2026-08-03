@echo off
REM Vigilante single-wake, invoked by the "Phyriager_Vigilante" Windows Scheduled Task
REM every 15 min (unattended -- does not depend on a manually-babysat terminal running
REM run_vigilante.bat's loop). Each firing is one Sonnet -p call that exits.
REM
REM Paths derive from this script's own location (%~dp0 = <repo>\scripts\), so the repo can
REM live anywhere and nothing here is tied to a drive letter.
setlocal
for %%I in ("%~dp0..") do set "REPO=%%~fI"
cd /d "%REPO%"
if not exist "%REPO%\logs" mkdir "%REPO%\logs"
claude -p "Follow %REPO%\supervisor\VIGILANTE_PROMPT.md exactly." --model sonnet >> "%REPO%\logs\vigilante.log" 2>&1
REM Made with my soul - Swately <3

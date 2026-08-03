@echo off
REM Vigilante loop - wakes a Sonnet session every 15 min to watch Phyriager.
REM Permissions: the SCOPED allowlist in .claude\settings.json (no blanket bypass).
REM Run in its own terminal; Ctrl+C stops the resident watcher.
REM
REM Paths derive from this script's own location (%~dp0 = <repo>\scripts\), so the repo can
REM live anywhere and nothing here is tied to a drive letter.
setlocal
for %%I in ("%~dp0..") do set "REPO=%%~fI"
cd /d "%REPO%"
if not exist "%REPO%\logs" mkdir "%REPO%\logs"
:loop
echo [vigilante] wake %date% %time%
claude -p "Follow %REPO%\supervisor\VIGILANTE_PROMPT.md exactly." --model sonnet >> "%REPO%\logs\vigilante.log" 2>&1
timeout /t 900 /nobreak >nul
goto loop
REM Made with my soul - Swately <3

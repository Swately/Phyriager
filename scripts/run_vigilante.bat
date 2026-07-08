@echo off
REM Vigilante loop - wakes a plan-billed Sonnet session every 15 min to watch Phyriager.
REM Permissions: the SCOPED allowlist in G:\Phyriager\.claude\settings.json (no blanket bypass).
REM Run in its own terminal; Ctrl+C stops the resident watcher.
cd /d G:\Phyriager
:loop
echo [vigilante] wake %date% %time%
claude -p "Follow G:\Phyriager\supervisor\VIGILANTE_PROMPT.md exactly." --model sonnet >> G:\Phyriager\logs\vigilante.log 2>&1
timeout /t 900 /nobreak >nul
goto loop
REM Made with my soul - Swately <3

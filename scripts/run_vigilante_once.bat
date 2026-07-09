@echo off
REM Vigilante single-wake, invoked by the "Phyriager_Vigilante" Windows Scheduled Task
REM every 15 min (unattended -- does not depend on a manually-babysat terminal running
REM run_vigilante.bat's loop). Each firing is one plan-billed Sonnet -p call that exits.
cd /d G:\Phyriager
claude -p "Follow G:\Phyriager\supervisor\VIGILANTE_PROMPT.md exactly." --model sonnet >> G:\Phyriager\logs\vigilante.log 2>&1
REM Made with my soul - Swately <3

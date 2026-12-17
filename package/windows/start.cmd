@echo off
rem Starts WonderWall with the profile, catalog and pictures in this folder.
rem The catalog is settings.json (Chrome). Without Chrome, settings-edge.json
rem (the same apps in Edge) is used instead.
set "WW_SETTINGS=%~dp0settings.json"
reg query "HKCU\Software\Microsoft\Windows\CurrentVersion\App Paths\chrome.exe" >nul 2>&1 && goto start
reg query "HKLM\Software\Microsoft\Windows\CurrentVersion\App Paths\chrome.exe" >nul 2>&1 && goto start
if exist "%~dp0settings-edge.json" (
    echo Chrome is not installed: using Edge ^(settings-edge.json^).
    set "WW_SETTINGS=%~dp0settings-edge.json"
)
:start
"%~dp0wonderwall.exe" --profile "%~dp0profile.json" --settings "%WW_SETTINGS%" --log "%~dp0wonderwall.log" %*

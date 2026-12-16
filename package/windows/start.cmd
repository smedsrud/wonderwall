@echo off
rem Starts WonderWall with the profile, catalog and pictures in this folder.
"%~dp0wonderwall.exe" --profile "%~dp0profile.json" --log "%~dp0wonderwall.log" %*

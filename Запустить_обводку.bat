@echo off
chcp 65001 >nul
start "" "%~dp0build\kletka_esp.exe" --outline-only

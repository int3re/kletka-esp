@echo off
chcp 65001 >nul
rem Внутренний режим: оверлей внутри самой игры (хук Present). END — выгрузить.
start "" "%~dp0build\kletka_inject.exe"

@echo off
chcp 65001 >nul
rem Сборка KLETKA ESP (C++): MSVC + CMake + Ninja, Release (LTO)
setlocal
if not exist "%~dp0third_party\imgui\imgui.h" (
  echo Нет подмодулей ImGui/FreeType. Выполни: git submodule update --init
  exit /b 1
)
rem Visual Studio: сначала через vswhere, иначе — путь ниже (поправь под себя)
set "VCVARS="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
  for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat"
)
if not defined VCVARS set "VCVARS=D:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
  echo Не найдена Visual Studio с инструментами C++. Поставь нагрузку «Разработка классических приложений на C++»
  echo или поправь путь к vcvars64.bat в build.bat
  exit /b 1
)
call "%VCVARS%" >nul
cmake -S "%~dp0." -B "%~dp0build" -G Ninja -DCMAKE_BUILD_TYPE=Release || exit /b 1
cmake --build "%~dp0build" || exit /b 1
echo.
echo Готово: %~dp0build

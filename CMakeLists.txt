cmake_minimum_required(VERSION 3.25)
project(kletka_esp LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# frida-core.lib собран со статическим CRT (/MT) — всё остальное тоже /MT
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(TP ${CMAKE_SOURCE_DIR}/third_party)

# ---- FreeType: минимальная сборка (без zlib/png/harfbuzz/brotli) ----
set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
add_subdirectory(${TP}/freetype ${CMAKE_BINARY_DIR}/freetype EXCLUDE_FROM_ALL)

# ---- Dear ImGui (рендер D3D11 + FreeType) ----
add_library(imgui STATIC
  ${TP}/imgui/imgui.cpp
  ${TP}/imgui/imgui_draw.cpp
  ${TP}/imgui/imgui_tables.cpp
  ${TP}/imgui/imgui_widgets.cpp
  ${TP}/imgui/backends/imgui_impl_dx11.cpp
  ${TP}/imgui/backends/imgui_impl_dx12.cpp
  ${TP}/imgui/backends/imgui_impl_win32.cpp
  ${TP}/imgui/misc/freetype/imgui_freetype.cpp)
target_include_directories(imgui PUBLIC ${TP}/imgui ${TP}/imgui/backends ${TP}/imgui/misc/freetype)
target_compile_definitions(imgui PUBLIC IMGUI_ENABLE_FREETYPE IMGUI_DISABLE_DEMO_WINDOWS IMGUI_DISABLE_DEBUG_TOOLS)
target_link_libraries(imgui PUBLIC freetype)

# ---- MinHook: перехват функций игры (для внутреннего режима) ----
add_library(minhook STATIC
  ${TP}/minhook/src/buffer.c ${TP}/minhook/src/hook.c ${TP}/minhook/src/trampoline.c
  ${TP}/minhook/src/hde/hde64.c)
target_include_directories(minhook PUBLIC ${TP}/minhook/include)

# ---- оверлей (внешний режим): нужен frida-core devkit в third_party/frida ----
# Без него собирается всё остальное: DLL внутреннего режима, загрузчик, инструменты, тестовое окно.
if(EXISTS ${TP}/frida/frida-core.lib AND EXISTS ${TP}/frida/frida-core.h)
add_executable(kletka_esp WIN32
  src/main.cpp src/common.cpp src/memory.cpp src/classify.cpp src/settings.cpp
  src/ue.cpp src/scanner.cpp src/outline.cpp src/ui.cpp src/ui_menu.cpp src/gfx.cpp src/trainer.cpp src/wear_stub.cpp)
target_include_directories(kletka_esp PRIVATE src ${TP} ${TP}/frida)
target_compile_definitions(kletka_esp PRIVATE UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(kletka_esp PRIVATE /utf-8 /permissive- /Zc:__cplusplus /W3 /wd4244 /wd4267)
target_compile_options(imgui PRIVATE /utf-8)
target_link_libraries(kletka_esp PRIVATE imgui
  ${TP}/frida/frida-core.lib
  d3d11 dxgi dcomp windowscodecs ole32 dwmapi user32 shell32 setupapi psapi)
target_link_options(kletka_esp PRIVATE /MANIFEST:NO)

if(CMAKE_BUILD_TYPE STREQUAL "Release")
  set_property(TARGET kletka_esp imgui PROPERTY INTERPROCEDURAL_OPTIMIZATION ON)
  target_compile_options(kletka_esp PRIVATE /O2 /Oi /Gy)
  target_link_options(kletka_esp PRIVATE /OPT:REF /OPT:ICF)
endif()
else()
  message(WARNING "frida-core devkit не найден в third_party/frida — внешний оверлей kletka_esp.exe "
                  "не собирается. DLL, загрузчик, инструменты и тестовое окно собираются. См. docs/install.md")
endif()

# ---- инструменты: HP (авто) и поиск значения (без Frida) ----
add_executable(kletka_tools WIN32
  src/tools_main.cpp src/hpauto.cpp src/valscan.cpp src/gfx.cpp src/common.cpp src/memory.cpp src/classify.cpp src/ue.cpp)
target_include_directories(kletka_tools PRIVATE src ${TP})
target_compile_definitions(kletka_tools PRIVATE UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(kletka_tools PRIVATE /utf-8 /permissive- /Zc:__cplusplus /W3 /wd4244 /wd4267)
target_link_libraries(kletka_tools PRIVATE imgui d3d11 dxgi dcomp windowscodecs ole32 dwmapi imm32 user32 shell32 psapi)
target_link_options(kletka_tools PRIVATE /MANIFEST:NO)
if(CMAKE_BUILD_TYPE STREQUAL "Release")
  set_property(TARGET kletka_tools PROPERTY INTERPROCEDURAL_OPTIMIZATION ON)
  target_compile_options(kletka_tools PRIVATE /O2 /Oi /Gy)
  target_link_options(kletka_tools PRIVATE /OPT:REF /OPT:ICF)
endif()

# ---- ВНУТРЕННИЙ РЕЖИМ: DLL внутри процесса игры ----
add_library(kletka_esp_dll SHARED
  src/internal/dll_main.cpp src/internal/dx_hook.cpp src/internal/render.cpp src/internal/outline_native.cpp
  src/internal/wear_native.cpp
  src/common.cpp src/memory.cpp src/classify.cpp src/settings.cpp src/ue.cpp src/scanner.cpp src/ui.cpp
  src/ui_menu.cpp src/trainer.cpp)
set_target_properties(kletka_esp_dll PROPERTIES OUTPUT_NAME kletka_esp)
target_include_directories(kletka_esp_dll PRIVATE src src/internal ${TP})
target_compile_definitions(kletka_esp_dll PRIVATE UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(kletka_esp_dll PRIVATE /utf-8 /permissive- /Zc:__cplusplus /W3 /wd4244 /wd4267)
target_link_libraries(kletka_esp_dll PRIVATE imgui minhook
  d3d11 d3d12 dxgi user32 psapi shell32)

# ---- загрузчик DLL в игру ----
add_executable(kletka_inject src/inject_main.cpp src/common.cpp)
target_include_directories(kletka_inject PRIVATE src)
target_compile_definitions(kletka_inject PRIVATE UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(kletka_inject PRIVATE /utf-8 /permissive- /Zc:__cplusplus /W3)
target_link_libraries(kletka_inject PRIVATE user32 shell32)

# ---- тестовое окно D3D12/D3D11 (проверка DLL без игры) ----
add_executable(kletka_testhost WIN32 src/testhost_main.cpp src/gfx.cpp src/common.cpp)
target_include_directories(kletka_testhost PRIVATE src)
target_compile_definitions(kletka_testhost PRIVATE UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(kletka_testhost PRIVATE /utf-8 /permissive- /Zc:__cplusplus /W3 /wd4244 /wd4267)
target_link_libraries(kletka_testhost PRIVATE d3d11 d3d12 dxgi dcomp windowscodecs ole32 user32 shell32)

if(CMAKE_BUILD_TYPE STREQUAL "Release")
  set_property(TARGET kletka_esp_dll PROPERTY INTERPROCEDURAL_OPTIMIZATION ON)
  target_compile_options(kletka_esp_dll PRIVATE /O2 /Oi /Gy)
endif()

# шрифты дизайна (и их лицензия) — рядом с exe и DLL; нужны любому режиму
add_custom_target(fonts ALL
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/fonts ${CMAKE_BINARY_DIR}/fonts)

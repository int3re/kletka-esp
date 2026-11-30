# Установка и сборка

[← к документации](README.md)

## Что нужно

| | |
|---|---|
| Система | Windows 10 или 11, x64 |
| Игра | [KLETKA](https://store.steampowered.com/app/1699480/KLETKA/) из Steam (процесс `KLETKA-Win64-Shipping.exe`) |
| Компилятор | Visual Studio с рабочей нагрузкой «Разработка классических приложений на C++». Проект собирается в Visual Studio 2026; 2022 с последними обновлениями тоже должна подойти. CMake и Ninja идут в составе Visual Studio |
| Git | Чтобы забрать репозиторий вместе с подмодулями |
| Frida (по желанию) | `frida-core` devkit 17.5.2 — только для внешнего оверлея |

## Шаг 1. Забрать код

```bash
git clone --recursive https://github.com/int3re/kletka-esp.git
```

Dear ImGui и FreeType подключены подмодулями на точных версиях (ImGui v1.93.0, FreeType 2.14.3).
Если клонировал без `--recursive`, дотяни их:

```bash
git submodule update --init
```

MinHook и nlohmann/json лежат в `third_party/` прямо в репозитории.

## Шаг 2. Frida (для внешнего оверлея)

Внешний оверлей `kletka_esp.exe` делает обводку через Frida. Библиотека весит около 300 МБ и в GitHub
не помещается, поэтому её нужно скачать отдельно:

1. Скачай [frida-core-devkit-17.5.2-windows-x86_64.tar.xz](https://github.com/frida/frida/releases/download/17.5.2/frida-core-devkit-17.5.2-windows-x86_64.tar.xz)
   со [страницы релиза Frida 17.5.2](https://github.com/frida/frida/releases/tag/17.5.2).
2. Распакуй в `third_party/frida/` так, чтобы там лежали `frida-core.h` и `frida-core.lib`.

Если Frida нет, CMake предупредит и соберёт всё остальное: DLL для внутреннего режима, загрузчик,
инструменты и тестовое окно. Внутреннему режиму Frida не нужна — там обводка делается своим хуком.

## Шаг 3. Собрать

```bash
build.bat
```

Скрипт сам находит Visual Studio через `vswhere`, настраивает окружение компилятора и собирает Release
с LTO и статическим CRT (`/MT`). Первая сборка занимает несколько минут: FreeType и ImGui собираются
из исходников.

Вручную то же самое — из «Developer Command Prompt for VS»:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

## Что получится в `build/`

| Файл | Что это |
|---|---|
| `kletka_esp.exe` | Внешний оверлей: прозрачное окно поверх игры. Он же — демо-рендер и режимы разведки ([проверки](testing.md)) |
| `kletka_esp.dll` | Внутренний режим: оверлей внутри процесса игры |
| `kletka_inject.exe` | Загрузчик DLL в игру (обычный `LoadLibrary`) |
| `kletka_tools.exe` | Инструменты: здоровье своего персонажа и поиск значений в памяти |
| `kletka_testhost.exe` | Тестовое окно D3D12/D3D11 — проверить DLL без игры |
| `fonts/` | Шрифты интерфейса (Inter, JetBrains Mono, Fira Sans) и их лицензия |

Настройки, журналы и профили создаются рядом с программами при первом запуске —
см. [файлы](usage.md#файлы).

## Права

Чтению памяти игры обычно хватает прав обычного пользователя. Если оверлей или инструменты пишут
«нет доступа», запусти их от имени администратора.

## Обновление

```bash
git pull
git submodule update --init
build.bat
```

> [!NOTE]
> Если DLL сейчас загружена в игру, Windows не даст её перезаписать (ошибка компоновщика
> `LNK1104`). Нажми **END** в окне игры — DLL выгрузится — и собери снова.

# Сторонние компоненты и лицензии

Проект использует следующие компоненты. Каждый распространяется по своей лицензии; полные тексты
лежат рядом с компонентом.

| Компонент | Версия | Лицензия | Где |
|---|---|---|---|
| [Dear ImGui](https://github.com/ocornut/imgui) — © Omar Cornut | 1.93.0 | MIT | `third_party/imgui` (подмодуль), `LICENSE.txt` |
| [FreeType](https://freetype.org/) — © The FreeType Project | 2.14.3 | FreeType License (FTL); проект использует FreeType на условиях FTL | `third_party/freetype` (подмодуль), `LICENSE.TXT`, `docs/FTL.TXT` |
| [MinHook](https://github.com/TsudaKageyu/minhook) — © Tsuda Kageyu; Hacker Disassembler Engine — © Vyacheslav Patkov | 1.3.4 | BSD 2-Clause | `third_party/minhook/LICENSE.txt` |
| [nlohmann/json](https://github.com/nlohmann/json) — © Niels Lohmann | 3.12.0 | MIT | `third_party/nlohmann/json.hpp` (лицензия в заголовке файла) |
| [frida-core](https://github.com/frida/frida) — © Ole André Vadla Ravnås и участники Frida | 17.5.2 | wxWindows Library Licence 3.1 | Не входит в репозиторий; скачивается отдельно в `third_party/frida` ([установка](docs/install.md#шаг-2-frida-для-внешнего-оверлея)) и статически линкуется только в `kletka_esp.exe` |
| [Inter](https://github.com/rsms/inter) — © The Inter Project Authors | 4.001 | SIL Open Font License 1.1 | `fonts/Inter-*.ttf`, `fonts/OFL.txt` |
| [JetBrains Mono](https://github.com/JetBrains/JetBrainsMono) — © The JetBrains Mono Project Authors | 2.305 | SIL Open Font License 1.1 | `fonts/JetBrainsMono-*.ttf`, `fonts/OFL.txt` |
| [Fira Sans Condensed](https://github.com/mozilla/Fira) — © The Mozilla Foundation, Telefonica S.A. | 4.203 | SIL Open Font License 1.1 | `fonts/FiraSansCondensed-*.ttf`, `fonts/OFL.txt` |

Portions of this software are copyright © 2026 The FreeType Project (https://freetype.org).
All rights reserved.

KLETKA, Unreal Engine, Lyra и Steam — товарные знаки их владельцев. Проект с ними не связан
и ими не одобрен.

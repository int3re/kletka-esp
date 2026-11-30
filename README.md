<p align="center">
  <a href="https://int3re.github.io/kletka-esp/">
    <img src="docs/media/banner.png" width="100%" alt="KLETKA ESP — оверлей, тренер и инструменты для кооп-хоррора KLETKA">
  </a>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/C%2B%2B-20-7b8cff?style=for-the-badge&logo=cplusplus&logoColor=white&labelColor=13151b" alt="C++20">
  <img src="https://img.shields.io/badge/Unreal_Engine-5.7-7b8cff?style=for-the-badge&logo=unrealengine&logoColor=white&labelColor=13151b" alt="Unreal Engine 5.7">
  <img src="https://img.shields.io/badge/Dear_ImGui-1.93-7b8cff?style=for-the-badge&labelColor=13151b" alt="Dear ImGui 1.93">
  <img src="https://img.shields.io/badge/DirectX-12_%7C_11-7b8cff?style=for-the-badge&labelColor=13151b" alt="DirectX 12 | 11">
  <img src="https://img.shields.io/badge/Windows-x64-7b8cff?style=for-the-badge&labelColor=13151b" alt="Windows x64">
  <img src="https://img.shields.io/badge/режим-только_свой_PvE-36e3a8?style=for-the-badge&labelColor=13151b" alt="Только свой PvE">
  <a href="LICENSE"><img src="https://img.shields.io/badge/лицензия-MIT-7b8cff?style=for-the-badge&labelColor=13151b" alt="Лицензия MIT"></a>
</p>

<p align="center">
  <a href="https://int3re.github.io/kletka-esp/"><b>🌐 Сайт</b></a>
  &nbsp;·&nbsp;
  <a href="docs/README.md"><b>📚 Документация</b></a>
  &nbsp;·&nbsp;
  <a href="#быстрый-старт"><b>🚀 Быстрый старт</b></a>
  &nbsp;·&nbsp;
  <a href="docs/features.md"><b>🧩 Все функции</b></a>
  &nbsp;·&nbsp;
  <a href="CREDITS.md"><b>💜 Благодарности</b></a>
</p>

<br>

KLETKA — кооп-хоррор для компании до шести человек: живой голодный лифт везёт вас вниз,
а на каждом этаже бесконечного здания ждут ловушки, надзиратели и лут. **KLETKA ESP** подписывает
всё, что важно на этаже, показывает врагов и ловушки сквозь стены, считает лут и даёт тренер для
своего персонажа. Всё — в одном меню с живым превью, которое сразу показывает, как будет выглядеть
каждая настройка.

> [!IMPORTANT]
> **Только для своей игры.** Инструменты сделаны для одиночной игры и для своей кооп-сессии,
> где ты хост и все игроки — твои друзья. Тренер меняет только твоего персонажа. Защиту от
> античита проект не обходит и не прячется от неё. Подробно — [кооп: хост и клиент](docs/multiplayer.md).

## Что умеет

<table>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/features.md"><img src="docs/media/menu-loot.png" width="100%" alt="Визуалы › Лут"></a>
      <h3>👁&nbsp; Визуалы</h3>
      <p>Враги, тиммейты, животные и полоска босса. Ловушки с зоной поражения, шкафы и сейфы со списком
      того, что внутри, лут с ценой, редкостью и поиском нужной вещи. Обводка сквозь стены — родным
      пост-процессом игры.</p>
    </td>
    <td width="50%" valign="top">
      <a href="docs/features.md"><img src="docs/media/menu-character.png" width="100%" alt="Персонаж"></a>
      <h3>🧍&nbsp; Персонаж</h3>
      <p>Бессмертие, без урона от падения, бег и прыжок до ×3, без замедлений. Полёт сквозь стены
      со своей скоростью и ускорением. Чистый экран без опьянения, тряски и виньетки.</p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/features.md"><img src="docs/media/menu-weapons.png" width="100%" alt="Оружие"></a>
      <h3>🎯&nbsp; Оружие</h3>
      <p>Без разброса, отдачи и перегрева, патроны не тратятся, урон до ×10 или «один удар»,
      быстрые удары в ближнем бою. Вещи не ломаются.</p>
    </td>
    <td width="50%" valign="top">
      <a href="docs/features.md"><img src="docs/media/menu-navigation.png" width="100%" alt="Навигация"></a>
      <h3>🧭&nbsp; Навигация</h3>
      <p>Мини-радар, стрелки к сейфам, монументам и лифту, тревога «враг рядом», маршрут сбора
      по номерам, план этажа сверху, свои метки и телепорт.</p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/features.md"><img src="docs/media/menu-automation.png" width="100%" alt="Автоматизация"></a>
      <h3>✨&nbsp; Автоматизация</h3>
      <p>Автоподбор выбранных видов предметов без наведения прицела, автооткрытие шкафов вплотную.
      В бою подбор сам замолкает, чтобы не мешать ударам.</p>
    </td>
    <td width="50%" valign="top">
      <a href="docs/features.md"><img src="docs/media/menu-floor.png" width="100%" alt="Этаж"></a>
      <h3>📋&nbsp; Этаж</h3>
      <p>Что осталось на этаже и сколько стоит, чек-лист апгрейдов и монументов, напоминание у лифта.
      Топливо, техсостояние и груз лифта, задания, журнал забегов.</p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/features.md"><img src="docs/media/menu-fun.png" width="100%" alt="Веселье"></a>
      <h3>😄&nbsp; Веселье</h3>
      <p>Гном и великан, лунная гравитация, каток, «Бенни Хилл», вампир, ёж, пинок в стратосферу,
      вид от третьего лица, режим хаоса, хлебные крошки и метки смерти.</p>
    </td>
    <td width="50%" valign="top">
      <a href="docs/features.md"><img src="docs/media/menu-appearance.png" width="100%" alt="Настройки"></a>
      <h3>⚙️&nbsp; Настройки</h3>
      <p>Пресеты, три профиля, бинды на любую функцию, поиск по всем настройкам (Ctrl+F),
      семь цветов акцента, масштаб интерфейса, анимации меню.</p>
    </td>
  </tr>
</table>

<p align="center"><a href="docs/features.md"><b>Каждый переключатель с пояснением →</b></a></p>

## Живое превью

<table>
  <tr>
    <td width="42%" align="center">
      <img src="docs/media/preview.gif" width="320" alt="Живое превью: надзиратель ходит на поворотном круге, тиммейт машет">
    </td>
    <td width="58%" valign="middle">
      <p>Правая половина меню — не картинка, а маленькая 3D-сцена с той же графикой, что в игре.</p>
      <ul>
        <li>Надзиратель на поворотном круге ходит и оглядывается — его можно повернуть мышью.</li>
        <li>Тиммейт дышит и машет рукой, вдали ходит патрульный, у ног бегает крыса.</li>
        <li>Выключишь скелеты — они плавно погаснут прямо в превью; сдвинешь дальность — дальняя цель пропадёт.</li>
        <li>Переключатели, вкладки и ползунки двигаются на пружинах, от нажатия по строке расходится рябь.</li>
      </ul>
    </td>
  </tr>
</table>

<p align="center">
  <img src="docs/media/overlay.png" width="100%" alt="Оверлей: метки, радар, HUD и сводка этажа"><br>
  <sub>Оверлей: метки над предметами и врагами, мини-радар, маршрут сбора, HUD и сводка этажа</sub>
</p>

<details>
<summary><b>План этажа и поиск по меню</b></summary>
<br>
<p align="center">
  <img src="docs/media/map.png" width="100%" alt="План этажа"><br><sub>План этажа (F1)</sub>
</p>
<p align="center">
  <img src="docs/media/search.png" width="70%" alt="Поиск по меню"><br><sub>Поиск по всем настройкам (Ctrl+F)</sub>
</p>
</details>

## Быстрый старт

```bash
git clone --recursive https://github.com/int3re/kletka-esp.git
```

1. Поставь **Visual Studio** с нагрузкой «Разработка классических приложений на C++» — CMake и Ninja
   в ней уже есть. Проект собирается в Visual Studio 2026; 2022 с последними обновлениями тоже должна подойти.
2. Для внешнего оверлея скачай [frida-core devkit 17.5.2](https://github.com/frida/frida/releases/download/17.5.2/frida-core-devkit-17.5.2-windows-x86_64.tar.xz)
   и распакуй в `third_party/frida/`. Без него соберётся всё, кроме `kletka_esp.exe`.
3. Запусти `build.bat` — готовые файлы появятся в `build/`.
4. Запусти игру и выбери режим:

| | Режим | Как запустить | Чем хорош |
|:---:|---|---|---|
| 🧩 | **Внутренний** | `Внедрить_в_игру.bat` | Рисует прямо в кадре игры, в любом режиме экрана; мышь в меню, поиск, телепорт. **END** — выгрузить |
| 🪟 | **Внешний** | `Запустить_ESP.bat` | Прозрачное окно поверх игры. Игру не трогает: ошибка в оверлее её не уронит |
| 🛠 | **Инструменты** | `Запустить_инструменты.bat` | Здоровье своего персонажа и поиск значений в памяти |

<kbd>INS</kbd> меню &nbsp; <kbd>END</kbd> выход и выгрузка &nbsp; <kbd>F1</kbd> план этажа &nbsp;
<kbd>F9</kbd> «что под прицелом» &nbsp; <kbd>Ctrl</kbd>+<kbd>F</kbd> поиск по меню

Подробности — в [установке](docs/install.md) и [управлении](docs/usage.md).

## Документация

| | Страница | О чём |
|:---:|---|---|
| 📦 | [Установка и сборка](docs/install.md) | Что поставить, как собрать, где что лежит |
| 🎮 | [Запуск и управление](docs/usage.md) | Режимы, клавиши, меню, бинды, профили, файлы настроек |
| 🧩 | [Все функции](docs/features.md) | Каждый раздел и каждый переключатель |
| 🤝 | [Кооп: хост и клиент](docs/multiplayer.md) | Что работает у хоста, что в гостях, и почему |
| 🏗 | [Как это устроено](docs/architecture.md) | Сканер, рефлексия UE5, хуки, очередь вызовов, тренер, отрисовка |
| 🔬 | [Находки по игре](docs/game-internals.md) | Классы, атрибуты и смещения KLETKA для моддеров |
| 🧪 | [Проверки и разведка](docs/testing.md) | Демо-рендер, тестовое окно, замеры, режимы «только чтение» |
| ❓ | [Вопросы и проблемы](docs/faq.md) | Частые ошибки и что с ними делать |

## Как это устроено

```mermaid
flowchart LR
    G["KLETKA<br/>UE 5.7 · D3D12"]
    subgraph DLL["kletka_esp.dll — внутри игры"]
        S["Сканер<br/>GUObjectArray · рефлексия"]
        T["Тренер<br/>свой персонаж"]
        Q["Очередь вызовов<br/>хук ProcessEvent"]
        U["Интерфейс<br/>ImGui в Present"]
    end
    G -- "память: прямые указатели" --> S
    S -- "снимок кадра" --> U
    S --> T
    T -- "UFunction-вызовы" --> Q
    Q -- "в игровом потоке" --> G
    U -- "кадр поверх игры" --> G
```

Без SDK и дамперов: таблицы Unreal Engine находятся сами, классы и поля разбираются по рефлексии прямо
в памяти игры. Сканер в своём потоке раз в полсекунды собирает снимок этажа, интерфейс каждый кадр
дочитывает только позиции и здоровье. Всё, что надо сделать руками игры — обводка, телепорт, подбор, —
выполняется в её собственном потоке через `ProcessEvent`. Подробно — в [docs/architecture.md](docs/architecture.md).

<p align="center"><img src="docs/media/stats.png" width="100%" alt="~30 мс поиск таблиц движка · 0.5–0.8 мс наш кадр в игре · 4–11 мс тик сканера · 3.5 ГБ/с поиск значения"></p>

## Честная игра

- ✅ Тренер пишет **только в своего персонажа**: свой набор здоровья, свои вещи, своё оружие, свою пешку.
- ✅ Общее для группы — лифт, машина, рюкзак, вещи на полу — меняется, только когда хост ты.
- ✅ В чужой сессии всё, что считает хост, выключено: оно бы не держалось и показывало бы неправду.
- ✅ Внедрение — обычный `LoadLibrary`. Никакой маскировки, обхода античита или защиты от обнаружения.

## Благодарности

Спасибо **Callback и ln404** за [KLETKA](https://store.steampowered.com/app/1699480/KLETKA/) — жуткую игру,
которую особенно весело проходить с друзьями. Спасибо друзьям, с которыми мы спускались на лифте и проверяли
функции в кооперативе. И авторам библиотек и шрифтов: Dear ImGui, FreeType, MinHook, nlohmann/json, Frida,
Inter, JetBrains Mono, Fira Sans. Полный список — в [CREDITS.md](CREDITS.md).

<details>
<summary><b>English summary</b></summary>
<br>

**KLETKA ESP** is a personal ESP overlay, trainer and toolkit for the co-op horror game
[KLETKA](https://store.steampowered.com/app/1699480/KLETKA/) (Unreal Engine 5.7). It runs either
as a transparent external window or as a DLL that draws inside the game's own D3D12/D3D11 frame.
It finds Unreal's name and object tables itself, reads classes through engine reflection, labels
enemies, traps, containers and loot, and offers a trainer that only ever touches your own
character. The menu has a live 3D preview, rebindable keys, search, profiles and presets.

It is meant for single-player and for co-op sessions you host with friends. It does not bypass
or hide from anti-cheat. UI and docs are in Russian; the code is commented in Russian.
Build with Visual Studio via `build.bat`; see [docs/install.md](docs/install.md).

</details>

---

<p align="center">
  <img src="docs/media/logo.svg" width="36" alt=""><br>
  <sub>
    KLETKA ESP — неофициальный фанатский проект. Он не связан с Callback, ln404, Valve или Epic Games
    и не одобрен ими. KLETKA и связанные названия принадлежат их владельцам.<br>
    Сторонние библиотеки и шрифты — по своим лицензиям: <a href="THIRD_PARTY_NOTICES.md">THIRD_PARTY_NOTICES.md</a>,
    <a href="fonts/OFL.txt">fonts/OFL.txt</a>. Собственный код проекта — под лицензией <a href="LICENSE">MIT</a>.
  </sub>
</p>

# ProstoCoords

[Русский](#ru) · [English](#en)

<a id="ru"></a>

## Русский

### Дисклеймер

Программа не читает и не меняет память игры, но автоматизирует ввод. Формально это нарушает правила CS2 и CS:GO. Разработчик не отвечает за последствия использования и за то, что программа продолжит работать после обновления игры.

Количество банов из-за программы за всё время использования: 0

### Что делает программа

Программа для Windows, значок в трее. Рассчитана на CS2 и CS:GO, но список окон задаётся в настройках.

| Функция | Как пользоваться |
|---------|------------------|
| Координаты мыши | Бинд (по умолчанию `Insert`). Работает всегда: и до разблокировки, и после блокировки. |
| Баннихоп | После разблокировки зажмите пробел в окне игры из списка. Программа шлёт щелчки колёсика вверх и вниз, сам пробел в игру не проходит. В консоли нужны оба бинда: `bind mwheelup +jump` и `bind mwheeldown +jump`. |
| Антиафк | Бинд включает и выключает автонажатие `W`. Нажатия продолжаются, даже если игра свёрнута. |
| Прицел | Бинд показывает прицел поверх экрана. Кнопки мыши он не перехватывает. |
| Доступ к функциям | `Ctrl+Shift+F12`. Первое нажатие включает функции, второе выключает их до перезапуска программы. Это сочетание нельзя сменить в настройках. |

До первого `Ctrl+Shift+F12` в меню трея только «Выйти». После него правый клик по значку открывает:

- «Настройки...» — все параметры из `ProstoCoords.ini`. «Сохранить» записывает файл и применяет его;
- «Открыть файл настроек» — тот же файл во внешнем редакторе;
- «Перезагрузить настройки» — перечитывает файл с диска, не закрывая программу;
- «Выйти».

Второе `Ctrl+Shift+F12` снова оставляет в меню только «Выйти» и закрывает окно настроек, если оно было открыто. Вернуть баннихоп, прицел и антиафк можно только новым запуском программы. `Insert` при этом остаётся.

Подписи меню и всплывающие сообщения зависят от языка Windows: русский интерфейс — русские строки, любой другой — английские. Язык этого файла на них не влияет. Сочетание `Ctrl+Shift+F12` не зависит от раскладки.

### Установка

- Скачайте [ProstoCoords](https://github.com/TheProstoKot/ProstoCoords/releases/tag/v1) и запустите `ProstoCoords.exe`. Отдельная установка и дополнительные библиотеки не нужны.
- `ProstoCoords.ini` рядом с exe не обязателен. Если файла нет и в папку можно писать, программа создаёт его сама. Если записать файл нельзя, она работает на встроенных значениях и ничего не сохраняет.
- Второй экземпляр не запустится: появится сообщение, что программа уже работает.

### Бинды по умолчанию

Их можно сменить в окне настроек или в ini. Кроме `Insert` и `Ctrl+Shift+F12`, бинды регистрируются только после разблокировки.

| Бинд | Назначение | Когда действует |
|------|------------|-----------------|
| `Insert` | Координаты мыши в маленьком окне (по умолчанию 2 секунды) | всегда |
| `F5` | Включить или выключить баннихоп | после разблокировки и только пока активно окно из `[Games]` |
| `Ctrl+F5` | Включить или выключить антиафк | то же |
| `Alt+F5` | Показать или скрыть прицел | то же |
| `Ctrl+Shift+F12` | Разблокировать функции, повторно — заблокировать до перезапуска | всегда, в любом окне |

Пока активно другое окно, `F5`, `Ctrl+F5` и `Alt+F5` программе не принадлежат. `F5` в браузере по-прежнему обновляет страницу. Это верно, только если у бинда включено «только в игре» (так и есть по умолчанию).

Если бинд уже занят, программа предупредит при запуске, при входе в игру или при перезагрузке настроек.

### Баннихоп

Нужны три условия сразу: функции разблокированы, баннихоп включён (`F5` или параметр «включён при разблокировке»), на переднем плане окно из `[Games]`.

Дальше зажимается пробел. В игру он не попадает: зажатый `+jump` на пробеле мешал бы следующим прыжкам. Вместо этого за каждые 16 мс (значение по умолчанию) уходит отдельный щелчок колёсика вверх и отдельный вниз. Короткое нажатие пробела тоже успевает отправить одну такую пару. Свои прокрутки колёсика программа не съедает, они добавляются к этим щелчкам.

Порядок «вверх, потом вниз» не важен, если в игре на прыжок назначены оба направления. Противоположные щелчки ближе чем примерно 8 мс Windows может сложить в ноль, поэтому меньше 16 мс в настройке интервала всё равно считается как 16.

Чаще щелчки помогают только до предела: в CS:GO прыжок не засчитывается, если прыжок уже был на предыдущем тике. Непрерывный поток на каждом тике как раз мешает. Имеет смысл оставить интервал около 16 мс и докручивать колёсико руками в момент приземления.

### Антиафк и прицел

Антиафк нажимает клавишу `W`. Он не смотрит, открыт ли чат или другое поле ввода: `W` попадёт и туда. Выключается тем же биндом. Если бинд помечен «только в игре», для выключения нужно снова активировать окно из списка, даже если игра была свёрнута. Сами нажатия `W` от сворачивания не прекращаются.

Прицел рисуется в центре основного монитора, а не обязательно в центре окна игры. Пока игра из списка не на переднем плане, прицел скрывается и возвращается вместе с ней, если он был включён. Это отключается параметром `HideWhenGameInactive=0`.

Координаты показываются в физических пикселях экрана: масштаб Windows (125%, 150% и т. д.) программа учитывает.

### Настройки

Файл лежит в одной папке с `ProstoCoords.exe`. После разблокировки его меняют из окна «Настройки...» или вручную. Вручную файл можно открыть и до разблокировки, но пункт меню для этого появится только после `Ctrl+Shift+F12`.

Файл читается при запуске. «Сохранить» в окне и пункт «Перезагрузить настройки» применяют файл сразу, не выключая текущий баннихоп, прицел и антиафк. Параметр «баннихоп включён при разблокировке» (`BunnyHopOnStart`) в этот момент режим не переключает: он используется в момент разблокировки. Если изменить его уже после разблокировки, новое значение сработает при следующем запуске.

Комментарий — это отдельная строка, которая начинается с `;`. Комментарий в конце строки со значением не поддерживается: он станет частью значения. Пустое или некорректное значение заменяется значением по умолчанию, число вне диапазона ограничивается этим диапазоном. Предупреждение показывается при запуске и при перезагрузке настроек.

Чтобы вернуть встроенные значения, удалите ini. При следующем запуске программа создаст его заново. Это не копия `ProstoCoords.ini` из репозитория: в репозитории цвет прицела белый (`#FFFFFF`) и добавлен `dnplayer.exe`, а файл, который создаёт сама программа, другой (см. таблицу).

| Параметр | Что записывает программа, если файла не было | Смысл |
|----------|-----------------------------------------------|--------|
| `[Crosshair]` `Size` | `5` | Длина луча, пикс., 0–500 |
| `[Crosshair]` `Gap` | `2` | Отступ от центра, пикс., 0–500 |
| `[Crosshair]` `Thickness` | `1` | Толщина, пикс., 1–50. Нечётные 1, 3, 5 симметричнее |
| `[Crosshair]` `Color` | `#FFD200` | `#RRGGBB` или `R,G,B`. `FF00FF` нельзя: этот цвет делает фон прицела прозрачным |
| `[Crosshair]` `HideWhenGameInactive` | `1` | `1` — прятать прицел вне игры, `0` — не прятать |
| `[Timing]` `SpaceRepeatIntervalMs` | `16` | За этот интервал уходят щелчок вверх и щелчок вниз, мс. В файле допустимо 1–1000, но меньше 16 программа считает как 16 |
| `[Timing]` `AntiAfkIntervalMs` | `10000` | Пауза между нажатиями `W`, мс, 100–3600000 |
| `[Timing]` `AntiAfkHoldMs` | `20` | Сколько `W` удерживается, мс, 1–5000 |
| `[Timing]` `StatusDurationMs` | `2000` | Сколько видно уведомление о вкл/выкл, мс, 100–60000 |
| `[Timing]` `CoordsDurationMs` | `2000` | Сколько видны координаты, мс, 100–60000 |
| `[Features]` `BunnyHopOnStart` | `1` | `1` — включить баннихоп в момент разблокировки, `0` — оставить выключенным |
| `[Games]` | `Game1=process:cs2.exe`, `Game2=process:csgo.exe` | Где работают баннихоп, прицел и «игровые» бинды |
| `[Hotkeys]` `Crosshair` | `Alt+F5` | Бинд прицела |
| `[Hotkeys]` `Coords` | `Insert` | Бинд координат |
| `[Hotkeys]` `BunnyHop` | `F5` | Бинд баннихопа |
| `[Hotkeys]` `AntiAfk` | `Ctrl+F5` | Бинд антиафк |
| `[HotkeysOnlyInGame]` | `Crosshair=1`, `Coords=0`, `BunnyHop=1`, `AntiAfk=1` | `1` — только в окне из `[Games]`, `0` — в любом окне |

#### Список игр

Каждая строка `[Games]` — одно окно. Имя параметра любое (`Game1`, `Game2`, …). В значении одно или несколько условий через `;`, и выполниться должны все сразу. Достаточно, чтобы подошла хотя бы одна строка.

| Условие | Что сравнивается |
|---------|------------------|
| `process:ИМЯ.exe` | Имя процесса, как во вкладке «Подробности» диспетчера задач |
| `title:ЗАГОЛОВОК` | Заголовок окна, его видно по `Alt+Tab` |
| `class:КЛАСС` | Класс окна |

Регистр не важен. `*` — любая последовательность символов, `?` — один символ. Запись без префикса считается именем процесса. `process:*` подходит к любому окну. Имя процесса программа смотрит в списке процессов Windows и не открывает процесс игры.

Если в разделе нет ни одной правильной строки, остаётся только `process:cs2.exe`. Старый раздел `[Game]` (`WindowTitle`, `WindowClass`) не читается.

```
[Games]
Game1=process:cs2.exe
Game2=process:csgo.exe
Game3=title:Counter-Strike*; class:SDL_app
```

Третья строка — пример составного условия, а не значение по умолчанию.

**Формат бинда:** `[модификаторы+]клавиша`, например `Ctrl+Alt+F6`. Модификаторы: `Ctrl`, `Alt`, `Shift`, `Win`. Клавиши: `A`–`Z`, `0`–`9`, `F1`–`F24`, `Insert`, `Delete`, `Home`, `End`, `PageUp`, `PageDown`, `Space`, `Tab`, `Enter`, `Esc`, `Backspace`, `Up`, `Down`, `Left`, `Right`, `Pause`, `ScrollLock`, `PrintScreen`, `Numpad0`–`Numpad9`. Одна обычная клавиша, модификаторов может быть несколько.

### Сборка

Нужен [MinGW-w64](https://www.mingw-w64.org/) (`g++` и `windres`). В каталоге с исходниками:

```
windres resource.rc -O coff -o resource.o
g++ ProstoCoords.cpp resource.o -o ProstoCoords.exe -municode -mwindows -static -static-libgcc -static-libstdc++ -lshell32 -luser32 -lgdi32
```

`resource.o` пересобирайте после изменений `icon.ico`, `resource.rc` или `resource.h`. Для сборки ini не нужен: текст файла по умолчанию вшит в `ProstoCoords.cpp` (`DefaultIniText`). Если меняете значения по умолчанию, правьте и `DefaultIniText`, и структуру `Settings`.

| Файл | Зачем |
|------|--------|
| `ProstoCoords.cpp` | Код |
| `ProstoCoords.ini` | Пример настроек. Не совпадает с файлом, который программа создаёт сама: здесь цвет `#FFFFFF` и есть `Game3=process:dnplayer.exe` |
| `resource.h` | Номер иконки, общий для `.rc` и `.cpp` |
| `resource.rc` | Подключает `icon.ico` |
| `icon.ico` | Иконка exe и значка в трее |
| `resource.o` | Результат `windres`, в репозиторий класть не нужно |
| `README.md` | Это описание, русский и английский |
| `README.en.md` | Короткая ссылка на английский раздел. Отдельного текста там больше нет |

<a id="en"></a>

## English

[Русский](#ru) · English

### Disclaimer

The program does not read or modify the game's memory, but it automates input. That formally breaks the CS2 and CS:GO rules. The developer is not responsible for how the program is used, or for it keeping working after a game update.

Number of bans caused by the program over the whole time of use: 0

### What it does

A Windows tray program. It is aimed at CS2 and CS:GO, but the window list is a setting.

| Feature | How to use it |
|---------|----------------|
| Mouse coordinates | The hotkey (Insert by default). Works all the time: before unlock and after the lock. |
| Bunny hop | After unlock, hold space in a listed game window. The program sends wheel-up and wheel-down clicks; space itself is not sent to the game. Both binds are required in the console: `bind mwheelup +jump` and `bind mwheeldown +jump`. |
| Anti-AFK | The hotkey turns automatic `W` presses on and off. Presses continue even if the game is minimized. |
| Crosshair | The hotkey draws a crosshair on the screen. It does not take mouse clicks. |
| Feature access | `Ctrl+Shift+F12`. The first press turns the features on, the second turns them off until you start the program again. This chord cannot be changed in the settings. |

Before the first `Ctrl+Shift+F12`, the tray menu is only Exit. After it, right-click the icon:

- "Settings..." — every value from `ProstoCoords.ini`. Save writes the file and applies it;
- "Open settings file" — the same file in an external editor;
- "Reload settings" — reads the file from disk without closing the program;
- Exit.

The second `Ctrl+Shift+F12` reduces the menu to Exit again and closes the settings window if it was open. Bunny hop, the crosshair and anti-AFK come back only after a new launch. Insert still works.

Menu labels and pop-up messages follow the Windows display language: Russian Windows gets Russian text, anything else gets English. The language of this file does not matter. `Ctrl+Shift+F12` does not depend on the keyboard layout.

### Installation

- Download [ProstoCoords](https://github.com/TheProstoKot/ProstoCoords/releases/tag/v1) and run `ProstoCoords.exe`. There is no installer and no extra library to install.
- `ProstoCoords.ini` next to the exe is optional. If it is missing and the folder is writable, the program creates it. If it cannot write the file, it runs on the built-in values and saves nothing.
- A second copy will not start: a message says the program is already running.

### Default hotkeys

Change them in the settings window or in the ini. Except Insert and `Ctrl+Shift+F12`, hotkeys are registered only after unlock.

| Hotkey | Purpose | When it works |
|--------|---------|----------------|
| `Insert` | Mouse coordinates in a small box (2 seconds by default) | always |
| `F5` | Turn bunny hop on or off | after unlock, and only while a `[Games]` window is in front |
| `Ctrl+F5` | Turn anti-AFK on or off | same |
| `Alt+F5` | Show or hide the crosshair | same |
| `Ctrl+Shift+F12` | Unlock the features; press again to lock them until restart | always, in any window |

While some other window is in front, `F5`, `Ctrl+F5` and `Alt+F5` are not taken by this program. `F5` in a browser still refreshes the page. That is true only while the hotkey is set to "in game only", which is the default.

If a hotkey is already taken, a warning is shown at startup, when you enter the game, or when settings are reloaded.

### Bunny hop

Three things must be true together: the features are unlocked, bunny hop is on (`F5`, or the "on at unlock" option), and a window from `[Games]` is in front.

Then hold space. Space is not delivered to the game: a held `+jump` on space would block later jumps. Instead, every 16 ms (the default) the program sends one wheel-up click and one wheel-down click as separate events. A short tap of space still sends one such pair. Your own wheel scrolls are not swallowed; they add to these clicks.

Up-then-down does not matter if both directions are bound to jump. Windows can add opposite clicks closer than about 8 ms into a zero scroll, so an interval below 16 ms is treated as 16 anyway.

More clicks help only up to a point: CS:GO will not jump again if the previous tick already jumped. A stream that hits every tick gets in the way. Leave the interval around 16 ms and scroll by hand as you land.

### Anti-AFK and the crosshair

Anti-AFK presses `W`. It does not check whether chat or another text field is open, so `W` is typed there too. Turn it off with the same hotkey. If that hotkey is "in game only", you have to focus a listed window again, even if the game was minimized. Minimizing does not stop the `W` presses themselves.

The crosshair is drawn at the center of the primary monitor, which is not necessarily the center of the game window. While a listed game is not in front, the crosshair hides and comes back with the game, if it was turned on. Set `HideWhenGameInactive=0` to keep it visible.

Coordinates are physical screen pixels. Windows scaling (125%, 150%, and so on) is taken into account.

### Settings

The file is in the same folder as `ProstoCoords.exe`. After unlock, change it from "Settings..." or by hand. You can open the file by hand before unlock, but the menu item appears only after `Ctrl+Shift+F12`.

The file is read at startup. Save in the window, and "Reload settings", apply it immediately without turning the current bunny hop, crosshair or anti-AFK off or on. "Bunny hop on at unlock" (`BunnyHopOnStart`) does not flip that switch at reload time: it is used when you unlock. If you change it after the features are already unlocked, the new value is used on the next launch.

A comment is its own line and starts with `;`. A comment at the end of a value line is not supported: it becomes part of the value. An empty or invalid value is replaced with the default; a number outside its range is clamped. A warning is shown at startup and when settings are reloaded.

Delete the ini to restore the built-in values. The next launch recreates the file. That is not a copy of `ProstoCoords.ini` from the repository: the repository copy uses a white crosshair (`#FFFFFF`) and adds `dnplayer.exe`. The file the program writes is the one in the table.

| Parameter | What the program writes if the file was missing | Meaning |
|-----------|--------------------------------------------------|---------|
| `[Crosshair]` `Size` | `5` | Arm length, px, 0–500 |
| `[Crosshair]` `Gap` | `2` | Gap from the center, px, 0–500 |
| `[Crosshair]` `Thickness` | `1` | Thickness, px, 1–50. Odd values 1, 3, 5 stay symmetrical |
| `[Crosshair]` `Color` | `#FFD200` | `#RRGGBB` or `R,G,B`. `FF00FF` is not allowed: that color is the transparent background of the crosshair |
| `[Crosshair]` `HideWhenGameInactive` | `1` | `1` — hide the crosshair outside the game, `0` — leave it |
| `[Timing]` `SpaceRepeatIntervalMs` | `16` | One wheel-up and one wheel-down are sent in this many ms. The file accepts 1–1000, but anything below 16 is treated as 16 |
| `[Timing]` `AntiAfkIntervalMs` | `10000` | Pause between `W` presses, ms, 100–3600000 |
| `[Timing]` `AntiAfkHoldMs` | `20` | How long `W` is held, ms, 1–5000 |
| `[Timing]` `StatusDurationMs` | `2000` | How long an on/off notice stays, ms, 100–60000 |
| `[Timing]` `CoordsDurationMs` | `2000` | How long coordinates stay, ms, 100–60000 |
| `[Features]` `BunnyHopOnStart` | `1` | `1` — turn bunny hop on when you unlock, `0` — leave it off |
| `[Games]` | `Game1=process:cs2.exe`, `Game2=process:csgo.exe` | Where bunny hop, the crosshair and the "game" hotkeys work |
| `[Hotkeys]` `Crosshair` | `Alt+F5` | Crosshair hotkey |
| `[Hotkeys]` `Coords` | `Insert` | Coordinates hotkey |
| `[Hotkeys]` `BunnyHop` | `F5` | Bunny hop hotkey |
| `[Hotkeys]` `AntiAfk` | `Ctrl+F5` | Anti-AFK hotkey |
| `[HotkeysOnlyInGame]` | `Crosshair=1`, `Coords=0`, `BunnyHop=1`, `AntiAfk=1` | `1` — only in a `[Games]` window, `0` — in any window |

#### Games list

Each `[Games]` line is one window. The parameter name is arbitrary (`Game1`, `Game2`, …). The value is one or more conditions separated by `;`, and all of them must match. The window matches if any one line matches.

| Condition | Compared with |
|-----------|----------------|
| `process:NAME.exe` | Process name, as on the Details tab of Task Manager |
| `title:TITLE` | Window title, the one `Alt+Tab` shows |
| `class:CLASS` | Window class |

Case does not matter. `*` is any run of characters, `?` is one character. A value with no prefix is a process name. `process:*` matches any window. The process name is read from the Windows process list; the game process is not opened.

If the section has no valid line, only `process:cs2.exe` is used. An old `[Game]` section (`WindowTitle`, `WindowClass`) is not read.

```
[Games]
Game1=process:cs2.exe
Game2=process:csgo.exe
Game3=title:Counter-Strike*; class:SDL_app
```

The third line is an example of a combined condition, not a default.

**Hotkey format:** `[modifiers+]key`, for example `Ctrl+Alt+F6`. Modifiers: `Ctrl`, `Alt`, `Shift`, `Win`. Keys: `A`–`Z`, `0`–`9`, `F1`–`F24`, `Insert`, `Delete`, `Home`, `End`, `PageUp`, `PageDown`, `Space`, `Tab`, `Enter`, `Esc`, `Backspace`, `Up`, `Down`, `Left`, `Right`, `Pause`, `ScrollLock`, `PrintScreen`, `Numpad0`–`Numpad9`. One normal key; several modifiers are allowed.

### Building

You need [MinGW-w64](https://www.mingw-w64.org/) (`g++` and `windres`). From the source folder:

```
windres resource.rc -O coff -o resource.o
g++ ProstoCoords.cpp resource.o -o ProstoCoords.exe -municode -mwindows -static -static-libgcc -static-libstdc++ -lshell32 -luser32 -lgdi32
```

Rebuild `resource.o` after changing `icon.ico`, `resource.rc` or `resource.h`. The ini is not required for the build: the default file text is embedded in `ProstoCoords.cpp` (`DefaultIniText`). If you change the defaults, change both `DefaultIniText` and the `Settings` structure.

| File | Role |
|------|------|
| `ProstoCoords.cpp` | Source |
| `ProstoCoords.ini` | An example. It is not the file the program creates: this copy uses `#FFFFFF` and adds `Game3=process:dnplayer.exe` |
| `resource.h` | Icon id, shared by the `.rc` and the `.cpp` |
| `resource.rc` | Includes `icon.ico` |
| `icon.ico` | Icon of the exe and of the tray icon |
| `resource.o` | Output of `windres`. Do not commit it |
| `README.md` | This text, Russian and English |
| `README.en.md` | A short link to the English section. It no longer has its own copy of the text |

#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <string>
#include <atomic>
#include <vector>
#include <tlhelp32.h>
#include "resource.h"

// =============================================================================
//   ProstoCoords — трей-утилита: прицел, координаты мыши, автонажатия.
// =============================================================================

static const wchar_t* const AppName = L"ProstoCoords";

// ----------------------------- Внутренние константы -----------------------
static const COLORREF TransparentKey = RGB(255, 0, 255);  // magenta (ключ прозрачности окна прицела)
static const wchar_t* const IniFileName = L"ProstoCoords.ini";
static const DWORD GamePollIntervalMs = 1000;             // страховочная проверка активного окна

// ------------------------------- Идентификаторы ----------------------------
#define WM_TRAYICON        (WM_APP + 1)
#define WM_GHNR_TOGGLE     (WM_APP + 2)   // переключение доступа по коду GHNR
#define WM_SETTINGS_APPLY  (WM_APP + 3)   // применить ini после окна настроек
#define ID_TRAY_SETTINGS_UI     1004
#define HOTKEY_CROSSHAIR    1
#define HOTKEY_COORDS       2
#define HOTKEY_TOGGLE_SPACE 3
#define HOTKEY_TOGGLE_W     4
#define ID_TRAY_EXIT        1001
#define ID_TRAY_OPEN_SETTINGS   1002
#define ID_TRAY_RELOAD_SETTINGS 1003
#define TIMER_HIDE_COORDS   2001
#define TIMER_HIDE_STATUS   2002
#define TIMER_GAME_POLL     2003
#define HOTKEY_COUNT        4             // идентификаторы бинда: 1..HOTKEY_COUNT

// ------------------------------- Глобальные переменные ---------------------
static HINSTANCE g_hInst = NULL;
static HWND g_hMainWnd = NULL;
static HWND g_hSettingsWnd = NULL;
static HWND g_hCrosshairWnd = NULL;
static HWND g_hCoordsWnd = NULL;
static NOTIFYICONDATAW g_nid = {};
static bool g_crosshairVisible = false;   // пользователь включил прицел (бинд)
static bool g_crosshairShown = false;     // окно прицела реально показано сейчас
static std::atomic<bool> OffAll(false);               // необратимая блокировка, снять нельзя
static std::atomic<int> g_featureStage(0);             // 0 — ещё не включено, 1 — включено, 2 — выключено навсегда
static std::atomic<bool> g_featuresUnlocked(false);    // true только на стадии 1
static std::atomic<DWORD> g_ghnrPressed(0);            // какие клавиши Ctrl/Shift/F12 сейчас удерживаются
static std::atomic<bool> g_ghnrComboTriggered(false);

// -------------------------------- Автобаннихоп -------------------------------
static HHOOK g_hKeyboardHook = NULL;
static HANDLE g_hSpaceThread = NULL;            // постоянный рабочий поток автоповтора
static HANDLE g_hSpaceWakeEvent = NULL;         // будит рабочий поток (auto-reset)
static std::atomic<bool> g_spaceHeld(false);          // физический пробел зажат (только хук)
static std::atomic<bool> g_spaceSwallow(false);       // не отдавать физический пробел игре
static std::atomic<unsigned> g_spaceGeneration(0);    // новое зажатие, даже если отпустили до старта потока
static std::atomic<bool> g_spaceThreadRun(false);   // "сейчас нужно повторять пробел"
static std::atomic<bool> g_spaceThreadQuit(false);  // завершение рабочего потока
static std::atomic<bool> g_spaceFeatureEnabled(true);

// ------------------------- Активное окно игры ------------------------------
static std::atomic<bool> g_gameActive(false);   // true, если сейчас активно окно CS2
static HWINEVENTHOOK g_hWinEventHook = NULL;

// ------------------------- Окно всплывающих уведомлений ---------------------
static HWND g_hStatusWnd = NULL;

// ---------------------- Антиафк -----------------------
static HANDLE g_hWThread = NULL;
static HANDLE g_hWStopEvent = NULL;
static std::atomic<bool> g_wAutoEnabled(false);

// ------------------------------- Трей --------------------------------------
static HICON g_hTrayIcon = NULL;
static bool g_trayIconOwned = false;            // true, если иконку нужно уничтожить через DestroyIcon
static UINT g_wmTaskbarCreated = 0;             // сообщение о перезапуске проводника

// ------------------------------- Локализация -------------------------------
// Текст выбирается по языку интерфейса Windows: русский -> ru, иначе -> en.
static const wchar_t* Tr(const wchar_t* ru, const wchar_t* en)
{
    return (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN) ? ru : en;
}

// Ожидание завершения потока без "глухого" блокирования: пока ждём, обрабатываются
// отправленные сообщения, поэтому низкоуровневый хук клавиатуры (он вызывается через
// отправку сообщения в этот поток) не блокирует SendInput из рабочего потока.
static void WaitForThreadPumping(HANDLE hThread, DWORD timeoutMs)
{
    DWORD start = GetTickCount();
    for (;;)
    {
        DWORD elapsed = GetTickCount() - start;
        if (elapsed >= timeoutMs) return;

        DWORD r = MsgWaitForMultipleObjects(1, &hThread, FALSE, timeoutMs - elapsed, QS_SENDMESSAGE);
        if (r != WAIT_OBJECT_0 + 1) return;   // поток завершён, таймаут или ошибка
    }
}

// ------------------- Общее выкл всех функций разом -----------------------

// =============================================================================
//                      НАСТРОЙКИ (ProstoCoords.ini)
// =============================================================================

struct HotkeyBinding
{
    UINT mods = 0;               // MOD_ALT / MOD_CONTROL / ...
    UINT vk = 0;
    std::wstring text;           // как бинд записан в настройках (для сообщений)
    bool gameOnly = false;       // работает только при активном окне игры
    bool registered = false;     // сейчас зарегистрирован в системе
    bool failNotified = false;   // о неудачной регистрации уже сообщили
};

// Правило для окна игры/программы: заданные поля должны совпасть все сразу
// (пустое поле не проверяется). Поддерживаются подстановки * и ?.
struct MatchRule
{
    std::wstring process;        // имя процесса, например cs2.exe
    std::wstring title;          // заголовок окна
    std::wstring windowClass;    // класс окна
};

struct Settings
{
    // [Crosshair]
    int crosshairSize = 5;
    int gapSize = 2;
    int lineWidth = 1;
    COLORREF crosshairColor = RGB(255, 210, 0);
    bool hideCrosshairWhenInactive = true;
    // [Timing]
    DWORD spaceRepeatIntervalMs = 15;
    DWORD antiAfkIntervalMs = 10000;
    DWORD antiAfkHoldMs = 20;
    DWORD statusDurationMs = 2000;
    DWORD coordsDurationMs = 2000;
    // [Features]
    bool bunnyHopOnStart = true;
    // [Games]
    std::vector<MatchRule> games;
};

static Settings g_cfg;

// Параметры, которые читают рабочие потоки (баннихоп и антиафк), хранятся отдельно
// в атомарных переменных: так настройки можно безопасно перезагружать на лету.
static std::atomic<DWORD> g_spaceIntervalMs(15);
static std::atomic<DWORD> g_afkIntervalMs(10000);
static std::atomic<DWORD> g_afkHoldMs(20);
static HotkeyBinding g_hotkeys[HOTKEY_COUNT + 1];   // индекс = HOTKEY_* (0 не используется)
static std::wstring g_cfgWarnings;                  // проблемы в ini (показываются при запуске)

// Названия параметров в [Hotkeys] / [HotkeysOnlyInGame] и значения по умолчанию.
static const wchar_t* const HotkeyIniNames[HOTKEY_COUNT + 1] = { L"", L"Crosshair", L"Coords", L"BunnyHop", L"AntiAfk" };
static const wchar_t* const HotkeyDefaultText[HOTKEY_COUNT + 1] = { L"", L"Alt+F5", L"Insert", L"F5", L"Ctrl+F5" };
static const bool HotkeyDefaultGameOnly[HOTKEY_COUNT + 1] = { false, true, false, true, true };

// Текст файла настроек по умолчанию (совпадает с ProstoCoords.ini из репозитория).
static const char DefaultIniText[] = R"INI(; ============================================================================
;  ProstoCoords - настройки / settings
; ============================================================================
;  RU: Файл читается при запуске программы. После изменений выберите в меню трея
;      «Перезагрузить настройки» или перезапустите программу.
;      Комментарии пишите только на отдельных строках (начиная с ";").
;      Если параметр удалён или указан неверно, используется значение по умолчанию.
;      Удалите этот файл, и при следующем запуске он создастся заново.
;  EN: The file is read when the program starts. After making changes choose
;      "Reload settings" in the tray menu or restart the program.
;      Put comments on their own lines only (starting with ";").
;      A missing or invalid value falls back to the default.
;      Delete this file and it will be re-created with defaults on the next start.
; ============================================================================

[Crosshair]
; RU: Длина каждого луча прицела, пикс. (0-500)
; EN: Length of each crosshair arm, px (0-500)
Size=5
; RU: Отступ от центра до начала луча, пикс. (0-500)
; EN: Gap between the center and the start of each arm, px (0-500)
Gap=2
; RU: Толщина линии, пикс. (1-50). Лучше нечётные значения: 1, 3, 5
; EN: Line thickness, px (1-50). Odd values (1, 3, 5) keep it symmetrical
Thickness=1
; RU: Цвет: #RRGGBB или R,G,B. Пурпурный FF00FF занят под прозрачность
; EN: Color: #RRGGBB or R,G,B. Magenta FF00FF is reserved for transparency
Color=#FFD200
; RU: Скрывать прицел, когда окно игры не активно: 1 - да, 0 - нет
; EN: Hide the crosshair while the game window is not active: 1 - yes, 0 - no
HideWhenGameInactive=1

[Timing]
; RU: Пауза между прокрутками колёсика при баннихопе, мс (1-1000).
;     За это время уходит и вверх, и вниз (два щелчка). Ближе ~8 мс Windows
;     складывает противоположные прокрутки в ноль. Значения меньше 16 считаются как 16.
; EN: Pause covering one wheel-up and one wheel-down while bunny hopping, ms (1-1000).
;     Both directions are sent in that window. Closer than ~8 ms, Windows adds
;     opposite scrolls to zero. Values below 16 are treated as 16.
SpaceRepeatIntervalMs=16
; RU: Пауза между нажатиями W в антиафк, мс (100-3600000)
; EN: Pause between W presses in anti-AFK, ms (100-3600000)
AntiAfkIntervalMs=10000
; RU: Сколько удерживается W при каждом нажатии, мс (1-5000)
; EN: How long W is held on each press, ms (1-5000)
AntiAfkHoldMs=20
; RU: Сколько показывается уведомление о состоянии функции, мс (100-60000)
; EN: How long the feature status notification is shown, ms (100-60000)
StatusDurationMs=2000
; RU: Сколько показываются координаты мыши, мс (100-60000)
; EN: How long the mouse coordinates are shown, ms (100-60000)
CoordsDurationMs=2000

[Features]
; RU: Включать баннихоп после разблокировки Ctrl+Shift+F12: 1 - да, 0 - нет
;     (применяется только при запуске, не при перезагрузке настроек)
; EN: Enable bunny hop after Ctrl+Shift+F12 unlock: 1 - yes, 0 - no
;     (applied at program start only, not when settings are reloaded)
BunnyHopOnStart=1

[Games]
; RU: Список игр/программ, в которых работает программа. Баннихоп и бинды из
;     [HotkeysOnlyInGame], а также показ прицела работают, только пока активно
;     окно, подходящее хотя бы под одну строку списка.
;     Имя параметра любое (Game1, Game2, ...): одна строка - одна игра/программа.
;     Значение - одно или несколько условий через ";" (должны выполняться все):
;       process:ИМЯ.exe   - имя процесса (Диспетчер задач -> вкладка "Подробности")
;       title:ЗАГОЛОВОК   - заголовок окна (виден, например, по Alt+Tab)
;       class:КЛАСС       - класс окна
;     Регистр не важен. Допустимы подстановки: * (любые символы) и ? (один символ).
;     Условие без префикса считается именем процесса. "process:*" - любая программа.
;     Если в разделе нет ни одной корректной строки, используется process:cs2.exe.
; EN: The list of games/programs the program works in. Bunny hop, the hotkeys from
;     [HotkeysOnlyInGame] and the crosshair are active only while a window that
;     matches at least one line of the list is active.
;     The parameter name is arbitrary (Game1, Game2, ...): one line - one game/program.
;     The value is one or more conditions separated by ";" (all must match):
;       process:NAME.exe  - process name (Task Manager -> "Details" tab)
;       title:TITLE       - window title (shown, for example, by Alt+Tab)
;       class:CLASS       - window class
;     Case-insensitive. Wildcards are allowed: * (any characters) and ? (one character).
;     A condition without a prefix is treated as a process name. "process:*" - any program.
;     If the section has no valid lines, process:cs2.exe is used.
Game1=process:cs2.exe
Game2=process:csgo.exe
; RU: Примеры (уберите ";" в начале строки, чтобы включить):
; EN: Examples (remove the leading ";" to enable):
; Game3=title:Counter-Strike*; class:SDL_app

[Hotkeys]
; RU: Формат: [модификаторы+]клавиша. Модификаторы: Ctrl, Alt, Shift, Win.
;     Клавиши: A-Z, 0-9, F1-F24, Insert, Delete, Home, End, PageUp, PageDown,
;     Space, Tab, Enter, Esc, Backspace, Up, Down, Left, Right, Pause,
;     ScrollLock, PrintScreen, Numpad0-Numpad9.
; EN: Format: [modifiers+]key. Modifiers: Ctrl, Alt, Shift, Win.
;     Keys: A-Z, 0-9, F1-F24, Insert, Delete, Home, End, PageUp, PageDown,
;     Space, Tab, Enter, Esc, Backspace, Up, Down, Left, Right, Pause,
;     ScrollLock, PrintScreen, Numpad0-Numpad9.
; RU: Включить/выключить прицел
; EN: Toggle the crosshair
Crosshair=Alt+F5
; RU: Показать координаты мыши
; EN: Show the mouse coordinates
Coords=Insert
; RU: Включить/выключить баннихоп
; EN: Toggle bunny hop
BunnyHop=F5
; RU: Включить/выключить антиафк
; EN: Toggle anti-AFK
AntiAfk=Ctrl+F5
[HotkeysOnlyInGame]
; RU: 1 - бинд работает только при активном окне игры (в остальных программах
;     сочетание остаётся доступным им), 0 - бинд работает везде
; EN: 1 - the hotkey works only while the game window is active (other programs
;     keep receiving the combination), 0 - the hotkey works everywhere
Crosshair=1
Coords=0
BunnyHop=1
AntiAfk=1
)INI";

static void CfgWarn(const std::wstring& text)
{
    g_cfgWarnings += L"\n- ";
    g_cfgWarnings += text;
}

static std::wstring TrimW(const std::wstring& str)
{
    size_t b = 0, e = str.size();
    while (b < e && iswspace(str[b])) ++b;
    while (e > b && iswspace(str[e - 1])) --e;
    return str.substr(b, e - b);
}

static std::wstring LowerW(std::wstring str)
{
    for (size_t i = 0; i < str.size(); ++i)
        str[i] = (wchar_t)towlower(str[i]);
    return str;
}

static std::vector<std::wstring> SplitW(const std::wstring& str, wchar_t sep)
{
    std::vector<std::wstring> parts;
    size_t start = 0;
    for (;;)
    {
        size_t pos = str.find(sep, start);
        if (pos == std::wstring::npos)
        {
            parts.push_back(TrimW(str.substr(start)));
            break;
        }
        parts.push_back(TrimW(str.substr(start, pos - start)));
        start = pos + 1;
    }
    return parts;
}

// Имя клавиши -> виртуальный код.
static bool ParseKeyName(const std::wstring& name, UINT& vk)
{
    std::wstring n = LowerW(name);
    if (n.empty()) return false;

    if (n.size() == 1)
    {
        wchar_t c = n[0];
        if (c >= L'a' && c <= L'z') { vk = (UINT)(c - L'a' + L'A'); return true; }
        if (c >= L'0' && c <= L'9') { vk = (UINT)c; return true; }
    }

    // F1..F24
    if (n[0] == L'f' && n.size() >= 2 && n.size() <= 3)
    {
        bool digits = true;
        for (size_t i = 1; i < n.size(); ++i) if (!iswdigit(n[i])) digits = false;
        if (digits)
        {
            int num = _wtoi(n.c_str() + 1);
            if (num >= 1 && num <= 24) { vk = VK_F1 + (UINT)(num - 1); return true; }
        }
    }

    // Numpad0..Numpad9
    if (n.size() == 7 && n.compare(0, 6, L"numpad") == 0 && iswdigit(n[6]))
    {
        vk = VK_NUMPAD0 + (UINT)(n[6] - L'0');
        return true;
    }

    struct KeyName { const wchar_t* name; UINT vk; };
    static const KeyName table[] = {
        { L"insert", VK_INSERT },   { L"ins", VK_INSERT },
        { L"delete", VK_DELETE },   { L"del", VK_DELETE },
        { L"home", VK_HOME },       { L"end", VK_END },
        { L"pageup", VK_PRIOR },    { L"pgup", VK_PRIOR },
        { L"pagedown", VK_NEXT },   { L"pgdn", VK_NEXT },
        { L"space", VK_SPACE },     { L"tab", VK_TAB },
        { L"enter", VK_RETURN },    { L"return", VK_RETURN },
        { L"esc", VK_ESCAPE },      { L"escape", VK_ESCAPE },
        { L"backspace", VK_BACK },
        { L"up", VK_UP },           { L"down", VK_DOWN },
        { L"left", VK_LEFT },       { L"right", VK_RIGHT },
        { L"pause", VK_PAUSE },     { L"scrolllock", VK_SCROLL },
        { L"printscreen", VK_SNAPSHOT },
    };
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); ++i)
    {
        if (n == table[i].name) { vk = table[i].vk; return true; }
    }
    return false;
}

// "Ctrl+Alt+F5" -> модификаторы + одна клавиша.
static bool ParseHotkey(const std::wstring& text, UINT& mods, UINT& vk)
{
    mods = 0;
    bool haveKey = false;

    std::vector<std::wstring> parts = SplitW(text, L'+');
    for (size_t i = 0; i < parts.size(); ++i)
    {
        std::wstring t = LowerW(parts[i]);
        if (t == L"ctrl" || t == L"control") mods |= MOD_CONTROL;
        else if (t == L"alt")                mods |= MOD_ALT;
        else if (t == L"shift")              mods |= MOD_SHIFT;
        else if (t == L"win")                mods |= MOD_WIN;
        else
        {
            if (haveKey) return false;       // вторая "обычная" клавиша
            if (!ParseKeyName(parts[i], vk)) return false;
            haveKey = true;
        }
    }
    return haveKey;
}

// "#FFD200", "FFD200" или "255,210,0" -> COLORREF.
static bool ParseColor(const std::wstring& text, COLORREF& color)
{
    std::wstring t = TrimW(text);
    if (t.find(L',') != std::wstring::npos)
    {
        std::vector<std::wstring> parts = SplitW(t, L',');
        if (parts.size() != 3) return false;
        int c[3];
        for (int i = 0; i < 3; ++i)
        {
            wchar_t* end = NULL;
            long v = wcstol(parts[i].c_str(), &end, 10);
            if (parts[i].empty() || *end != 0 || v < 0 || v > 255) return false;
            c[i] = (int)v;
        }
        color = RGB(c[0], c[1], c[2]);
        return true;
    }

    if (!t.empty() && t[0] == L'#') t = t.substr(1);
    if (t.size() != 6) return false;
    wchar_t* end = NULL;
    unsigned long v = wcstoul(t.c_str(), &end, 16);
    if (*end != 0) return false;
    color = RGB((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
    return true;
}

static std::wstring g_iniPath;

static std::wstring IniStr(const wchar_t* section, const wchar_t* key)
{
    wchar_t buf[512] = {};
    GetPrivateProfileStringW(section, key, L"", buf, 512, g_iniPath.c_str());
    return TrimW(buf);
}

// Целое с ограничением диапазона. Пусто/отсутствует -> значение по умолчанию (без предупреждения).
static long IniInt(const wchar_t* section, const wchar_t* key, long def, long lo, long hi)
{
    std::wstring raw = IniStr(section, key);
    if (raw.empty()) return def;

    wchar_t* end = NULL;
    long v = wcstol(raw.c_str(), &end, 10);
    if (*end != 0)
    {
        CfgWarn(std::wstring(L"[") + section + L"] " + key + Tr(L": некорректное число, используется значение по умолчанию",
                                                              L": invalid number, the default is used"));
        return def;
    }
    if (v < lo || v > hi)
    {
        CfgWarn(std::wstring(L"[") + section + L"] " + key + Tr(L": значение вне допустимого диапазона, оно ограничено",
                                                              L": value out of range, it was clamped"));
        v = v < lo ? lo : hi;
    }
    return v;
}

// "process:cs2.exe; title:Counter-Strike*" -> MatchRule.
static bool ParseMatchRule(const std::wstring& text, MatchRule& rule)
{
    rule = MatchRule();

    std::vector<std::wstring> parts = SplitW(text, L';');
    for (size_t i = 0; i < parts.size(); ++i)
    {
        const std::wstring& tok = parts[i];
        if (tok.empty()) continue;           // допускаем лишний ";" в конце

        std::wstring kind, value;
        size_t colon = tok.find(L':');
        if (colon == std::wstring::npos)
        {
            kind = L"process";               // без префикса — имя процесса
            value = tok;
        }
        else
        {
            kind = LowerW(TrimW(tok.substr(0, colon)));
            value = TrimW(tok.substr(colon + 1));
        }
        if (value.empty()) return false;

        std::wstring* target = NULL;
        if (kind == L"process")      target = &rule.process;
        else if (kind == L"title")   target = &rule.title;
        else if (kind == L"class")   target = &rule.windowClass;

        if (!target || !target->empty()) return false;   // неизвестный префикс или условие повторено
        *target = value;
    }
    return !(rule.process.empty() && rule.title.empty() && rule.windowClass.empty());
}

// Читает раздел [Games]: каждая строка "Имя=условия" — отдельное правило.
static void LoadGameRules()
{
    g_cfg.games.clear();

    std::vector<wchar_t> buf(16384);
    DWORD n = GetPrivateProfileSectionW(L"Games", buf.data(), (DWORD)buf.size(), g_iniPath.c_str());
    if (n + 2 >= buf.size())
        CfgWarn(Tr(L"[Games]: раздел слишком большой, часть строк может быть проигнорирована",
                   L"[Games]: the section is too large, some lines may be ignored"));

    int entries = 0;
    for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1)
    {
        std::wstring entry = p;
        size_t eq = entry.find(L'=');
        if (eq == std::wstring::npos) continue;

        std::wstring key = TrimW(entry.substr(0, eq));
        if (key.empty() || key[0] == L';') continue;     // комментарий
        std::wstring value = TrimW(entry.substr(eq + 1));
        ++entries;

        MatchRule rule;
        if (ParseMatchRule(value, rule))
            g_cfg.games.push_back(rule);
        else
            CfgWarn(std::wstring(L"[Games] ") + key +
                    Tr(L": некорректное правило (ожидается process:, title: или class:), строка пропущена",
                       L": invalid rule (expected process:, title: or class:), the line is skipped"));
    }

    if (g_cfg.games.empty())
    {
        if (entries > 0)
            CfgWarn(Tr(L"[Games]: нет ни одного корректного правила, используется process:cs2.exe",
                       L"[Games]: no valid rules, process:cs2.exe is used"));
        MatchRule def;
        def.process = L"cs2.exe";
        g_cfg.games.push_back(def);
    }
}

static void CreateDefaultIniIfMissing()
{
    if (GetFileAttributesW(g_iniPath.c_str()) != INVALID_FILE_ATTRIBUTES)
        return;

    std::string text;
    for (const char* c = DefaultIniText; *c; ++c)
    {
        if (*c == '\n') text += '\r';
        text += *c;
    }

    HANDLE h = CreateFileW(g_iniPath.c_str(), GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;   // нет прав на запись — работаем со значениями по умолчанию

    DWORD written = 0;
    WriteFile(h, text.data(), (DWORD)text.size(), &written, NULL);
    CloseHandle(h);
}

static void LoadSettings()
{
    // Всегда начинаем со значений по умолчанию (функция вызывается и при перезагрузке настроек).
    g_cfg = Settings();
    for (int id = 0; id <= HOTKEY_COUNT; ++id)
        g_hotkeys[id] = HotkeyBinding();
    g_cfgWarnings.clear();

    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(NULL, exePath, MAX_PATH);
    g_iniPath = exePath;
    size_t slash = g_iniPath.find_last_of(L"\\/");
    g_iniPath = (slash == std::wstring::npos ? std::wstring() : g_iniPath.substr(0, slash + 1)) + IniFileName;

    CreateDefaultIniIfMissing();

    // [Crosshair]
    g_cfg.crosshairSize = (int)IniInt(L"Crosshair", L"Size", 5, 0, 500);
    g_cfg.gapSize       = (int)IniInt(L"Crosshair", L"Gap", 2, 0, 500);
    g_cfg.lineWidth     = (int)IniInt(L"Crosshair", L"Thickness", 1, 1, 50);

    std::wstring colorText = IniStr(L"Crosshair", L"Color");
    if (!colorText.empty())
    {
        COLORREF c;
        if (!ParseColor(colorText, c))
            CfgWarn(Tr(L"[Crosshair] Color: некорректный цвет, используется значение по умолчанию",
                       L"[Crosshair] Color: invalid color, the default is used"));
        else if (c == TransparentKey)
            CfgWarn(Tr(L"[Crosshair] Color: цвет FF00FF зарезервирован под прозрачность, используется значение по умолчанию",
                       L"[Crosshair] Color: FF00FF is reserved for transparency, the default is used"));
        else
            g_cfg.crosshairColor = c;
    }

    g_cfg.hideCrosshairWhenInactive = IniInt(L"Crosshair", L"HideWhenGameInactive", 1, 0, 1) != 0;

    // [Timing]
    g_cfg.spaceRepeatIntervalMs = (DWORD)IniInt(L"Timing", L"SpaceRepeatIntervalMs", 15, 1, 1000);
    g_cfg.antiAfkIntervalMs     = (DWORD)IniInt(L"Timing", L"AntiAfkIntervalMs", 10000, 100, 3600000);
    g_cfg.antiAfkHoldMs         = (DWORD)IniInt(L"Timing", L"AntiAfkHoldMs", 20, 1, 5000);
    g_cfg.statusDurationMs      = (DWORD)IniInt(L"Timing", L"StatusDurationMs", 2000, 100, 60000);
    g_cfg.coordsDurationMs      = (DWORD)IniInt(L"Timing", L"CoordsDurationMs", 2000, 100, 60000);

    // [Features]
    g_cfg.bunnyHopOnStart = IniInt(L"Features", L"BunnyHopOnStart", 1, 0, 1) != 0;

    // [Games]
    LoadGameRules();

    // [Hotkeys] + [HotkeysOnlyInGame]
    for (int id = 1; id <= HOTKEY_COUNT; ++id)
    {
        HotkeyBinding& b = g_hotkeys[id];
        std::wstring raw = IniStr(L"Hotkeys", HotkeyIniNames[id]);

        if (raw.empty() || !ParseHotkey(raw, b.mods, b.vk))
        {
            if (!raw.empty())
                CfgWarn(std::wstring(L"[Hotkeys] ") + HotkeyIniNames[id] +
                        Tr(L": некорректный бинд, используется значение по умолчанию",
                           L": invalid hotkey, the default is used"));
            raw = HotkeyDefaultText[id];
            ParseHotkey(raw, b.mods, b.vk);
        }
        b.text = raw;
        b.gameOnly = IniInt(L"HotkeysOnlyInGame", HotkeyIniNames[id], HotkeyDefaultGameOnly[id] ? 1 : 0, 0, 1) != 0;
    }

    // Передаём рабочим потокам актуальные значения.
    g_spaceIntervalMs.store(g_cfg.spaceRepeatIntervalMs);
    g_afkIntervalMs.store(g_cfg.antiAfkIntervalMs);
    g_afkHoldMs.store(g_cfg.antiAfkHoldMs);
}

// =============================================================================
//                              ОКНО ПРИЦЕЛА
// =============================================================================

LRESULT CALLBACK CrosshairWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_ERASEBKGND:
        return 1;

    case WM_DISPLAYCHANGE:
        // Смена разрешения: подгоняем окно прицела под новый размер экрана,
        // иначе прицел окажется не в центре.
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0,
                     GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
                     SWP_NOACTIVATE);
        return 0;

    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);

        RECT rc;
        GetClientRect(hwnd, &rc);

        HBRUSH hBrushKey = CreateSolidBrush(TransparentKey);
        FillRect(hdc, &rc, hBrushKey);
        DeleteObject(hBrushKey);

        int cx = (rc.right - rc.left) / 2;
        int cy = (rc.bottom - rc.top) / 2;

        HBRUSH hBrushLine = CreateSolidBrush(g_cfg.crosshairColor);

        const int lineWidth = g_cfg.lineWidth;
        const int gap = g_cfg.gapSize;
        const int size = g_cfg.crosshairSize;

        // Границы "центрального квадрата" толщиной lineWidth (правая/нижняя граница не включается).
        // Отступ gap отсчитывается от его краёв, поэтому прицел получается строго симметричным.
        int x0 = cx - lineWidth / 2;
        int x1 = x0 + lineWidth;
        int y0 = cy - lineWidth / 2;
        int y1 = y0 + lineWidth;

        RECT left   = { x0 - gap - size, y0, x0 - gap,        y1 };
        RECT right  = { x1 + gap,        y0, x1 + gap + size, y1 };
        RECT top    = { x0, y0 - gap - size, x1, y0 - gap };
        RECT bottom = { x0, y1 + gap,        x1, y1 + gap + size };

        FillRect(hdc, &left,   hBrushLine);
        FillRect(hdc, &right,  hBrushLine);
        FillRect(hdc, &top,    hBrushLine);
        FillRect(hdc, &bottom, hBrushLine);

        DeleteObject(hBrushLine);

        EndPaint(hwnd, &ps);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void CreateCrosshairWindowIfNeeded()
{
    if (g_hCrosshairWnd) return;

    const wchar_t* className = L"ProstoCoordsCrosshairClass";

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = CrosshairWndProc;
    wc.hInstance = g_hInst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = className;
    RegisterClassExW(&wc);

    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int screenH = GetSystemMetrics(SM_CYSCREEN);

    g_hCrosshairWnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        className,
        L"ProstoCoords Crosshair",
        WS_POPUP,
        0, 0, screenW, screenH,
        NULL, NULL, g_hInst, NULL);

    SetLayeredWindowAttributes(g_hCrosshairWnd, TransparentKey, 0, LWA_COLORKEY);
}

// Приводит окно прицела в соответствие с состоянием: прицел показан, если его включили
// биндом и (при включённой настройке HideWhenGameInactive) активно окно игры.
void ApplyCrosshairWindowState()
{
    bool show = !OffAll.load() &&
                g_crosshairVisible &&
                (!g_cfg.hideCrosshairWhenInactive || g_gameActive.load());

    if (show)
    {
        CreateCrosshairWindowIfNeeded();
        if (!g_hCrosshairWnd) return;

        if (!g_crosshairShown)
            ShowWindow(g_hCrosshairWnd, SW_SHOWNA);
        SetWindowPos(g_hCrosshairWnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        InvalidateRect(g_hCrosshairWnd, NULL, TRUE);
        g_crosshairShown = true;
    }
    else if (g_crosshairShown)
    {
        if (g_hCrosshairWnd)
            ShowWindow(g_hCrosshairWnd, SW_HIDE);
        g_crosshairShown = false;
    }
}

void SetCrosshairVisible(bool visible)
{
    g_crosshairVisible = visible;
    ApplyCrosshairWindowState();
}

void ToggleCrosshair()
{
    if (OffAll){
        return;
    }
    SetCrosshairVisible(!g_crosshairVisible);
}

// =============================================================================
//                                   АВТОБХОП
// =============================================================================

// Скан-код, а не только виртуальная клавиша: CS:GO берёт из WM_KEY* и код клавиши,
// и scan code в lParam. KEYEVENTF_SCANCODE даёт тот же пакет, что и реальная клавиша.
static WORD VirtualKeyToScan(WORD vk)
{
    return (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
}

void SendSyntheticKeyDown(WORD vk)
{
    INPUT input = {};
    input.type = INPUT_KEYBOARD;
    input.ki.wScan = VirtualKeyToScan(vk);
    if (input.ki.wScan != 0)
    {
        input.ki.dwFlags = KEYEVENTF_SCANCODE;
    }
    else
    {
        input.ki.wVk = vk;
        input.ki.dwFlags = 0;
    }
    SendInput(1, &input, sizeof(INPUT));
}

void SendSyntheticKeyUp(WORD vk)
{
    INPUT input = {};
    input.type = INPUT_KEYBOARD;
    input.ki.wScan = VirtualKeyToScan(vk);
    if (input.ki.wScan != 0)
    {
        input.ki.dwFlags = KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP;
    }
    else
    {
        input.ki.wVk = vk;
        input.ki.dwFlags = KEYEVENTF_KEYUP;
    }
    SendInput(1, &input, sizeof(INPUT));
}

// Интервал на пару щелчков (вверх и вниз). Между ними не меньше 8 мс,
// иначе Windows суммирует +120 и -120 в одно событие с нулевой дельтой.
static DWORD SpacePulseMs()
{
    DWORD v = g_spaceIntervalMs.load();
    if (v < 16) v = 16;
    if (v > 1000) v = 1000;
    return v;
}

static void SendSyntheticWheel(int delta)
{
    INPUT input = {};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = MOUSEEVENTF_WHEEL;
    input.mi.mouseData = (DWORD)delta;
    SendInput(1, &input, sizeof(INPUT));
}

static bool SleepWheelGap(DWORD ms, bool stopWhenReleased)
{
    DWORD start = GetTickCount();
    while (!g_spaceThreadQuit.load() && GetTickCount() - start < ms)
    {
        if (stopWhenReleased && !g_spaceThreadRun.load())
            return false;
        Sleep(1);
    }
    return !g_spaceThreadQuit.load();
}

// Пока зажат пробел, каждый интервал — отдельный щелчок вверх и отдельный вниз.
// Пробел в игру не отдаём: зажатый +jump глушит импульсы колёсика.
// Короткая прокрутка всё равно отправляет оба направления.
DWORD WINAPI SpaceRepeatThreadProc(LPVOID)
{
    unsigned doneGen = 0;

    while (WaitForSingleObject(g_hSpaceWakeEvent, INFINITE) == WAIT_OBJECT_0)
    {
        if (g_spaceThreadQuit.load())
            break;

        while (!g_spaceThreadQuit.load())
        {
            unsigned gen = g_spaceGeneration.load();
            if (!g_spaceThreadRun.load() && gen == doneGen)
                break;

            bool quickTap = !g_spaceThreadRun.load();
            DWORD pulse = SpacePulseMs();
            DWORD gap = pulse / 2;

            SendSyntheticWheel(WHEEL_DELTA);
            if (!SleepWheelGap(gap, false))
                break;
            SendSyntheticWheel(-WHEEL_DELTA);

            doneGen = g_spaceGeneration.load();
            if (g_spaceThreadQuit.load() || quickTap || !g_spaceThreadRun.load())
                break;

            if (!SleepWheelGap(gap, true))
                break;
        }
    }
    return 0;
}

// Неблокирующий запуск повтора (можно вызывать из хука).
void StartSpaceRepeat()
{
    if (g_spaceThreadRun.exchange(true)) return;
    if (g_hSpaceWakeEvent)
        SetEvent(g_hSpaceWakeEvent);
}

// Неблокирующая остановка повтора (можно вызывать из хука).
void StopSpaceRepeat()
{
    g_spaceThreadRun.store(false);
}

// Полное завершение рабочего потока (только при выходе из программы).
void ShutdownSpaceRepeatThread()
{
    g_spaceThreadRun.store(false);
    g_spaceThreadQuit.store(true);

    if (g_hSpaceWakeEvent)
        SetEvent(g_hSpaceWakeEvent);

    if (g_hSpaceThread)
    {
        WaitForThreadPumping(g_hSpaceThread, 500);
        CloseHandle(g_hSpaceThread);
        g_hSpaceThread = NULL;
    }
    if (g_hSpaceWakeEvent)
    {
        CloseHandle(g_hSpaceWakeEvent);
        g_hSpaceWakeEvent = NULL;
    }
}


// Разблокировка: Ctrl+Shift+F12 в любом окне.
// G+H+N+R убран: на многих клавиатурах эти четыре клавиши вместе не регистрируются
// (ghosting), а на рабочем столе GetForegroundWindow() часто возвращает NULL,
// и старая проверка считала, что стол не в фокусе.
static const DWORD UNLOCK_LCTRL  = 1u << 0;
static const DWORD UNLOCK_RCTRL  = 1u << 1;
static const DWORD UNLOCK_LSHIFT = 1u << 2;
static const DWORD UNLOCK_RSHIFT = 1u << 3;
static const DWORD UNLOCK_F12    = 1u << 4;

static DWORD UnlockChordBit(DWORD vk)
{
    switch (vk)
    {
    case VK_LCONTROL: return UNLOCK_LCTRL;
    case VK_RCONTROL: return UNLOCK_RCTRL;
    case VK_CONTROL:  return UNLOCK_LCTRL;
    case VK_LSHIFT:   return UNLOCK_LSHIFT;
    case VK_RSHIFT:   return UNLOCK_RSHIFT;
    case VK_SHIFT:    return UNLOCK_LSHIFT;
    case VK_F12:      return UNLOCK_F12;
    default:          return 0;
    }
}

static bool UnlockChordComplete(DWORD mask)
{
    return (mask & (UNLOCK_LCTRL | UNLOCK_RCTRL)) != 0 &&
           (mask & (UNLOCK_LSHIFT | UNLOCK_RSHIFT)) != 0 &&
           (mask & UNLOCK_F12) != 0;
}

// Состояние клавиш в хуке иногда теряет keyup (переключение окна, автоповтор).
// Тогда аккорд «залипает» и второе Ctrl+Shift+F12 уже не считается новым нажатием.
// Берём фактическое состояние клавиатуры и поверх него накладываем текущее событие:
// на момент хука GetAsyncKeyState ещё может не знать об этой клавише.
static DWORD UnlockMaskFromKeyboard(DWORD vk, bool down, bool up)
{
    DWORD mask = 0;
    if (GetAsyncKeyState(VK_LCONTROL) & 0x8000) mask |= UNLOCK_LCTRL;
    if (GetAsyncKeyState(VK_RCONTROL) & 0x8000) mask |= UNLOCK_RCTRL;
    if (GetAsyncKeyState(VK_LSHIFT) & 0x8000) mask |= UNLOCK_LSHIFT;
    if (GetAsyncKeyState(VK_RSHIFT) & 0x8000) mask |= UNLOCK_RSHIFT;
    if (GetAsyncKeyState(VK_F12) & 0x8000) mask |= UNLOCK_F12;

    DWORD bit = UnlockChordBit(vk);
    if (down) mask |= bit;
    else if (up) mask &= ~bit;
    return mask;
}

LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam)
{
    if (nCode == HC_ACTION)
    {
        KBDLLHOOKSTRUCT* kb = (KBDLLHOOKSTRUCT*)lParam;


        bool isInjected = (kb->flags & LLKHF_INJECTED) != 0;

        if (!isInjected)
        {
            // Ctrl+Shift+F12, порядок не важен. Второе нажатие блокирует функции навсегда.
            DWORD bit = UnlockChordBit(kb->vkCode);
            if (bit != 0 && g_featureStage.load() < 2)
            {
                bool down = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
                bool up = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);
                if (down || up)
                {
                    DWORD mask = UnlockMaskFromKeyboard(kb->vkCode, down, up);
                    DWORD prev = g_ghnrPressed.exchange(mask);
                    if (down &&
                        UnlockChordComplete(mask) &&
                        !UnlockChordComplete(prev) &&
                        !g_ghnrComboTriggered.exchange(true))
                    {
                        PostMessageW(g_hMainWnd, WM_GHNR_TOGGLE, 0, 0);
                    }
                    else if (!UnlockChordComplete(mask))
                    {
                        g_ghnrComboTriggered.store(false);
                    }
                }
            }

            if (kb->vkCode == VK_SPACE)
            {
                // Пока автобхоп активен, физический пробел в игру не отдаём.
                // Иначе CS:GO помечает его как уже зажатый (бит 30 lParam) и
                // выбрасывает все следующие KEYDOWN как автоповтор.
                if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)
                {
                    if (!g_spaceHeld.exchange(true))
                    {
                        bool enable = g_featuresUnlocked.load() && !OffAll &&
                                      g_spaceFeatureEnabled.load() && g_gameActive.load();
                        if (enable)
                        {
                            g_spaceGeneration.fetch_add(1);
                            g_spaceSwallow.store(true);
                            StartSpaceRepeat();
                        }
                        else
                        {
                            g_spaceSwallow.store(false);
                        }
                    }
                    if (g_spaceSwallow.load())
                        return 1;
                }
                else if (wParam == WM_KEYUP || wParam == WM_SYSKEYUP)
                {
                    g_spaceHeld.store(false);
                    StopSpaceRepeat();
                    if (g_spaceSwallow.exchange(false))
                        return 1;
                }
            }
        }
    }

    return CallNextHookEx(g_hKeyboardHook, nCode, wParam, lParam);
}

bool InstallSpaceRepeatHook()
{
    g_spaceThreadQuit.store(false);
    g_hSpaceWakeEvent = CreateEventW(NULL, FALSE, FALSE, NULL);   // auto-reset
    if (g_hSpaceWakeEvent)
        g_hSpaceThread = CreateThread(NULL, 0, SpaceRepeatThreadProc, NULL, 0, NULL);

    g_hKeyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, g_hInst, 0);

    return g_hKeyboardHook != NULL && g_hSpaceThread != NULL;
}

void RemoveSpaceRepeatHook()
{
    // Сначала снимаем хук, потом останавливаем поток.
    if (g_hKeyboardHook)
    {
        UnhookWindowsHookEx(g_hKeyboardHook);
        g_hKeyboardHook = NULL;
    }
    ShutdownSpaceRepeatThread();
}

// =============================================================================
//                    ОКНО ВСПЛЫВАЮЩИХ УВЕДОМЛЕНИЙ ВЫКЛ
// =============================================================================

LRESULT CALLBACK StatusWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);

        RECT rc;
        GetClientRect(hwnd, &rc);

        HBRUSH hBrushBg = CreateSolidBrush(RGB(20, 20, 20));
        FillRect(hdc, &rc, hBrushBg);
        DeleteObject(hBrushBg);

        SetTextColor(hdc, RGB(255, 255, 255));
        SetBkMode(hdc, TRANSPARENT);

        wchar_t* text = (wchar_t*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        if (text)
            DrawTextW(hdc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_TIMER:
        if (wParam == TIMER_HIDE_STATUS)
        {
            KillTimer(hwnd, TIMER_HIDE_STATUS);
            ShowWindow(hwnd, SW_HIDE);
        }
        return 0;

    case WM_DESTROY:
    {
        wchar_t* text = (wchar_t*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        delete[] text;
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void CreateStatusWindowIfNeeded()
{
    if (g_hStatusWnd) return;

    const wchar_t* className = L"ProstoCoordsStatusClass";

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = StatusWndProc;
    wc.hInstance = g_hInst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = className;
    RegisterClassExW(&wc);

    g_hStatusWnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        className,
        AppName,
        WS_POPUP | WS_BORDER,
        0, 0, 340, 34,
        NULL, NULL, g_hInst, NULL);
}

void ShowStatusMessage(const wchar_t* text)
{
    CreateStatusWindowIfNeeded();

    size_t len = wcslen(text) + 1;
    wchar_t* buf = new wchar_t[len];
    lstrcpynW(buf, text, (int)len);

    wchar_t* old = (wchar_t*)GetWindowLongPtrW(g_hStatusWnd, GWLP_USERDATA);
    delete[] old;
    SetWindowLongPtrW(g_hStatusWnd, GWLP_USERDATA, (LONG_PTR)buf);

    const int width = 340;
    const int height = 34;
    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int x = (screenW - width) / 2;
    int y = 40;

    SetWindowPos(g_hStatusWnd, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_hStatusWnd, NULL, TRUE);

    SetTimer(g_hStatusWnd, TIMER_HIDE_STATUS, g_cfg.statusDurationMs, NULL);
}


void ToggleSpaceAutoRepeatFeature()
{
    if (OffAll){
        return;
    }
    bool newState = !g_spaceFeatureEnabled.load();
    g_spaceFeatureEnabled.store(newState);

    if (!newState)
        StopSpaceRepeat();

    ShowStatusMessage(newState ? Tr(L"Колёсико для бхопа: ВКЛ", L"Wheel bhop: ON")
                               : Tr(L"Колёсико для бхопа: ВЫКЛ", L"Wheel bhop: OFF"));
}

// =============================================================================
//                                 АНТИАФК
// =============================================================================

DWORD WINAPI WAutoPressThreadProc(LPVOID param)
{
    HANDLE stopEvent = (HANDLE)param;

    while (true)
    {
        DWORD waitResult = WaitForSingleObject(stopEvent, g_afkIntervalMs.load());
        if (waitResult != WAIT_TIMEOUT)
            break;   // событие остановки (или ошибка)

        SendSyntheticKeyDown('W');
        Sleep(g_afkHoldMs.load());
        SendSyntheticKeyUp('W');
    }
    return 0;
}

bool StartWAutoPress()
{
    if (g_wAutoEnabled.load()) return true;

    g_hWStopEvent = CreateEventW(NULL, TRUE, FALSE, NULL); // manual-reset
    if (!g_hWStopEvent) return false;

    g_hWThread = CreateThread(NULL, 0, WAutoPressThreadProc, g_hWStopEvent, 0, NULL);
    if (!g_hWThread)
    {
        CloseHandle(g_hWStopEvent);
        g_hWStopEvent = NULL;
        return false;
    }

    g_wAutoEnabled.store(true);
    return true;
}

void StopWAutoPress()
{
    if (!g_wAutoEnabled.load()) return;

    g_wAutoEnabled.store(false);

    if (g_hWStopEvent)
        SetEvent(g_hWStopEvent);

    if (g_hWThread)
    {
        WaitForThreadPumping(g_hWThread, 500);
        CloseHandle(g_hWThread);
        g_hWThread = NULL;
    }

    if (g_hWStopEvent)
    {
        CloseHandle(g_hWStopEvent);
        g_hWStopEvent = NULL;
    }
}

void ToggleWAutoPress()
{
    if (OffAll){
        return;
    }
    if (g_wAutoEnabled.load())
    {
        StopWAutoPress();
        ShowStatusMessage(Tr(L"Автонажатие W: ВЫКЛ", L"W auto-press: OFF"));
    }
    else
    {
        if (StartWAutoPress())
            ShowStatusMessage(Tr(L"Автонажатие W: ВКЛ", L"W auto-press: ON"));
        else
            ShowStatusMessage(Tr(L"Автонажатие W: ошибка запуска", L"W auto-press: failed to start"));
    }
}

// =============================================================================
//           АКТИВНОЕ ОКНО ИГРЫ И РЕГИСТРАЦИЯ БИНДОВ
// =============================================================================

// Сопоставление с подстановками: * — любая последовательность символов, ? — один символ.
// Регистр не важен.
static bool WildcardMatch(const wchar_t* pat, const wchar_t* str)
{
    const wchar_t* star = NULL;
    const wchar_t* starStr = NULL;

    while (*str)
    {
        if (*pat == L'?' || (*pat != L'*' && towlower(*pat) == towlower(*str)))
        {
            ++pat; ++str;
        }
        else if (*pat == L'*')
        {
            star = pat++;
            starStr = str;
        }
        else if (star)
        {
            pat = star + 1;
            str = ++starStr;
        }
        else
        {
            return false;
        }
    }
    while (*pat == L'*') ++pat;
    return *pat == 0;
}

// Имя exe-файла процесса, которому принадлежит окно. Имя берётся из списка процессов
// системы (снимок Toolhelp), дескриптор самого процесса не открывается.
// Результат кэшируется по PID, чтобы не строить снимок при каждой проверке.
static std::wstring GetWindowProcessName(HWND hwnd)
{
    static DWORD cachedPid = 0;
    static std::wstring cachedName;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0) return std::wstring();
    if (pid == cachedPid) return cachedName;

    std::wstring name;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE)
    {
        PROCESSENTRY32W pe = {};
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe))
        {
            do
            {
                if (pe.th32ProcessID == pid) { name = pe.szExeFile; break; }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }

    if (!name.empty())      // пустой результат не кэшируем — попробуем ещё раз при следующей проверке
    {
        cachedPid = pid;
        cachedName = name;
    }
    return name;
}

// Подходит ли окно хотя бы под одно правило из раздела [Games].
static bool IsGameWindow(HWND hwnd)
{
    if (!hwnd) return false;

    wchar_t title[256] = {};
    wchar_t cls[256] = {};
    GetWindowTextW(hwnd, title, 256);
    GetClassNameW(hwnd, cls, 256);

    bool processLoaded = false;
    std::wstring processName;

    for (size_t i = 0; i < g_cfg.games.size(); ++i)
    {
        const MatchRule& rule = g_cfg.games[i];

        if (!rule.title.empty() && !WildcardMatch(rule.title.c_str(), title)) continue;
        if (!rule.windowClass.empty() && !WildcardMatch(rule.windowClass.c_str(), cls)) continue;
        if (!rule.process.empty())
        {
            if (!processLoaded)
            {
                processName = GetWindowProcessName(hwnd);
                processLoaded = true;
            }
            if (processName.empty() || !WildcardMatch(rule.process.c_str(), processName.c_str())) continue;
        }
        return true;
    }
    return false;
}

static void RegisterBinding(int id, std::wstring* failedOut)
{
    HotkeyBinding& b = g_hotkeys[id];
    if (b.registered) return;

    if (RegisterHotKey(g_hMainWnd, id, b.mods | MOD_NOREPEAT, b.vk))
    {
        b.registered = true;
        return;
    }

    // Не удалось (бинд занят другой программой).
    if (failedOut)
    {
        if (!failedOut->empty()) *failedOut += L", ";
        *failedOut += b.text;
        b.failNotified = true;
    }
    else if (!b.failNotified)
    {
        b.failNotified = true;
        ShowStatusMessage((std::wstring(Tr(L"Не удалось занять бинд: ", L"Failed to register hotkey: ")) + b.text).c_str());
    }
}

static void UnregisterBinding(int id)
{
    HotkeyBinding& b = g_hotkeys[id];
    if (!b.registered) return;

    UnregisterHotKey(g_hMainWnd, id);
    b.registered = false;
}

// Приводит набор зарегистрированных биндов в соответствие с тем, активна ли игра:
// "игровые" бинды существуют в системе только пока активно окно игры,
// в остальное время сочетания доступны другим программам.
static void UpdateHotkeys(std::wstring* failedOut = NULL)
{
    bool gameActive = g_gameActive.load();
    bool unlocked = g_featuresUnlocked.load() && !OffAll;
    for (int id = 1; id <= HOTKEY_COUNT; ++id)
    {
        // Insert (координаты) остаётся доступен всегда; остальные бинды — только после Ctrl+Shift+F12.
        if (id != HOTKEY_COORDS && !unlocked)
        {
            UnregisterBinding(id);
            continue;
        }
        if (id == HOTKEY_COORDS || !g_hotkeys[id].gameOnly || gameActive)
            RegisterBinding(id, failedOut);
        else
            UnregisterBinding(id);
    }
}

static void UnregisterAllHotkeys()
{
    for (int id = 1; id <= HOTKEY_COUNT; ++id)
        UnregisterBinding(id);
}

static void RefreshGameActive(HWND foreground)
{
    bool active = IsGameWindow(foreground);
    if (g_gameActive.exchange(active) == active) return;

    if (!active)
    {
        // Игра потеряла фокус — прекращаем автоповтор. Физический пробел
        // хук отпустит сам, иначе повторные KEYDOWN выглядят как новое нажатие.
        StopSpaceRepeat();
    }
    UpdateHotkeys();
    ApplyCrosshairWindowState();   // прицел скрывается/появляется вместе с окном игры
}

static void CALLBACK ForegroundWinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG, LONG, DWORD, DWORD)
{
    if (event == EVENT_SYSTEM_FOREGROUND)
        RefreshGameActive(hwnd);
}

// Собирает текст о проблемах (ошибки в ini, занятые бинды, сбой хука).
// Возвращает пустую строку, если проблем нет.
static std::wstring BuildProblemsText(const std::wstring& failedHotkeys, bool hookFailed)
{
    std::wstring problems = g_cfgWarnings;

    if (!failedHotkeys.empty())
    {
        problems += L"\n- ";
        problems += Tr(L"Не удалось занять бинды (возможно, они уже используются другой программой): ",
                       L"Failed to register hotkeys (they may be in use by another program): ");
        problems += failedHotkeys;
    }
    if (hookFailed)
    {
        problems += L"\n- ";
        problems += Tr(L"Не удалось запустить автобхоп (хук клавиатуры). Остальные функции продолжат работать.",
                       L"Failed to start the bunny hop feature (keyboard hook). Other features will keep working.");
    }

    if (problems.empty()) return std::wstring();
    return std::wstring(Tr(L"Обнаружены проблемы:", L"Problems detected:")) + problems;
}

// Перечитывает ProstoCoords.ini без перезапуска программы.
// Состояние функций (баннихоп вкл/выкл, прицел, антиафк, общее выключение) не сбрасывается;
// параметр BunnyHopOnStart применяется только при запуске.
static void ReloadSettings()
{
    UnregisterAllHotkeys();
    LoadSettings();

    // Заголовок окна игры мог измениться — проверяем активное окно заново.
    bool active = IsGameWindow(GetForegroundWindow());
    if (g_gameActive.exchange(active) && !active)
        StopSpaceRepeat();

    std::wstring failedHotkeys;
    UpdateHotkeys(&failedHotkeys);
    ApplyCrosshairWindowState();   // новые размер/цвет/режим скрытия прицела

    std::wstring problems = BuildProblemsText(failedHotkeys, false);
    if (!problems.empty())
        MessageBoxW(NULL, problems.c_str(), AppName, MB_OK | MB_ICONWARNING);
    else
        ShowStatusMessage(Tr(L"Настройки перезагружены", L"Settings reloaded"));
}

// Открывает ProstoCoords.ini в программе, привязанной к .ini (обычно Блокнот).
static void OpenSettingsFile()
{
    if (GetFileAttributesW(g_iniPath.c_str()) == INVALID_FILE_ATTRIBUTES)
        CreateDefaultIniIfMissing();

    if (GetFileAttributesW(g_iniPath.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        std::wstring text = Tr(L"Файл настроек не найден и не может быть создан:\n",
                               L"The settings file was not found and cannot be created:\n");
        text += g_iniPath;
        MessageBoxW(NULL, text.c_str(), AppName, MB_OK | MB_ICONWARNING);
        return;
    }

    HINSTANCE r = ShellExecuteW(NULL, L"open", g_iniPath.c_str(), NULL, NULL, SW_SHOWNORMAL);
    if ((INT_PTR)r <= 32)
    {
        // Нет программы, привязанной к .ini — открываем в Блокноте.
        std::wstring args = L"\"" + g_iniPath + L"\"";
        ShellExecuteW(NULL, L"open", L"notepad.exe", args.c_str(), NULL, SW_SHOWNORMAL);
    }
}

// =============================================================================
//                    ОКНО НАСТРОЕК (все параметры ProstoCoords.ini)
// =============================================================================

enum {
    IDC_SET_SIZE = 3101,
    IDC_SET_GAP,
    IDC_SET_THICK,
    IDC_SET_COLOR,
    IDC_SET_COLOR_BTN,
    IDC_SET_HIDE,
    IDC_SET_WHEEL,
    IDC_SET_AFK_INT,
    IDC_SET_AFK_HOLD,
    IDC_SET_STATUS,
    IDC_SET_COORDS,
    IDC_SET_BHOP_START,
    IDC_SET_GAMES,
    IDC_SET_HK_CROSS,
    IDC_SET_HK_CROSS_ONLY,
    IDC_SET_HK_COORDS,
    IDC_SET_HK_COORDS_ONLY,
    IDC_SET_HK_BHOP,
    IDC_SET_HK_BHOP_ONLY,
    IDC_SET_HK_AFK,
    IDC_SET_HK_AFK_ONLY
};

static HWND g_hSettingsScroll = NULL;
static HWND g_hSettingsBody = NULL;
static HFONT g_hSettingsFont = NULL;
static int g_settingsScroll = 0;
static int g_settingsContentH = 0;
static WNDPROC g_settingsEditProc = NULL;

static std::wstring FormatColorText(COLORREF c)
{
    static const wchar_t* hex = L"0123456789ABCDEF";
    std::wstring s = L"#";
    BYTE ch[3] = { GetRValue(c), GetGValue(c), GetBValue(c) };
    for (int i = 0; i < 3; ++i)
    {
        s += hex[ch[i] >> 4];
        s += hex[ch[i] & 0x0F];
    }
    return s;
}

static std::wstring FormatMatchRule(const MatchRule& rule)
{
    std::wstring s;
    if (!rule.process.empty())
        s += L"process:" + rule.process;
    if (!rule.title.empty())
    {
        if (!s.empty()) s += L"; ";
        s += L"title:" + rule.title;
    }
    if (!rule.windowClass.empty())
    {
        if (!s.empty()) s += L"; ";
        s += L"class:" + rule.windowClass;
    }
    return s;
}

static void SetCtlFont(HWND hwnd)
{
    SendMessageW(hwnd, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
}

static HWND SetAddLabel(const wchar_t* text, int x, int y, int w)
{
    HWND h = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE,
                              x, y, w, 18, g_hSettingsBody, NULL, g_hInst, NULL);
    SetCtlFont(h);
    return h;
}

static LRESULT CALLBACK SettingsEditProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_MOUSEWHEEL && g_hSettingsScroll)
        return SendMessageW(g_hSettingsScroll, msg, wParam, lParam);
    return CallWindowProcW(g_settingsEditProc, hwnd, msg, wParam, lParam);
}

static HWND SetAddEdit(int id, int x, int y, int w, const std::wstring& text, DWORD extra)
{
    HWND h = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", text.c_str(),
                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extra,
                              x, y, w, 22, g_hSettingsBody, (HMENU)(INT_PTR)id, g_hInst, NULL);
    SetCtlFont(h);
    SendMessageW(h, EM_SETLIMITTEXT, extra & ES_MULTILINE ? 8000 : 64, 0);
    if (!(extra & ES_MULTILINE) && !g_settingsEditProc)
        g_settingsEditProc = (WNDPROC)GetWindowLongPtrW(h, GWLP_WNDPROC);
    if (!(extra & ES_MULTILINE) && g_settingsEditProc)
        SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)SettingsEditProc);
    return h;
}

static HWND SetAddCheck(int id, const wchar_t* text, int x, int y, int w, bool checked)
{
    HWND h = CreateWindowExW(0, L"BUTTON", text,
                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                              x, y, w, 22, g_hSettingsBody, (HMENU)(INT_PTR)id, g_hInst, NULL);
    SetCtlFont(h);
    SendMessageW(h, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
    return h;
}

static void SettingsApplyScroll(HWND scrollWnd)
{
    RECT rc;
    GetClientRect(scrollWnd, &rc);
    int view = rc.bottom;
    if (view < 1) view = 1;
    int maxPos = g_settingsContentH - view;
    if (maxPos < 0) maxPos = 0;
    if (g_settingsScroll > maxPos) g_settingsScroll = maxPos;
    if (g_settingsScroll < 0) g_settingsScroll = 0;

    if (g_hSettingsBody)
        SetWindowPos(g_hSettingsBody, NULL, 0, -g_settingsScroll, rc.right, g_settingsContentH,
                     SWP_NOZORDER | SWP_NOACTIVATE);

    SCROLLINFO si = {};
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = g_settingsContentH > 0 ? g_settingsContentH - 1 : 0;
    si.nPage = (UINT)view;
    si.nPos = g_settingsScroll;
    SetScrollInfo(scrollWnd, SB_VERT, &si, TRUE);
}

static void SettingsScrollBy(HWND scrollWnd, int dy)
{
    g_settingsScroll += dy;
    SettingsApplyScroll(scrollWnd);
}

static bool ReadBoundedInt(HWND edit, long lo, long hi, long& out)
{
    wchar_t buf[64] = {};
    GetWindowTextW(edit, buf, 64);
    std::wstring raw = TrimW(buf);
    if (raw.empty()) return false;
    wchar_t* end = NULL;
    long v = wcstol(raw.c_str(), &end, 10);
    if (end == raw.c_str() || *end != 0) return false;
    if (v < lo || v > hi) return false;
    out = v;
    return true;
}

static std::vector<std::wstring> SplitNonEmptyLines(std::wstring text)
{
    for (size_t i = 0; i < text.size(); ++i)
        if (text[i] == L'\r') text[i] = L'\n';

    std::vector<std::wstring> lines;
    size_t start = 0;
    for (size_t i = 0; i <= text.size(); ++i)
    {
        if (i == text.size() || text[i] == L'\n')
        {
            std::wstring line = TrimW(text.substr(start, i - start));
            if (!line.empty() && line[0] != L';')
                lines.push_back(line);
            start = i + 1;
        }
    }
    return lines;
}

static bool WriteIniString(const wchar_t* section, const wchar_t* key, const std::wstring& value)
{
    return WritePrivateProfileStringW(section, key, value.c_str(), g_iniPath.c_str()) != FALSE;
}

static void DeleteSectionKeys(const wchar_t* section)
{
    std::vector<wchar_t> buf(32768, 0);
    DWORD n = GetPrivateProfileSectionW(section, buf.data(), (DWORD)buf.size(), g_iniPath.c_str());
    if (n == 0) return;

    std::vector<std::wstring> keys;
    for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1)
    {
        std::wstring entry = p;
        size_t eq = entry.find(L'=');
        if (eq == std::wstring::npos) continue;
        std::wstring key = TrimW(entry.substr(0, eq));
        if (!key.empty()) keys.push_back(key);
    }
    for (size_t i = 0; i < keys.size(); ++i)
        WritePrivateProfileStringW(section, keys[i].c_str(), NULL, g_iniPath.c_str());
}

static void SettingsSay(HWND hwnd, const wchar_t* text)
{
    MessageBoxW(hwnd, text, AppName, MB_OK | MB_ICONWARNING);
}

// Проверяет поля и записывает их в ini. Память обновляет потом ReloadSettings.
static bool WriteSettingsFromUi(HWND hwnd)
{
    long size = 0, gap = 0, thick = 0;
    long wheel = 0, afkInt = 0, afkHold = 0, statusMs = 0, coordsMs = 0;

    struct IntField { int id; long lo; long hi; long* out; const wchar_t* ru; const wchar_t* en; };
    IntField ints[] = {
        { IDC_SET_SIZE,     0, 500,      &size,     L"Длина луча: число от 0 до 500.", L"Arm length: a number from 0 to 500." },
        { IDC_SET_GAP,      0, 500,      &gap,      L"Отступ: число от 0 до 500.", L"Gap: a number from 0 to 500." },
        { IDC_SET_THICK,    1, 50,       &thick,    L"Толщина: число от 1 до 50.", L"Thickness: a number from 1 to 50." },
        { IDC_SET_WHEEL,    1, 1000,     &wheel,    L"Интервал колёсика: число от 1 до 1000.", L"Wheel interval: a number from 1 to 1000." },
        { IDC_SET_AFK_INT,  100, 3600000,&afkInt,   L"Пауза антиафк: число от 100 до 3600000.", L"Anti-AFK pause: a number from 100 to 3600000." },
        { IDC_SET_AFK_HOLD, 1, 5000,     &afkHold,  L"Удержание W: число от 1 до 5000.", L"W hold: a number from 1 to 5000." },
        { IDC_SET_STATUS,   100, 60000,  &statusMs, L"Уведомление: число от 100 до 60000.", L"Notification: a number from 100 to 60000." },
        { IDC_SET_COORDS,   100, 60000,  &coordsMs, L"Координаты: число от 100 до 60000.", L"Coordinates: a number from 100 to 60000." },
    };
    for (size_t i = 0; i < sizeof(ints) / sizeof(ints[0]); ++i)
    {
        if (!ReadBoundedInt(GetDlgItem(g_hSettingsBody, ints[i].id), ints[i].lo, ints[i].hi, *ints[i].out))
        {
            SettingsSay(hwnd, Tr(ints[i].ru, ints[i].en));
            return false;
        }
    }

    wchar_t colorBuf[64] = {};
    GetWindowTextW(GetDlgItem(g_hSettingsBody, IDC_SET_COLOR), colorBuf, 64);
    COLORREF color = 0;
    if (!ParseColor(colorBuf, color) || color == TransparentKey)
    {
        SettingsSay(hwnd, Tr(L"Цвет: #RRGGBB или R,G,B. Пурпурный FF00FF занят.",
                              L"Color: #RRGGBB or R,G,B. Magenta FF00FF is reserved."));
        return false;
    }

    wchar_t gamesBuf[8192] = {};
    GetWindowTextW(GetDlgItem(g_hSettingsBody, IDC_SET_GAMES), gamesBuf, 8192);
    std::vector<std::wstring> gameLines = SplitNonEmptyLines(gamesBuf);
    std::vector<MatchRule> rules;
    for (size_t i = 0; i < gameLines.size(); ++i)
    {
        MatchRule rule;
        if (!ParseMatchRule(gameLines[i], rule))
        {
            std::wstring msg = Tr(L"Некорректное правило игры:\n", L"Invalid game rule:\n");
            msg += gameLines[i];
            SettingsSay(hwnd, msg.c_str());
            return false;
        }
        rules.push_back(rule);
    }
    if (rules.empty())
    {
        SettingsSay(hwnd, Tr(L"Нужна хотя бы одна игра: process:cs2.exe",
                              L"At least one game is required: process:cs2.exe"));
        return false;
    }

    struct HkField { int edit; int check; int id; };
    HkField hks[] = {
        { IDC_SET_HK_CROSS, IDC_SET_HK_CROSS_ONLY, HOTKEY_CROSSHAIR },
        { IDC_SET_HK_COORDS, IDC_SET_HK_COORDS_ONLY, HOTKEY_COORDS },
        { IDC_SET_HK_BHOP, IDC_SET_HK_BHOP_ONLY, HOTKEY_TOGGLE_SPACE },
        { IDC_SET_HK_AFK, IDC_SET_HK_AFK_ONLY, HOTKEY_TOGGLE_W },
    };
    std::wstring hkText[HOTKEY_COUNT + 1];
    bool hkGame[HOTKEY_COUNT + 1] = {};
    for (size_t i = 0; i < sizeof(hks) / sizeof(hks[0]); ++i)
    {
        wchar_t buf[128] = {};
        GetWindowTextW(GetDlgItem(g_hSettingsBody, hks[i].edit), buf, 128);
        std::wstring text = TrimW(buf);
        UINT mods = 0, vk = 0;
        if (!ParseHotkey(text, mods, vk))
        {
            std::wstring msg = Tr(L"Некорректный бинд: ", L"Invalid hotkey: ");
            msg += text.empty() ? HotkeyIniNames[hks[i].id] : text.c_str();
            SettingsSay(hwnd, msg.c_str());
            return false;
        }
        hkText[hks[i].id] = text;
        hkGame[hks[i].id] = SendMessageW(GetDlgItem(g_hSettingsBody, hks[i].check), BM_GETCHECK, 0, 0) == BST_CHECKED;
    }

    CreateDefaultIniIfMissing();
    bool hide = SendMessageW(GetDlgItem(g_hSettingsBody, IDC_SET_HIDE), BM_GETCHECK, 0, 0) == BST_CHECKED;
    bool bhopStart = SendMessageW(GetDlgItem(g_hSettingsBody, IDC_SET_BHOP_START), BM_GETCHECK, 0, 0) == BST_CHECKED;

    bool ok = true;
    ok = WriteIniString(L"Crosshair", L"Size", std::to_wstring((long long)size)) && ok;
    ok = WriteIniString(L"Crosshair", L"Gap", std::to_wstring((long long)gap)) && ok;
    ok = WriteIniString(L"Crosshair", L"Thickness", std::to_wstring((long long)thick)) && ok;
    ok = WriteIniString(L"Crosshair", L"Color", FormatColorText(color)) && ok;
    ok = WriteIniString(L"Crosshair", L"HideWhenGameInactive", hide ? L"1" : L"0") && ok;
    ok = WriteIniString(L"Timing", L"SpaceRepeatIntervalMs", std::to_wstring((long long)wheel)) && ok;
    ok = WriteIniString(L"Timing", L"AntiAfkIntervalMs", std::to_wstring((long long)afkInt)) && ok;
    ok = WriteIniString(L"Timing", L"AntiAfkHoldMs", std::to_wstring((long long)afkHold)) && ok;
    ok = WriteIniString(L"Timing", L"StatusDurationMs", std::to_wstring((long long)statusMs)) && ok;
    ok = WriteIniString(L"Timing", L"CoordsDurationMs", std::to_wstring((long long)coordsMs)) && ok;
    ok = WriteIniString(L"Features", L"BunnyHopOnStart", bhopStart ? L"1" : L"0") && ok;

    DeleteSectionKeys(L"Games");
    for (size_t i = 0; i < rules.size(); ++i)
    {
        std::wstring key = L"Game" + std::to_wstring((long long)i + 1);
        ok = WriteIniString(L"Games", key.c_str(), FormatMatchRule(rules[i])) && ok;
    }

    for (size_t i = 0; i < sizeof(hks) / sizeof(hks[0]); ++i)
    {
        int id = hks[i].id;
        ok = WriteIniString(L"Hotkeys", HotkeyIniNames[id], hkText[id]) && ok;
        ok = WriteIniString(L"HotkeysOnlyInGame", HotkeyIniNames[id], hkGame[id] ? L"1" : L"0") && ok;
    }

    WritePrivateProfileStringW(NULL, NULL, NULL, g_iniPath.c_str());
    if (!ok)
    {
        SettingsSay(hwnd, Tr(L"Не удалось записать файл настроек.",
                              L"Could not write the settings file."));
        return false;
    }
    return true;
}

static void PickSettingsColor(HWND owner)
{
    wchar_t buf[64] = {};
    HWND edit = GetDlgItem(g_hSettingsBody, IDC_SET_COLOR);
    GetWindowTextW(edit, buf, 64);
    COLORREF current = RGB(255, 210, 0);
    ParseColor(buf, current);

    COLORREF custom[16] = {};
    for (int i = 0; i < 16; ++i) custom[i] = RGB(255, 255, 255);

    CHOOSECOLORW cc = {};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = owner;
    cc.rgbResult = current;
    cc.lpCustColors = custom;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;

    HMODULE lib = LoadLibraryW(L"comdlg32.dll");
    if (!lib) return;
    typedef BOOL (WINAPI* ChooseColorFn)(LPCHOOSECOLORW);
    ChooseColorFn fn = (ChooseColorFn)GetProcAddress(lib, "ChooseColorW");
    if (fn && fn(&cc))
    {
        if (cc.rgbResult == TransparentKey)
            SettingsSay(owner, Tr(L"Пурпурный FF00FF занят под прозрачность прицела.",
                                   L"Magenta FF00FF is reserved for crosshair transparency."));
        else
            SetWindowTextW(edit, FormatColorText(cc.rgbResult).c_str());
    }
    FreeLibrary(lib);
}

static void BuildSettingsBody()
{
    const int lx = 12;
    const int ex = 230;
    const int ew = 150;
    int y = 8;

    std::wstring games;
    for (size_t i = 0; i < g_cfg.games.size(); ++i)
    {
        if (i) games += L"\r\n";
        games += FormatMatchRule(g_cfg.games[i]);
    }

    SetAddLabel(Tr(L"Прицел", L"Crosshair"), lx, y, 400); y += 24;
    SetAddLabel(Tr(L"Длина луча (0–500)", L"Arm length (0–500)"), lx, y + 2, 210);
    SetAddEdit(IDC_SET_SIZE, ex, y, 80, std::to_wstring((long long)g_cfg.crosshairSize), ES_NUMBER);
    y += 28;
    SetAddLabel(Tr(L"Отступ (0–500)", L"Gap (0–500)"), lx, y + 2, 210);
    SetAddEdit(IDC_SET_GAP, ex, y, 80, std::to_wstring((long long)g_cfg.gapSize), ES_NUMBER);
    y += 28;
    SetAddLabel(Tr(L"Толщина (1–50)", L"Thickness (1–50)"), lx, y + 2, 210);
    SetAddEdit(IDC_SET_THICK, ex, y, 80, std::to_wstring((long long)g_cfg.lineWidth), ES_NUMBER);
    y += 28;
    SetAddLabel(Tr(L"Цвет (#RRGGBB)", L"Color (#RRGGBB)"), lx, y + 2, 210);
    SetAddEdit(IDC_SET_COLOR, ex, y, 100, FormatColorText(g_cfg.crosshairColor), 0);
    HWND colorBtn = CreateWindowExW(0, L"BUTTON", L"...",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                     ex + 108, y, 28, 22, g_hSettingsBody,
                                     (HMENU)(INT_PTR)IDC_SET_COLOR_BTN, g_hInst, NULL);
    SetCtlFont(colorBtn);
    y += 28;
    SetAddCheck(IDC_SET_HIDE, Tr(L"Скрывать, когда игра не активна", L"Hide while the game is inactive"),
                lx, y, 360, g_cfg.hideCrosshairWhenInactive);
    y += 32;

    SetAddLabel(Tr(L"Тайминги, мс", L"Timing, ms"), lx, y, 400); y += 24;
    SetAddLabel(Tr(L"Интервал колёсика (1–1000)", L"Wheel interval (1–1000)"), lx, y + 2, 210);
    SetAddEdit(IDC_SET_WHEEL, ex, y, ew, std::to_wstring((long long)g_cfg.spaceRepeatIntervalMs), ES_NUMBER);
    y += 28;
    SetAddLabel(Tr(L"Пауза антиафк (100–3600000)", L"Anti-AFK pause (100–3600000)"), lx, y + 2, 210);
    SetAddEdit(IDC_SET_AFK_INT, ex, y, ew, std::to_wstring((long long)g_cfg.antiAfkIntervalMs), ES_NUMBER);
    y += 28;
    SetAddLabel(Tr(L"Удержание W (1–5000)", L"W hold (1–5000)"), lx, y + 2, 210);
    SetAddEdit(IDC_SET_AFK_HOLD, ex, y, ew, std::to_wstring((long long)g_cfg.antiAfkHoldMs), ES_NUMBER);
    y += 28;
    SetAddLabel(Tr(L"Уведомление (100–60000)", L"Notification (100–60000)"), lx, y + 2, 210);
    SetAddEdit(IDC_SET_STATUS, ex, y, ew, std::to_wstring((long long)g_cfg.statusDurationMs), ES_NUMBER);
    y += 28;
    SetAddLabel(Tr(L"Координаты (100–60000)", L"Coordinates (100–60000)"), lx, y + 2, 210);
    SetAddEdit(IDC_SET_COORDS, ex, y, ew, std::to_wstring((long long)g_cfg.coordsDurationMs), ES_NUMBER);
    y += 32;

    SetAddCheck(IDC_SET_BHOP_START,
                Tr(L"Баннихоп включён при запуске", L"Bunny hop on at startup"),
                lx, y, 420, g_cfg.bunnyHopOnStart);
    y += 20;
    SetAddLabel(Tr(L"Применяется при следующем запуске, не при сохранении.",
                    L"Applied on the next start, not when you save."),
                lx, y, 460);
    y += 28;

    SetAddLabel(Tr(L"Игры — одна строка, одно правило", L"Games — one rule per line"), lx, y, 460);
    y += 20;
    SetAddLabel(Tr(L"process:имя.exe    title:заголовок    class:класс    через ;",
                    L"process:name.exe    title:title    class:class    joined by ;"),
                lx, y, 460);
    y += 20;
    HWND gamesEdit = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", games.c_str(),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
        lx, y, 456, 88, g_hSettingsBody, (HMENU)(INT_PTR)IDC_SET_GAMES, g_hInst, NULL);
    SetCtlFont(gamesEdit);
    SendMessageW(gamesEdit, EM_SETLIMITTEXT, 8000, 0);
    y += 100;

    SetAddLabel(Tr(L"Бинды — Ctrl, Alt, Shift, Win и клавиша",
                    L"Hotkeys — Ctrl, Alt, Shift, Win and a key"), lx, y, 460);
    y += 24;

    struct HkRow { int edit; int check; int id; const wchar_t* ru; const wchar_t* en; };
    HkRow rows[] = {
        { IDC_SET_HK_CROSS, IDC_SET_HK_CROSS_ONLY, HOTKEY_CROSSHAIR, L"Прицел", L"Crosshair" },
        { IDC_SET_HK_COORDS, IDC_SET_HK_COORDS_ONLY, HOTKEY_COORDS, L"Координаты", L"Coordinates" },
        { IDC_SET_HK_BHOP, IDC_SET_HK_BHOP_ONLY, HOTKEY_TOGGLE_SPACE, L"Баннихоп", L"Bunny hop" },
        { IDC_SET_HK_AFK, IDC_SET_HK_AFK_ONLY, HOTKEY_TOGGLE_W, L"Антиафк", L"Anti-AFK" },
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        SetAddLabel(Tr(rows[i].ru, rows[i].en), lx, y + 2, 100);
        SetAddEdit(rows[i].edit, 116, y, 160, g_hotkeys[rows[i].id].text, 0);
        SetAddCheck(rows[i].check, Tr(L"только в игре", L"in game only"),
                    286, y, 180, g_hotkeys[rows[i].id].gameOnly);
        y += 28;
    }

    g_settingsContentH = y + 8;
}

LRESULT CALLBACK SettingsScrollProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_SIZE:
        SettingsApplyScroll(hwnd);
        return 0;
    case WM_VSCROLL:
    {
        SCROLLINFO si = {};
        si.cbSize = sizeof(si);
        si.fMask = SIF_ALL;
        GetScrollInfo(hwnd, SB_VERT, &si);
        int pos = si.nPos;
        switch (LOWORD(wParam))
        {
        case SB_LINEUP: pos -= 24; break;
        case SB_LINEDOWN: pos += 24; break;
        case SB_PAGEUP: pos -= (int)si.nPage; break;
        case SB_PAGEDOWN: pos += (int)si.nPage; break;
        case SB_THUMBTRACK: pos = si.nTrackPos; break;
        default: break;
        }
        g_settingsScroll = pos;
        SettingsApplyScroll(hwnd);
        return 0;
    }
    case WM_MOUSEWHEEL:
        SettingsScrollBy(hwnd, ((short)HIWORD(wParam)) > 0 ? -48 : 48);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK SettingsBodyProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_COMMAND:
    case WM_MOUSEWHEEL:
        if (g_hSettingsWnd)
            return SendMessageW(g_hSettingsWnd, msg, wParam, lParam);
        break;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        SetBkMode((HDC)wParam, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK SettingsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        g_settingsScroll = 0;
        RECT rc;
        GetClientRect(hwnd, &rc);
        int bar = 48;
        g_hSettingsScroll = CreateWindowExW(
            WS_EX_CONTROLPARENT, L"ProstoCoordsSettingsScroll", L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_CLIPCHILDREN,
            0, 0, rc.right, rc.bottom - bar, hwnd, NULL, g_hInst, NULL);
        g_hSettingsBody = CreateWindowExW(
            WS_EX_CONTROLPARENT, L"ProstoCoordsSettingsBody", L"",
            WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
            0, 0, rc.right, 10, g_hSettingsScroll, NULL, g_hInst, NULL);
        BuildSettingsBody();
        HWND save = CreateWindowExW(0, L"BUTTON", Tr(L"Сохранить", L"Save"),
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                     0, 0, 120, 28, hwnd, (HMENU)(INT_PTR)IDOK, g_hInst, NULL);
        HWND cancel = CreateWindowExW(0, L"BUTTON", Tr(L"Отмена", L"Cancel"),
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                       0, 0, 120, 28, hwnd, (HMENU)(INT_PTR)IDCANCEL, g_hInst, NULL);
        SetCtlFont(save);
        SetCtlFont(cancel);
        SettingsApplyScroll(g_hSettingsScroll);
        return 0;
    }
    case WM_SIZE:
    {
        int bar = 48;
        int w = LOWORD(lParam);
        int h = HIWORD(lParam);
        if (g_hSettingsScroll)
            SetWindowPos(g_hSettingsScroll, NULL, 0, 0, w, h - bar, SWP_NOZORDER);
        HWND save = GetDlgItem(hwnd, IDOK);
        HWND cancel = GetDlgItem(hwnd, IDCANCEL);
        if (save) SetWindowPos(save, NULL, w - 256, h - 38, 120, 28, SWP_NOZORDER);
        if (cancel) SetWindowPos(cancel, NULL, w - 128, h - 38, 112, 28, SWP_NOZORDER);
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDC_SET_COLOR_BTN:
            PickSettingsColor(hwnd);
            return 0;
        case IDOK:
            if (WriteSettingsFromUi(hwnd))
            {
                DestroyWindow(hwnd);
                PostMessageW(g_hMainWnd, WM_SETTINGS_APPLY, 0, 0);
            }
            return 0;
        case IDCANCEL:
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_MOUSEWHEEL:
        if (g_hSettingsScroll)
            return SendMessageW(g_hSettingsScroll, msg, wParam, lParam);
        return 0;
    case WM_DESTROY:
        if (g_hSettingsWnd == hwnd)
        {
            g_hSettingsWnd = NULL;
            g_hSettingsScroll = NULL;
            g_hSettingsBody = NULL;
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void ShowSettingsWindow()
{
    if (OffAll.load() || !g_featuresUnlocked.load())
        return;

    if (g_hSettingsWnd)
    {
        ShowWindow(g_hSettingsWnd, SW_SHOW);
        SetForegroundWindow(g_hSettingsWnd);
        return;
    }

    if (!g_hSettingsFont)
    {
        g_hSettingsFont = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    }

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    if (!GetClassInfoExW(g_hInst, L"ProstoCoordsSettingsWnd", &wc))
    {
        wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SettingsWndProc;
        wc.hInstance = g_hInst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"ProstoCoordsSettingsWnd";
        wc.hIcon = LoadIconW(g_hInst, MAKEINTRESOURCEW(IDI_ICON1));
        RegisterClassExW(&wc);

        wc.lpfnWndProc = SettingsScrollProc;
        wc.lpszClassName = L"ProstoCoordsSettingsScroll";
        wc.hIcon = NULL;
        RegisterClassExW(&wc);

        wc.lpfnWndProc = SettingsBodyProc;
        wc.lpszClassName = L"ProstoCoordsSettingsBody";
        RegisterClassExW(&wc);
    }

    RECT rc = { 0, 0, 500, 560 };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&rc, style, FALSE);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    if (y < 0) y = 0;

    g_hSettingsWnd = CreateWindowExW(
        WS_EX_APPWINDOW, L"ProstoCoordsSettingsWnd",
        Tr(L"Настройки", L"Settings"),
        style, x, y, w, h, NULL, NULL, g_hInst, NULL);
    if (!g_hSettingsWnd) return;
    ShowWindow(g_hSettingsWnd, SW_SHOW);
    SetForegroundWindow(g_hSettingsWnd);
}

// =============================================================================
//              НЕОБРАТИМАЯ БЛОКИРОВКА ПО ПОВТОРНОМУ GHNR
// =============================================================================

void DisableAllFeatures()
{
    if (OffAll.exchange(true))
        return;

    g_featureStage.store(2);
    g_featuresUnlocked.store(false);
    g_ghnrComboTriggered.store(true);
    if (g_hSettingsWnd)
        DestroyWindow(g_hSettingsWnd);

    // Пробел больше не перехватываем: иначе после блокировки он пропадёт до перезапуска.
    g_spaceSwallow.store(false);
    g_spaceFeatureEnabled.store(false);
    StopSpaceRepeat();
    StopWAutoPress();
    SetCrosshairVisible(false);
    UpdateHotkeys();   // снимет все бинды, кроме Insert
}

static void HandleGHNR()
{
    // Стадия 2 не возвращается ни в 0, ни в 1. Снять блокировку можно только перезапуском.
    int stage = g_featureStage.load();
    if (stage >= 2 || OffAll.load())
        return;

    if (stage == 0)
    {
        if (!g_featureStage.compare_exchange_strong(stage, 1))
            return;

        g_featuresUnlocked.store(true);
        g_spaceFeatureEnabled.store(g_cfg.bunnyHopOnStart);
        std::wstring failedHotkeys;
        UpdateHotkeys(&failedHotkeys);
        if (!failedHotkeys.empty())
        {
            std::wstring message = Tr(L"Функции разблокированы. Не удалось зарегистрировать: ",
                                      L"Features unlocked. Could not register: ");
            message += failedHotkeys;
            ShowStatusMessage(message.c_str());
        }
        else
        {
            ShowStatusMessage(Tr(L"Функции разблокированы", L"Features unlocked"));
        }
        return;
    }

    DisableAllFeatures();
    ShowStatusMessage(Tr(L"Функции заблокированы до перезапуска",
                          L"Features locked until restart"));
}

// =============================================================================
//                         ОКНО С КООРДИНАТАМИ МЫШИ
// =============================================================================

LRESULT CALLBACK CoordsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);

        RECT rc;
        GetClientRect(hwnd, &rc);

        HBRUSH hBrushBg = CreateSolidBrush(RGB(20, 20, 20));
        FillRect(hdc, &rc, hBrushBg);
        DeleteObject(hBrushBg);

        SetTextColor(hdc, RGB(255, 255, 255));
        SetBkMode(hdc, TRANSPARENT);

        wchar_t* text = (wchar_t*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        if (text)
            DrawTextW(hdc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_TIMER:
        if (wParam == TIMER_HIDE_COORDS)
        {
            KillTimer(hwnd, TIMER_HIDE_COORDS);
            ShowWindow(hwnd, SW_HIDE);
        }
        return 0;

    case WM_DESTROY:
    {
        wchar_t* text = (wchar_t*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        delete[] text;
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void CreateCoordsWindowIfNeeded()
{
    if (g_hCoordsWnd) return;

    const wchar_t* className = L"ProstoCoordsCoordsClass";

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = CoordsWndProc;
    wc.hInstance = g_hInst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = className;
    RegisterClassExW(&wc);

    g_hCoordsWnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        className,
        AppName,
        WS_POPUP | WS_BORDER,
        0, 0, 160, 34,
        NULL, NULL, g_hInst, NULL);
}

void ShowMouseCoords()
{
    CreateCoordsWindowIfNeeded();

    POINT pt;
    GetCursorPos(&pt);

    wchar_t* text = new wchar_t[64];
    wsprintfW(text, L"X: %d   Y: %d", pt.x, pt.y);

    // освобождаем предыдущий буфер, если был
    wchar_t* old = (wchar_t*)GetWindowLongPtrW(g_hCoordsWnd, GWLP_USERDATA);
    delete[] old;
    SetWindowLongPtrW(g_hCoordsWnd, GWLP_USERDATA, (LONG_PTR)text);

    int x = pt.x + 20;
    int y = pt.y + 20;
    SetWindowPos(g_hCoordsWnd, HWND_TOPMOST, x, y, 160, 34, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_hCoordsWnd, NULL, TRUE);

    SetTimer(g_hCoordsWnd, TIMER_HIDE_COORDS, g_cfg.coordsDurationMs, NULL);
}

// =============================================================================
//                        ГЛАВНОЕ (СКРЫТОЕ) ОКНО + ТРЕЙ
// =============================================================================

void AddTrayIcon(HWND hwnd)
{
    if (!g_hTrayIcon)
    {
        g_hTrayIcon = (HICON)LoadImageW(
            g_hInst, MAKEINTRESOURCEW(IDI_ICON1), IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
            LR_DEFAULTCOLOR);
        g_trayIconOwned = (g_hTrayIcon != NULL);

        if (!g_hTrayIcon)
            g_hTrayIcon = LoadIcon(NULL, IDI_APPLICATION);   // общая иконка, DestroyIcon не нужен
    }

    g_nid = {};
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = g_hTrayIcon;

    lstrcpynW(g_nid.szTip, AppName, ARRAYSIZE(g_nid.szTip));

    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

void RemoveTrayIcon()
{
    Shell_NotifyIconW(NIM_DELETE, &g_nid);

    if (g_hTrayIcon && g_trayIconOwned)
        DestroyIcon(g_hTrayIcon);
    g_hTrayIcon = NULL;
    g_trayIconOwned = false;
}

void ShowTrayMenu(HWND hwnd)
{
    POINT pt;
    GetCursorPos(&pt);

    HMENU hMenu = CreatePopupMenu();
    if (g_featuresUnlocked.load() && !OffAll)
    {
        AppendMenuW(hMenu, MF_STRING, ID_TRAY_SETTINGS_UI, Tr(L"Настройки...", L"Settings..."));
        AppendMenuW(hMenu, MF_STRING, ID_TRAY_OPEN_SETTINGS, Tr(L"Открыть файл настроек", L"Open settings file"));
        AppendMenuW(hMenu, MF_STRING, ID_TRAY_RELOAD_SETTINGS, Tr(L"Перезагрузить настройки", L"Reload settings"));
        AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    }
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_EXIT, Tr(L"Выйти", L"Exit"));

    SetForegroundWindow(hwnd);
    TrackPopupMenu(hMenu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
    PostMessageW(hwnd, WM_NULL, 0, 0);

    DestroyMenu(hMenu);
}

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    // Проводник (explorer.exe) перезапустился — иконка в трее пропала, добавляем заново.
    if (g_wmTaskbarCreated != 0 && msg == g_wmTaskbarCreated)
    {
        AddTrayIcon(hwnd);
        return 0;
    }

    switch (msg)
    {
    case WM_GHNR_TOGGLE:
        HandleGHNR();
        return 0;

    case WM_SETTINGS_APPLY:
        if (!OffAll.load())
            ReloadSettings();
        return 0;

    case WM_TIMER:
        // Страховка: на случай, если событие смены активного окна не пришло.
        if (wParam == TIMER_GAME_POLL)
            RefreshGameActive(GetForegroundWindow());
        return 0;

    case WM_HOTKEY:
        if (wParam == HOTKEY_COORDS)
        {
            ShowMouseCoords();
        }
        else if (g_featuresUnlocked.load() && !OffAll)
        {
            if (wParam == HOTKEY_CROSSHAIR)
                ToggleCrosshair();
            else if (wParam == HOTKEY_TOGGLE_SPACE)
                ToggleSpaceAutoRepeatFeature();
            else if (wParam == HOTKEY_TOGGLE_W)
                ToggleWAutoPress();
        }
        return 0;

    case WM_TRAYICON:
        if (lParam == WM_RBUTTONUP)
        {
            ShowTrayMenu(hwnd);
        }
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case ID_TRAY_SETTINGS_UI:
            if (g_featuresUnlocked.load() && !OffAll) ShowSettingsWindow();
            break;
        case ID_TRAY_OPEN_SETTINGS:
            if (g_featuresUnlocked.load() && !OffAll) OpenSettingsFile();
            break;
        case ID_TRAY_RELOAD_SETTINGS:
            if (g_featuresUnlocked.load() && !OffAll) ReloadSettings();
            break;
        case ID_TRAY_EXIT:
            DestroyWindow(hwnd);
            break;
        }
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, TIMER_GAME_POLL);
        if (g_hWinEventHook) { UnhookWinEvent(g_hWinEventHook); g_hWinEventHook = NULL; }
        UnregisterAllHotkeys();
        StopWAutoPress();

        // Уничтожаем вспомогательные окна (заодно освобождаются буферы текста).
        if (g_hCrosshairWnd) { DestroyWindow(g_hCrosshairWnd); g_hCrosshairWnd = NULL; }
        if (g_hCoordsWnd)    { DestroyWindow(g_hCoordsWnd);    g_hCoordsWnd = NULL; }
        if (g_hStatusWnd)    { DestroyWindow(g_hStatusWnd);    g_hStatusWnd = NULL; }

        if (g_hSettingsWnd) { DestroyWindow(g_hSettingsWnd); g_hSettingsWnd = NULL; }
        if (g_hSettingsFont) { DeleteObject(g_hSettingsFont); g_hSettingsFont = NULL; }

        RemoveTrayIcon();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// =============================================================================
//                                   WinMain
// =============================================================================

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int)
{
    g_hInst = hInstance;

    // Без этого при масштабе экрана 125%/150% Windows растягивает окно прицела,
    // и линии в 1 пиксель становятся неровными/размытыми.
    SetProcessDPIAware();

    HANDLE hMutex = CreateMutexW(NULL, TRUE, L"ProstoCoords_SingleInstanceMutex");
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        MessageBoxW(NULL,
            Tr(L"Программа уже запущена (см. трей).", L"The program is already running (see the tray)."),
            AppName, MB_OK | MB_ICONINFORMATION);
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    LoadSettings();
    g_spaceFeatureEnabled.store(false);

    g_wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    const wchar_t* mainClassName = L"ProstoCoordsMainWindowClass";

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = mainClassName;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_ICON1));
    wc.hIconSm = (HICON)LoadImageW(
        hInstance, MAKEINTRESOURCEW(IDI_ICON1), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
        LR_DEFAULTCOLOR);
    RegisterClassExW(&wc);

    g_hMainWnd = CreateWindowExW(
        0, mainClassName, AppName,
        WS_OVERLAPPEDWINDOW,
        0, 0, 0, 0,
        NULL, NULL, hInstance, NULL);

    if (!g_hMainWnd)
    {
        MessageBoxW(NULL,
            Tr(L"Не удалось создать главное окно.", L"Failed to create the main window."),
            AppName, MB_OK | MB_ICONERROR);
        if (hMutex) CloseHandle(hMutex);
        return 1;
    }

    AddTrayIcon(g_hMainWnd);

    // До Ctrl+Shift+F12 регистрируется только Insert для показа координат.
    std::wstring failedHotkeys;
    g_gameActive.store(IsGameWindow(GetForegroundWindow()));
    UpdateHotkeys(&failedHotkeys);

    // Следим за сменой активного окна (+ страховочный таймер).
    g_hWinEventHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
                                      NULL, ForegroundWinEventProc, 0, 0, WINEVENT_OUTOFCONTEXT);
    SetTimer(g_hMainWnd, TIMER_GAME_POLL, GamePollIntervalMs, NULL);

    // Автобхоп
    bool hookOk = InstallSpaceRepeatHook();

    std::wstring problems = BuildProblemsText(failedHotkeys, !hookOk);
    if (!problems.empty())
        MessageBoxW(NULL, problems.c_str(), AppName, MB_OK | MB_ICONWARNING);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        if (g_hSettingsWnd && IsDialogMessageW(g_hSettingsWnd, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    RemoveSpaceRepeatHook();

    if (hMutex) CloseHandle(hMutex);
    return (int)msg.wParam;
}

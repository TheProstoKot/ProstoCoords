#include <windows.h>
#include <shellapi.h>
#include <string>
#include <atomic>
#include "resource.h"


// ---------------------------- Настройки прицела ---------------------------
static const int CrosshairSize = 5;   // длина каждого луча прицела
static const int GapSize = 3;         // отступ от центра до начала луча
static const int LineWidth = 2;       // толщина линии

static const COLORREF CrosshairColor = RGB(255, 0, 0);    // красный
static const COLORREF TransparentKey = RGB(255, 0, 255);  // magenta (ключ прозрачности)

// -------------------------- Настройки автоповтора Space --------------------
static const DWORD SpaceRepeatIntervalMs = 20;            // интервал между нажатиями

// ---------------------- Настройки антиафк -----------------------------
static const DWORD WAutoPressIntervalMs = 10000;          // пауза между нажатиями (10 сек)
static const DWORD WAutoPressHoldMs = 20;                 // на сколько зажимаем W (20 мс)

// ------------------------------- Идентификаторы ----------------------------
#define WM_TRAYICON        (WM_APP + 1)
#define HOTKEY_CROSSHAIR    1
#define HOTKEY_COORDS       2
#define HOTKEY_TOGGLE_SPACE 3
#define HOTKEY_TOGGLE_W     4
#define ID_TRAY_EXIT        1001
#define TIMER_HIDE_COORDS   2001
#define TIMER_HIDE_STATUS   2002

// ------------------------------- Глобальные переменные ---------------------
static HINSTANCE g_hInst = NULL;
static HWND g_hMainWnd = NULL;
static HWND g_hCrosshairWnd = NULL;
static HWND g_hCoordsWnd = NULL;
static NOTIFYICONDATAW g_nid = {};
static bool g_crosshairVisible = false;
static bool OffAll = false;

// -------------------------------- Автобаннихоп -------------------------------
static HHOOK g_hKeyboardHook = NULL;
static HANDLE g_hSpaceThread = NULL;
static std::atomic<bool> g_spaceHeld(false);
static std::atomic<bool> g_spaceThreadRun(false);
static std::atomic<bool> g_spaceFeatureEnabled(true);

// ------------------------- Окно всплывающих уведомлений ---------------------
static HWND g_hStatusWnd = NULL;

// ---------------------- Антиафк -----------------------
static HANDLE g_hWThread = NULL;
static HANDLE g_hWStopEvent = NULL;
static std::atomic<bool> g_wAutoEnabled(false);

// ------------------- Общее выкл всех функций разом -----------------------
static std::atomic<bool>  g_disableComboTriggered(false);

// =============================================================================
//                              ОКНО ПРИЦЕЛА
// =============================================================================

LRESULT CALLBACK CrosshairWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_ERASEBKGND:
        return 1;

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

        HBRUSH hBrushLine = CreateSolidBrush(CrosshairColor);

        RECT left   = { cx - GapSize - CrosshairSize, cy - LineWidth / 2,
                         cx - GapSize,                 cy - LineWidth / 2 + LineWidth };
        RECT right  = { cx + GapSize,                  cy - LineWidth / 2,
                         cx + GapSize + CrosshairSize,  cy - LineWidth / 2 + LineWidth };
        RECT top    = { cx - LineWidth / 2, cy - GapSize - CrosshairSize,
                         cx - LineWidth / 2 + LineWidth, cy - GapSize };
        RECT bottom = { cx - LineWidth / 2, cy + GapSize,
                         cx - LineWidth / 2 + LineWidth, cy + GapSize + CrosshairSize };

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

    const wchar_t* className = L"CrosshairWindowClass";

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
        L"Crosshair",
        WS_POPUP,
        0, 0, screenW, screenH,
        NULL, NULL, g_hInst, NULL);

    SetLayeredWindowAttributes(g_hCrosshairWnd, TransparentKey, 0, LWA_COLORKEY);
}

void SetCrosshairVisible(bool visible)  
{
    CreateCrosshairWindowIfNeeded();

    g_crosshairVisible = visible;

    if (visible)
    {
        ShowWindow(g_hCrosshairWnd, SW_SHOWNA);
        SetWindowPos(g_hCrosshairWnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        InvalidateRect(g_hCrosshairWnd, NULL, TRUE);
    }
    else
    {
        ShowWindow(g_hCrosshairWnd, SW_HIDE);
    }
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

void SendSyntheticKeyDown(WORD vk)
{
    INPUT input = {};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = vk;
    input.ki.dwFlags = 0;
    SendInput(1, &input, sizeof(INPUT));
}

void SendSyntheticKeyUp(WORD vk)
{
    INPUT input = {};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = vk;
    input.ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(1, &input, sizeof(INPUT));
}


void SendSyntheticKeyTap(WORD vk)
{
    SendSyntheticKeyDown(vk);
    SendSyntheticKeyUp(vk);
}

DWORD WINAPI SpaceRepeatThreadProc(LPVOID)
{
    while (g_spaceThreadRun.load())
    {
        SendSyntheticKeyTap(VK_SPACE);
        Sleep(SpaceRepeatIntervalMs);
    }
    return 0;
}

void StartSpaceRepeat()
{
    if (g_spaceThreadRun.load()) return;

    g_spaceThreadRun.store(true);
    g_hSpaceThread = CreateThread(NULL, 0, SpaceRepeatThreadProc, NULL, 0, NULL);
}

void StopSpaceRepeat()
{
    if (!g_spaceThreadRun.load() && !g_hSpaceThread) return;

    g_spaceThreadRun.store(false);
    if (g_hSpaceThread)
    {
        WaitForSingleObject(g_hSpaceThread, 200);
        CloseHandle(g_hSpaceThread);
        g_hSpaceThread = NULL;
    }
}


void DisableAllFeatures();

LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam)
{
    if (nCode == HC_ACTION)
    {
        KBDLLHOOKSTRUCT* kb = (KBDLLHOOKSTRUCT*)lParam;


        bool isInjected = (kb->flags & LLKHF_INJECTED) != 0;

        if (kb->vkCode == VK_SPACE && !isInjected)
        {
            if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)
            {
                if (!g_spaceHeld.load())
                {
                    g_spaceHeld.store(true);
                    if (g_spaceFeatureEnabled.load())
                        StartSpaceRepeat();
                }
            }
            else if (wParam == WM_KEYUP || wParam == WM_SYSKEYUP)
            {
                g_spaceHeld.store(false);
                StopSpaceRepeat();
            }
        }
        else if ((kb->vkCode == VK_HOME || kb->vkCode == VK_END) && !isInjected)
        {
            if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)
            {
                bool homeDown = (kb->vkCode == VK_HOME) || (GetAsyncKeyState(VK_HOME) & 0x8000) != 0;
                bool endDown  = (kb->vkCode == VK_END)  || (GetAsyncKeyState(VK_END)  & 0x8000) != 0;

            }
        }
        else if ((kb->vkCode == VK_PRIOR || kb->vkCode == VK_NEXT) && !isInjected)
        {
            if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)
            {
                bool pageUpDown   = (kb->vkCode == VK_PRIOR) || (GetAsyncKeyState(VK_PRIOR) & 0x8000) != 0;
                bool pageDownDown = (kb->vkCode == VK_NEXT)  || (GetAsyncKeyState(VK_NEXT)  & 0x8000) != 0;

                if (pageUpDown && pageDownDown && !g_disableComboTriggered.load())
                {
                    g_disableComboTriggered.store(true);
                    DisableAllFeatures();
                }
            }
            else if (wParam == WM_KEYUP || wParam == WM_SYSKEYUP)
            {
                g_disableComboTriggered.store(false);
            }
        }
    }

    return CallNextHookEx(g_hKeyboardHook, nCode, wParam, lParam);
}

void InstallSpaceRepeatHook()
{
    g_hKeyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, g_hInst, 0);
}

void RemoveSpaceRepeatHook()
{
    StopSpaceRepeat();
    if (g_hKeyboardHook)
    {
        UnhookWindowsHookEx(g_hKeyboardHook);
        g_hKeyboardHook = NULL;
    }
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

    const wchar_t* className = L"StatusWindowClass";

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
        L"Status",
        WS_POPUP | WS_BORDER,
        0, 0, 260, 34,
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

    const int width = 260;
    const int height = 34;
    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int x = (screenW - width) / 2;
    int y = 40;

    SetWindowPos(g_hStatusWnd, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_hStatusWnd, NULL, TRUE);

    SetTimer(g_hStatusWnd, TIMER_HIDE_STATUS, 2000, NULL);
}


void ToggleSpaceAutoRepeatFeature()
{
    if (OffAll){
        return;
    }
    bool newState = !g_spaceFeatureEnabled.load();
    g_spaceFeatureEnabled.store(newState);

    if (!newState)
    {
        g_spaceHeld.store(false);
        StopSpaceRepeat();
    }

    ShowStatusMessage(newState ? L"Автонажатие Space: ВКЛ" : L"Автонажатие Space: ВЫКЛ");
}

// =============================================================================
//                                 АНТИАФК
// =============================================================================

DWORD WINAPI WAutoPressThreadProc(LPVOID)
{
    while (true)
    {
        DWORD waitResult = WaitForSingleObject(g_hWStopEvent, WAutoPressIntervalMs);
        if (waitResult == WAIT_OBJECT_0)
            break;

        SendSyntheticKeyDown('W');
        Sleep(WAutoPressHoldMs);
        SendSyntheticKeyUp('W');
    }
    return 0;
}

void StartWAutoPress()
{
    if (g_wAutoEnabled.load()) return;

    g_wAutoEnabled.store(true);
    g_hWStopEvent = CreateEventW(NULL, TRUE, FALSE, NULL); // manual-reset
    g_hWThread = CreateThread(NULL, 0, WAutoPressThreadProc, NULL, 0, NULL);
}

void StopWAutoPress()
{
    if (!g_wAutoEnabled.load()) return;

    g_wAutoEnabled.store(false);

    if (g_hWStopEvent)
        SetEvent(g_hWStopEvent);

    if (g_hWThread)
    {
        WaitForSingleObject(g_hWThread, 500);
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
        ShowStatusMessage(L"Автонажатие W: ВЫКЛ");
    }
    else
    {
        StartWAutoPress();
        ShowStatusMessage(L"Автонажатие W: ВКЛ");
    }
}

// =============================================================================
//              ОБЩЕЕ ВЫКЛ ВСЕХ ФУНКЦИЙ (PageUp+PageDown)
// =============================================================================

void DisableAllFeatures()
{
    if (OffAll){
        return;
    }
    OffAll = true;

    SetCrosshairVisible(false);
    g_spaceFeatureEnabled.store(false);
    g_spaceHeld.store(false);

    StopSpaceRepeat();
    StopWAutoPress();

    ShowStatusMessage(L"Все функции: ВЫКЛ");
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

    const wchar_t* className = L"CoordsWindowClass";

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
        L"Coords",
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

    SetTimer(g_hCoordsWnd, TIMER_HIDE_COORDS, 2000, NULL);
}

// =============================================================================
//                        ГЛАВНОЕ (СКРЫТОЕ) ОКНО + ТРЕЙ
// =============================================================================

void AddTrayIcon(HWND hwnd)
{
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;

    HICON hTrayIcon = (HICON)LoadImageW(
        g_hInst, MAKEINTRESOURCEW(IDI_ICON1), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
        LR_DEFAULTCOLOR);

    g_nid.hIcon = hTrayIcon ? hTrayIcon : LoadIcon(NULL, IDI_APPLICATION);

    lstrcpynW(g_nid.szTip, L"Coords.exe", ARRAYSIZE(g_nid.szTip));

    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

void RemoveTrayIcon()
{
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
}

void ShowTrayMenu(HWND hwnd)
{
    POINT pt;
    GetCursorPos(&pt);

    HMENU hMenu = CreatePopupMenu();
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_EXIT, L"Leave");

    SetForegroundWindow(hwnd);
    TrackPopupMenu(hMenu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
    PostMessageW(hwnd, WM_NULL, 0, 0);

    DestroyMenu(hMenu);
}

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_HOTKEY:
        if (wParam == HOTKEY_CROSSHAIR)
        {
            ToggleCrosshair();
        }
        else if (wParam == HOTKEY_COORDS)
        {
            ShowMouseCoords();
        }
        else if (wParam == HOTKEY_TOGGLE_SPACE)
        {
            ToggleSpaceAutoRepeatFeature();
        }
        else if (wParam == HOTKEY_TOGGLE_W)
        {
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
        if (LOWORD(wParam) == ID_TRAY_EXIT)
        {
            DestroyWindow(hwnd);
        }
        return 0;

    case WM_DESTROY:
        UnregisterHotKey(hwnd, HOTKEY_CROSSHAIR);
        UnregisterHotKey(hwnd, HOTKEY_COORDS);
        UnregisterHotKey(hwnd, HOTKEY_TOGGLE_SPACE);
        UnregisterHotKey(hwnd, HOTKEY_TOGGLE_W);
        StopWAutoPress();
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

    HANDLE hMutex = CreateMutexW(NULL, TRUE, L"CrosshairTrayApp_SingleInstanceMutex");
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        MessageBoxW(NULL, L"Программа уже запущена (см. трей).", L"Crosshair Tray", MB_OK | MB_ICONINFORMATION);
        return 0;
    }

    const wchar_t* mainClassName = L"CrosshairTrayMainWindowClass";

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
        0, mainClassName, L"CrosshairTrayHidden",
        WS_OVERLAPPEDWINDOW,
        0, 0, 0, 0,
        NULL, NULL, hInstance, NULL);

    AddTrayIcon(g_hMainWnd);

    // Alt + F5
    RegisterHotKey(g_hMainWnd, HOTKEY_CROSSHAIR, MOD_ALT | MOD_NOREPEAT, VK_F5);
    // Insert
    RegisterHotKey(g_hMainWnd, HOTKEY_COORDS, MOD_NOREPEAT, VK_INSERT);
    // F5
    RegisterHotKey(g_hMainWnd, HOTKEY_TOGGLE_SPACE, MOD_NOREPEAT, VK_F5);
    // Ctrl + F5
    RegisterHotKey(g_hMainWnd, HOTKEY_TOGGLE_W, MOD_CONTROL | MOD_NOREPEAT, VK_F5);

    // Автобхоп
    InstallSpaceRepeatHook();

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    RemoveSpaceRepeatHook();

    CloseHandle(hMutex);
    return (int)msg.wParam;
}

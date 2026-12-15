#include "config.h"
#include "energy_driver.h"
#include "engine.h"

#include <windows.h>
#include <shellapi.h>
#include <cwchar>
#include <cstdint>

namespace {

constexpr wchar_t kWindowClass[] = L"SmartFnLockTrayWindowClass";
constexpr wchar_t kMutexName[]   = L"Local\\SmartFnLock_SingleInstance";
constexpr UINT WM_TRAYICON       = WM_APP + 1;
constexpr UINT kTrayIconId       = 1;

enum MenuId : UINT {
    IDM_TOGGLE_FNLOCK  = 1001,
    IDM_ENABLE_SMART   = 1002,
    IDM_TRIG_CTRL      = 1003,
    IDM_TRIG_ALT       = 1004,
    IDM_TRIG_SHIFT     = 1005,
    IDM_THRESH_0       = 1010,
    IDM_THRESH_30      = 1011,
    IDM_THRESH_80      = 1012,
    IDM_THRESH_180     = 1013,
    IDM_BENCHMARK      = 1020,
    IDM_RUN_STARTUP    = 1021,
    IDM_OPEN_INI       = 1022,
    IDM_EXIT           = 1099,
};

struct AppState {
    AppConfig cfg;
    MachineSummary machine;
    EnergyDriverClient driver;
    SmartFnLockEngine engine{driver};

    HWND hwnd = nullptr;
    HHOOK kbHook = nullptr;
    HICON iconActive = nullptr;
    HICON iconPaused = nullptr;
    HICON iconError = nullptr;
    UINT wmTaskbarCreated = 0;
    bool trayAdded = false;
};

AppState* g_app = nullptr;

void WriteConsoleLine(HANDLE hOut, const wchar_t* text) {
    if (!hOut || hOut == INVALID_HANDLE_VALUE || !text) return;
    DWORD mode = 0;
    if (GetConsoleMode(hOut, &mode)) {
        DWORD written = 0;
        WriteConsoleW(hOut, text, static_cast<DWORD>(wcslen(text)), &written, nullptr);
    } else {
        char utf8[1024] = {};
        int bytes = WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, sizeof(utf8), nullptr, nullptr);
        if (bytes > 1) {
            DWORD written = 0;
            WriteFile(hOut, utf8, static_cast<DWORD>(bytes - 1), &written, nullptr);
        }
    }
}

int RunDriverCliTest() {
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    bool attached = false;
    if (!hOut || hOut == INVALID_HANDLE_VALUE || GetFileType(hOut) == FILE_TYPE_UNKNOWN) {
        attached = AttachConsole(ATTACH_PARENT_PROCESS) != FALSE;
        hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    }

    AppConfig cfg = LoadConfig();
    MachineSummary ms = DetectMachineSummary();
    bool inverted = (cfg.invertHardwareState == 1) || (cfg.invertHardwareState == -1 && ms.autoInverted);

    EnergyDriverClient driver;
    driver.SetInverted(inverted);

    wchar_t line[512] = {};
    swprintf_s(line, 512, L"SmartFnLock Driver Test\r\n");
    WriteConsoleLine(hOut, line);

    swprintf_s(line, 512, L"Machine: %ls | Family: %ls | Inverted: %ls\r\n",
               ms.productName[0] ? ms.productName : L"(unknown)",
               ms.family[0] ? ms.family : L"(unknown)",
               inverted ? L"Yes" : L"No");
    WriteConsoleLine(hOut, line);

    DWORD err = ERROR_SUCCESS;
    if (!driver.Open(&err)) {
        swprintf_s(line, 512, L"ERROR: Failed to open \\\\.\\EnergyDrv (Win32 error %lu)\r\n", err);
        WriteConsoleLine(hOut, line);
        return 1;
    }

    DriverBenchmarkResult bm = driver.RunBenchmark(10);
    if (!bm.ok) {
        swprintf_s(line, 512, L"ERROR: IOCTL_ENERGY_SETTINGS failed (Win32 error %lu)\r\n", bm.lastError);
        WriteConsoleLine(hOut, line);
        return 2;
    }

    swprintf_s(line, 512,
               L"Initial Fn Lock: %ls\r\n"
               L"Read  (10x): min %.3f ms | avg %.3f ms | max %.3f ms\r\n"
               L"Write (10x): min %.3f ms | avg %.3f ms | max %.3f ms\r\n",
               bm.initialState ? L"ON" : L"OFF",
               bm.readMinMs, bm.readAvgMs, bm.readMaxMs,
               bm.writeMinMs, bm.writeAvgMs, bm.writeMaxMs);
    WriteConsoleLine(hOut, line);

    // Verify round-trip state transition (Off -> verify -> On -> verify -> restore initial)
    bool okOff = driver.SetFnLockState(false);
    bool readAfterOff = true;
    bool okReadOff = driver.GetFnLockState(readAfterOff);
    bool okOn = driver.SetFnLockState(true);
    bool readAfterOn = false;
    bool okReadOn = driver.GetFnLockState(readAfterOn);
    driver.SetFnLockState(bm.initialState);

    swprintf_s(line, 512,
               L"Verify OFF->Read: %ls (%ls) | Verify ON->Read: %ls (%ls)\r\n",
               okOff && okReadOff && !readAfterOff ? L"PASS" : L"FAIL",
               readAfterOff ? L"ON" : L"OFF",
               okOn && okReadOn && readAfterOn ? L"PASS" : L"FAIL",
               readAfterOn ? L"ON" : L"OFF");
    WriteConsoleLine(hOut, line);

    if (attached) FreeConsole();
    return 0;
}

HICON CreateBadgeIcon(COLORREF bgColor, COLORREF accentColor) {
    const int size = 16;

    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = size;
    bi.bV5Height = -size; // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    HDC screenDc = GetDC(nullptr);
    void* bits = nullptr;
    HBITMAP colorBmp = CreateDIBSection(screenDc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screenDc);
    if (!colorBmp || !bits) {
        if (colorBmp) DeleteObject(colorBmp);
        return nullptr;
    }

    auto makeArgb = [](COLORREF c, uint8_t a) -> uint32_t {
        return (static_cast<uint32_t>(a) << 24) |
               (static_cast<uint32_t>(GetRValue(c)) << 16) |
               (static_cast<uint32_t>(GetGValue(c)) << 8) |
               static_cast<uint32_t>(GetBValue(c));
    };

    uint32_t bg = makeArgb(bgColor, 255);
    uint32_t fg = makeArgb(accentColor, 255);
    uint32_t* px = static_cast<uint32_t*>(bits);

    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            bool corner = (x == 0 || x == size - 1) && (y == 0 || y == size - 1);
            px[y * size + x] = corner ? 0x00000000u : bg;
        }
    }

    // Crisp 16x16 "Fn" pixel glyph
    static const char* const kGlyph[16] = {
        "................",
        "................",
        "................",
        "..#####.........",
        "..#####.........",
        "..##............",
        "..####...###....",
        "..####...#####..",
        "..##.....##..##.",
        "..##.....##..##.",
        "..##.....##..##.",
        "..##.....##..##.",
        "................",
        "................",
        "................",
        "................",
    };

    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            if (kGlyph[y][x] == '#') {
                px[y * size + x] = fg;
            }
        }
    }

    HBITMAP maskBmp = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = maskBmp;
    ii.hbmColor = colorBmp;
    HICON icon = CreateIconIndirect(&ii);

    DeleteObject(maskBmp);
    DeleteObject(colorBmp);
    return icon;
}

HICON SelectTrayIcon(const AppState& app) {
    if (!app.engine.IsDriverConnected()) return app.iconError;
    return app.engine.IsEnabled() ? app.iconActive : app.iconPaused;
}

void UpdateTrayIcon(AppState& app, bool modifyOnly) {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = app.hwnd;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    nid.uCallbackMessage = WM_TRAYICON;
    nid.hIcon = SelectTrayIcon(app);

    const wchar_t* statusStr = !app.engine.IsDriverConnected()
        ? L"Driver Disconnected"
        : (app.engine.IsEnabled() ? L"Active" : L"Paused");
    const wchar_t* fnStr = app.engine.IsOverridden()
        ? L"OFF (Override)"
        : (app.engine.IsCachedFnLockOn() ? L"ON" : L"OFF");

    swprintf_s(nid.szTip, 128, L"SmartFnLock: %ls | Fn Lock: %ls | %d ms",
               statusStr, fnStr, app.cfg.holdThresholdMs);

    DWORD msg = (modifyOnly && app.trayAdded) ? NIM_MODIFY : NIM_ADD;
    if (Shell_NotifyIconW(msg, &nid)) {
        app.trayAdded = true;
    } else if (modifyOnly) {
        if (Shell_NotifyIconW(NIM_ADD, &nid)) {
            app.trayAdded = true;
        }
    }
}

void RemoveTrayIcon(AppState& app) {
    if (!app.trayAdded) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = app.hwnd;
    nid.uID = kTrayIconId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    app.trayAdded = false;
}

void ShowContextMenu(AppState& app) {
    app.engine.SyncStateNow();

    HMENU menu = CreatePopupMenu();
    HMENU trigSub = CreatePopupMenu();
    HMENU threshSub = CreatePopupMenu();
    if (!menu || !trigSub || !threshSub) {
        if (menu) DestroyMenu(menu);
        if (trigSub) DestroyMenu(trigSub);
        if (threshSub) DestroyMenu(threshSub);
        return;
    }

    wchar_t header[128] = {};
    swprintf_s(header, 128, L"SmartFnLock (%ls)",
               app.machine.productName[0] ? app.machine.productName : L"Lenovo");
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, header);

    wchar_t fnLabel[64] = {};
    if (!app.engine.IsDriverConnected()) {
        swprintf_s(fnLabel, 64, L"Driver \\\\.\\EnergyDrv: Not Connected");
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, fnLabel);
    } else {
        swprintf_s(fnLabel, 64, L"Fn Lock: %ls (Click to Toggle)",
                   app.engine.IsCachedFnLockOn() ? L"ON" : L"OFF");
        AppendMenuW(menu, MF_STRING, IDM_TOGGLE_FNLOCK, fnLabel);
    }

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (app.cfg.enabled ? MF_CHECKED : MF_UNCHECKED),
                IDM_ENABLE_SMART, L"Enable Smart Fn Lock");

    AppendMenuW(trigSub, MF_STRING | (app.cfg.triggerCtrl ? MF_CHECKED : MF_UNCHECKED),
                IDM_TRIG_CTRL, L"Ctrl");
    AppendMenuW(trigSub, MF_STRING | (app.cfg.triggerAlt ? MF_CHECKED : MF_UNCHECKED),
                IDM_TRIG_ALT, L"Alt");
    AppendMenuW(trigSub, MF_STRING | (app.cfg.triggerShift ? MF_CHECKED : MF_UNCHECKED),
                IDM_TRIG_SHIFT, L"Shift");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(trigSub), L"Trigger Keys");

    auto addThresh = [&](UINT id, const wchar_t* label, int val) {
        UINT flags = MF_STRING | (app.cfg.holdThresholdMs == val ? MF_CHECKED : MF_UNCHECKED);
        AppendMenuW(threshSub, flags, id, label);
    };
    addThresh(IDM_THRESH_0,   L"0 ms (Instant)",     0);
    addThresh(IDM_THRESH_30,  L"30 ms (Ultra Fast)", 30);
    addThresh(IDM_THRESH_80,  L"80 ms (Balanced)",   80);
    addThresh(IDM_THRESH_180, L"180 ms (LLT Default)", 180);
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(threshSub), L"Hold Threshold");

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_BENCHMARK, L"Benchmark Driver Latency...");
    AppendMenuW(menu, MF_STRING | (IsRunAtStartupEnabled() ? MF_CHECKED : MF_UNCHECKED),
                IDM_RUN_STARTUP, L"Run at Windows Startup");
    AppendMenuW(menu, MF_STRING, IDM_OPEN_INI, L"Open Config (SmartFnLock.ini)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_EXIT, L"Exit");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(app.hwnd);
    TrackPopupMenuEx(menu, TPM_RIGHTALIGN | TPM_BOTTOMALIGN | TPM_RIGHTBUTTON, pt.x, pt.y, app.hwnd, nullptr);
    PostMessageW(app.hwnd, WM_NULL, 0, 0);

    DestroyMenu(menu);
}

void RunBenchmarkDialog(AppState& app) {
    DriverBenchmarkResult bm = app.driver.RunBenchmark(10);
    wchar_t msg[512] = {};
    if (!bm.ok) {
        swprintf_s(msg, 512,
                   L"Failed to query \\\\.\\EnergyDrv (Win32 error %lu).\n"
                   L"Ensure Lenovo ACPIVPC / Energy driver is running.",
                   bm.lastError);
        MessageBoxW(app.hwnd, msg, L"SmartFnLock Benchmark", MB_OK | MB_ICONERROR);
        return;
    }

    swprintf_s(msg, 512,
               L"Machine: %ls (%ls)\n"
               L"Hardware Mapping: %ls\n"
               L"Current Fn Lock: %ls\n\n"
               L"IOCTL Read (10x):\n  Min: %.3f ms | Avg: %.3f ms | Max: %.3f ms\n\n"
               L"IOCTL Write (10x):\n  Min: %.3f ms | Avg: %.3f ms | Max: %.3f ms",
               app.machine.productName[0] ? app.machine.productName : L"Unknown",
               app.machine.family[0] ? app.machine.family : L"Unknown",
               app.driver.IsInverted() ? L"Inverted (Modern Legion)" : L"Normal (LOQ / Legacy)",
               bm.initialState ? L"ON" : L"OFF",
               bm.readMinMs, bm.readAvgMs, bm.readMaxMs,
               bm.writeMinMs, bm.writeAvgMs, bm.writeMaxMs);
    MessageBoxW(app.hwnd, msg, L"SmartFnLock Benchmark", MB_OK | MB_ICONINFORMATION);
    UpdateTrayIcon(app, true);
}

void HandleMenuCommand(AppState& app, UINT cmdId) {
    switch (cmdId) {
        case IDM_TOGGLE_FNLOCK:
            app.engine.RequestManualToggle();
            break;

        case IDM_ENABLE_SMART:
            app.cfg.enabled = !app.cfg.enabled;
            SaveConfig(app.cfg);
            app.engine.ApplyConfig(app.cfg);
            UpdateTrayIcon(app, true);
            break;

        case IDM_TRIG_CTRL:
            app.cfg.triggerCtrl = !app.cfg.triggerCtrl;
            SaveConfig(app.cfg);
            app.engine.ApplyConfig(app.cfg);
            break;

        case IDM_TRIG_ALT:
            app.cfg.triggerAlt = !app.cfg.triggerAlt;
            SaveConfig(app.cfg);
            app.engine.ApplyConfig(app.cfg);
            break;

        case IDM_TRIG_SHIFT:
            app.cfg.triggerShift = !app.cfg.triggerShift;
            SaveConfig(app.cfg);
            app.engine.ApplyConfig(app.cfg);
            break;

        case IDM_THRESH_0:
        case IDM_THRESH_30:
        case IDM_THRESH_80:
        case IDM_THRESH_180:
            app.cfg.holdThresholdMs = (cmdId == IDM_THRESH_0) ? 0
                : (cmdId == IDM_THRESH_30) ? 30
                : (cmdId == IDM_THRESH_80) ? 80 : 180;
            SaveConfig(app.cfg);
            app.engine.ApplyConfig(app.cfg);
            UpdateTrayIcon(app, true);
            break;

        case IDM_BENCHMARK:
            RunBenchmarkDialog(app);
            break;

        case IDM_RUN_STARTUP:
            SetRunAtStartup(!IsRunAtStartupEnabled());
            break;

        case IDM_OPEN_INI: {
            wchar_t iniPath[MAX_PATH] = {};
            GetIniPath(iniPath, MAX_PATH);
            SaveConfig(app.cfg);
            ShellExecuteW(app.hwnd, L"open", iniPath, nullptr, nullptr, SW_SHOWNORMAL);
            break;
        }

        case IDM_EXIT:
            DestroyWindow(app.hwnd);
            break;
    }
}

LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && g_app) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        bool isDown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
        bool isUp   = (wParam == WM_KEYUP   || wParam == WM_SYSKEYUP);
        if (isDown || isUp) {
            g_app->engine.OnKeyEvent(kb->vkCode, isDown);
        }
    }
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (!g_app) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    if (msg == g_app->wmTaskbarCreated && g_app->wmTaskbarCreated != 0) {
        g_app->trayAdded = false;
        UpdateTrayIcon(*g_app, false);
        return 0;
    }

    switch (msg) {
        case WM_TRAYICON:
            if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
                ShowContextMenu(*g_app);
            } else if (lParam == WM_LBUTTONDBLCLK) {
                HandleMenuCommand(*g_app, IDM_ENABLE_SMART);
            }
            return 0;

        case WM_COMMAND:
            HandleMenuCommand(*g_app, LOWORD(wParam));
            return 0;

        case WM_APP_STATE_CHANGED:
            UpdateTrayIcon(*g_app, true);
            return 0;

        case WM_POWERBROADCAST:
            if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
                g_app->engine.OnPowerResume();
            }
            return TRUE;

        case WM_QUERYENDSESSION:
            return TRUE;

        case WM_ENDSESSION:
            if (wParam) {
                g_app->engine.Stop();
                RemoveTrayIcon(*g_app);
            }
            return 0;

        case WM_DESTROY:
            if (g_app->kbHook) {
                UnhookWindowsHookEx(g_app->kbHook);
                g_app->kbHook = nullptr;
            }
            g_app->engine.Stop();
            RemoveTrayIcon(*g_app);
            PostQuitMessage(0);
            return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int) {
    const wchar_t* cmdLine = GetCommandLineW();
    if (cmdLine && wcsstr(cmdLine, L"--test-driver")) {
        return RunDriverCliTest();
    }

    HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (mutex) CloseHandle(mutex);
        return 0;
    }

    AppState app;
    g_app = &app;

    app.cfg = LoadConfig();
    app.machine = DetectMachineSummary();
    bool inverted = (app.cfg.invertHardwareState == 1) ||
                    (app.cfg.invertHardwareState == -1 && app.machine.autoInverted);
    app.driver.SetInverted(inverted);

    app.iconActive = CreateBadgeIcon(RGB(16, 185, 129), RGB(255, 255, 255));
    app.iconPaused = CreateBadgeIcon(RGB(107, 114, 128), RGB(229, 231, 235));
    app.iconError  = CreateBadgeIcon(RGB(239, 68, 68), RGB(255, 255, 255));
    app.wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(1));
    wc.hIconSm = static_cast<HICON>(LoadImageW(
        hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    wc.lpszClassName = kWindowClass;
    RegisterClassExW(&wc);

    // Note: top-level hidden window (not HWND_MESSAGE) so we receive WM_POWERBROADCAST & TaskbarCreated.
    app.hwnd = CreateWindowExW(
        0, kWindowClass, L"SmartFnLock", 0,
        0, 0, 0, 0, nullptr, nullptr, hInstance, nullptr);

    if (!app.hwnd) {
        if (app.iconActive) DestroyIcon(app.iconActive);
        if (app.iconPaused) DestroyIcon(app.iconPaused);
        if (app.iconError)  DestroyIcon(app.iconError);
        CloseHandle(mutex);
        return 1;
    }

    app.engine.Start(app.hwnd, app.cfg);
    app.kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, hInstance, 0);
    UpdateTrayIcon(app, false);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (app.kbHook) {
        UnhookWindowsHookEx(app.kbHook);
        app.kbHook = nullptr;
    }
    app.engine.Stop();
    RemoveTrayIcon(app);

    if (app.iconActive) DestroyIcon(app.iconActive);
    if (app.iconPaused) DestroyIcon(app.iconPaused);
    if (app.iconError)  DestroyIcon(app.iconError);
    g_app = nullptr;

    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return static_cast<int>(msg.wParam);
}

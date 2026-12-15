#include "config.h"

#include <cwchar>

namespace {

constexpr wchar_t kSection[] = L"SmartFnLock";
constexpr wchar_t kRunSubKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"SmartFnLock";

int ClampThreshold(int ms) {
    if (ms < 0) return 0;
    if (ms > 2000) return 2000;
    return ms;
}

} // namespace

void GetExePath(wchar_t* outPath, DWORD cap) {
    if (!outPath || cap == 0) return;
    DWORD len = GetModuleFileNameW(nullptr, outPath, cap);
    if (len == 0 || len >= cap) {
        outPath[0] = L'\0';
    }
}

void GetExeDirectory(wchar_t* outDir, DWORD cap) {
    GetExePath(outDir, cap);
    wchar_t* lastSlash = wcsrchr(outDir, L'\\');
    if (lastSlash) {
        *lastSlash = L'\0';
    } else if (cap > 0) {
        outDir[0] = L'\0';
    }
}

void GetIniPath(wchar_t* outPath, DWORD cap) {
    wchar_t dir[MAX_PATH] = {};
    GetExeDirectory(dir, MAX_PATH);
    if (dir[0] != L'\0') {
        swprintf_s(outPath, cap, L"%ls\\SmartFnLock.ini", dir);
    } else {
        swprintf_s(outPath, cap, L"SmartFnLock.ini");
    }
}

AppConfig LoadConfig() {
    wchar_t iniPath[MAX_PATH] = {};
    GetIniPath(iniPath, MAX_PATH);

    AppConfig cfg;
    cfg.enabled = GetPrivateProfileIntW(kSection, L"Enabled", 1, iniPath) != 0;
    cfg.triggerCtrl = GetPrivateProfileIntW(kSection, L"TriggerCtrl", 1, iniPath) != 0;
    cfg.triggerAlt = GetPrivateProfileIntW(kSection, L"TriggerAlt", 1, iniPath) != 0;
    cfg.triggerShift = GetPrivateProfileIntW(kSection, L"TriggerShift", 1, iniPath) != 0;
    cfg.holdThresholdMs = ClampThreshold(
        static_cast<int>(GetPrivateProfileIntW(kSection, L"HoldThresholdMs", 0, iniPath)));

    int invert = static_cast<int>(GetPrivateProfileIntW(kSection, L"InvertHardwareState", -1, iniPath));
    if (invert < -1 || invert > 1) invert = -1;
    cfg.invertHardwareState = invert;

    // Ensure INI exists on first run so portable users can find/edit it.
    if (GetFileAttributesW(iniPath) == INVALID_FILE_ATTRIBUTES) {
        SaveConfig(cfg);
    }

    return cfg;
}

void SaveConfig(const AppConfig& cfg) {
    wchar_t iniPath[MAX_PATH] = {};
    GetIniPath(iniPath, MAX_PATH);

    auto writeInt = [&](const wchar_t* key, int val) {
        wchar_t buf[32] = {};
        swprintf_s(buf, 32, L"%d", val);
        WritePrivateProfileStringW(kSection, key, buf, iniPath);
    };

    writeInt(L"Enabled", cfg.enabled ? 1 : 0);
    writeInt(L"TriggerCtrl", cfg.triggerCtrl ? 1 : 0);
    writeInt(L"TriggerAlt", cfg.triggerAlt ? 1 : 0);
    writeInt(L"TriggerShift", cfg.triggerShift ? 1 : 0);
    writeInt(L"HoldThresholdMs", ClampThreshold(cfg.holdThresholdMs));
    writeInt(L"InvertHardwareState", cfg.invertHardwareState);
}

bool IsRunAtStartupEnabled() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunSubKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }

    wchar_t val[MAX_PATH + 8] = {};
    DWORD size = sizeof(val);
    DWORD type = 0;
    LSTATUS st = RegQueryValueExW(key, kRunValueName, nullptr, &type, reinterpret_cast<LPBYTE>(val), &size);
    RegCloseKey(key);
    return (st == ERROR_SUCCESS) && (type == REG_SZ || type == REG_EXPAND_SZ) && val[0] != L'\0';
}

bool SetRunAtStartup(bool enable) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunSubKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }

    LSTATUS st = ERROR_SUCCESS;
    if (enable) {
        wchar_t exePath[MAX_PATH] = {};
        GetExePath(exePath, MAX_PATH);
        wchar_t quoted[MAX_PATH + 4] = {};
        swprintf_s(quoted, MAX_PATH + 4, L"\"%ls\"", exePath);
        DWORD bytes = static_cast<DWORD>((wcslen(quoted) + 1) * sizeof(wchar_t));
        st = RegSetValueExW(key, kRunValueName, 0, REG_SZ, reinterpret_cast<const BYTE*>(quoted), bytes);
    } else {
        st = RegDeleteValueW(key, kRunValueName);
        if (st == ERROR_FILE_NOT_FOUND) st = ERROR_SUCCESS;
    }

    RegCloseKey(key);
    return st == ERROR_SUCCESS;
}

#pragma once

#include <windows.h>
#include <cstdint>

enum : uint8_t {
    TRIGGER_CTRL  = 1u << 0,
    TRIGGER_ALT   = 1u << 1,
    TRIGGER_SHIFT = 1u << 2,
};

struct AppConfig {
    bool enabled = true;
    bool triggerCtrl = true;
    bool triggerAlt = true;
    bool triggerShift = true;
    int holdThresholdMs = 0;      // 0, 30, 80, 180
    int invertHardwareState = -1; // -1 = auto, 0 = normal (LOQ/Legacy), 1 = inverted

    uint8_t TriggerMask() const {
        uint8_t mask = 0;
        if (triggerCtrl)  mask |= TRIGGER_CTRL;
        if (triggerAlt)   mask |= TRIGGER_ALT;
        if (triggerShift) mask |= TRIGGER_SHIFT;
        return mask;
    }
};

void GetExePath(wchar_t* outPath, DWORD cap);
void GetExeDirectory(wchar_t* outDir, DWORD cap);
void GetIniPath(wchar_t* outPath, DWORD cap);

AppConfig LoadConfig();
void SaveConfig(const AppConfig& cfg);

bool IsRunAtStartupEnabled();
bool SetRunAtStartup(bool enable);

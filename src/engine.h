#pragma once

#include "config.h"
#include "energy_driver.h"

#include <windows.h>
#include <atomic>
#include <cstdint>

enum KeyBit : uint8_t {
    KEY_LCTRL  = 1u << 0,
    KEY_RCTRL  = 1u << 1,
    KEY_LALT   = 1u << 2,
    KEY_RALT   = 1u << 3,
    KEY_LSHIFT = 1u << 4,
    KEY_RSHIFT = 1u << 5,
};

constexpr UINT WM_APP_STATE_CHANGED = WM_APP + 10;

class SmartFnLockEngine {
public:
    explicit SmartFnLockEngine(EnergyDriverClient& driver);
    ~SmartFnLockEngine();

    SmartFnLockEngine(const SmartFnLockEngine&) = delete;
    SmartFnLockEngine& operator=(const SmartFnLockEngine&) = delete;

    bool Start(HWND notifyHwnd, const AppConfig& cfg);
    void Stop();

    void ApplyConfig(const AppConfig& cfg);
    void OnKeyEvent(DWORD vkCode, bool isDown);
    void OnPowerResume();
    void RequestManualToggle();

    bool IsEnabled() const { return enabled_.load(std::memory_order_relaxed); }
    bool IsCachedFnLockOn() const { return cachedFnLockOn_.load(std::memory_order_relaxed); }
    bool IsOverridden() const { return overriddenByUs_.load(std::memory_order_relaxed); }
    bool IsDriverConnected() const { return driverConnected_.load(std::memory_order_relaxed); }

    bool SyncStateNow();

private:
    static DWORD WINAPI WorkerThreadProc(LPVOID param);
    void WorkerLoop();

    bool IsActiveTriggerHeld() const;
    void ClearStuckKeysUsingAsyncState();
    void PostStateNotification() const;

    EnergyDriverClient& driver_;
    HWND notifyHwnd_ = nullptr;
    HANDLE wakeEvent_ = nullptr;
    HANDLE workerThread_ = nullptr;

    std::atomic<bool> running_{false};
    std::atomic<bool> enabled_{true};
    std::atomic<uint8_t> triggerFlags_{TRIGGER_CTRL | TRIGGER_ALT | TRIGGER_SHIFT};
    std::atomic<int> holdThresholdMs_{0};

    std::atomic<uint8_t> rawKeysMask_{0};
    std::atomic<bool> manualToggleRequested_{false};
    std::atomic<bool> powerResumeRequested_{false};

    std::atomic<bool> cachedFnLockOn_{true};
    std::atomic<bool> overriddenByUs_{false};
    std::atomic<bool> driverConnected_{false};
};

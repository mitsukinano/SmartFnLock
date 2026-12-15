#include "engine.h"

namespace {

constexpr DWORD kIdleSyncIntervalMs = 2000;
constexpr DWORD kHeldSanityIntervalMs = 500;
constexpr DWORD kDriverErrorBackoffMs = 500;

uint8_t VkToKeyBit(DWORD vkCode) {
    switch (vkCode) {
        case VK_LCONTROL:
        case VK_CONTROL:
            return KEY_LCTRL;
        case VK_RCONTROL:
            return KEY_RCTRL;
        case VK_LMENU:
        case VK_MENU:
            return KEY_LALT;
        case VK_RMENU:
            return KEY_RALT;
        case VK_LSHIFT:
        case VK_SHIFT:
            return KEY_LSHIFT;
        case VK_RSHIFT:
            return KEY_RSHIFT;
        default:
            return 0;
    }
}

bool MaskHasTrigger(uint8_t mask, uint8_t triggerFlags) {
    if ((triggerFlags & TRIGGER_CTRL)  && (mask & (KEY_LCTRL | KEY_RCTRL)))   return true;
    if ((triggerFlags & TRIGGER_ALT)   && (mask & (KEY_LALT | KEY_RALT)))     return true;
    if ((triggerFlags & TRIGGER_SHIFT) && (mask & (KEY_LSHIFT | KEY_RSHIFT))) return true;
    return false;
}

} // namespace

SmartFnLockEngine::SmartFnLockEngine(EnergyDriverClient& driver)
    : driver_(driver) {}

SmartFnLockEngine::~SmartFnLockEngine() {
    Stop();
}

bool SmartFnLockEngine::Start(HWND notifyHwnd, const AppConfig& cfg) {
    if (running_.load(std::memory_order_relaxed)) {
        return true;
    }

    notifyHwnd_ = notifyHwnd;
    ApplyConfig(cfg);

    wakeEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!wakeEvent_) {
        return false;
    }

    running_.store(true, std::memory_order_release);
    workerThread_ = CreateThread(nullptr, 0, &SmartFnLockEngine::WorkerThreadProc, this, 0, nullptr);
    if (!workerThread_) {
        running_.store(false, std::memory_order_release);
        CloseHandle(wakeEvent_);
        wakeEvent_ = nullptr;
        return false;
    }

    SetThreadPriority(workerThread_, THREAD_PRIORITY_ABOVE_NORMAL);
    return true;
}

void SmartFnLockEngine::Stop() {
    if (!running_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }

    if (wakeEvent_) {
        SetEvent(wakeEvent_);
    }

    if (workerThread_) {
        WaitForSingleObject(workerThread_, 3000);
        CloseHandle(workerThread_);
        workerThread_ = nullptr;
    }

    if (wakeEvent_) {
        CloseHandle(wakeEvent_);
        wakeEvent_ = nullptr;
    }
}

void SmartFnLockEngine::ApplyConfig(const AppConfig& cfg) {
    enabled_.store(cfg.enabled, std::memory_order_relaxed);
    triggerFlags_.store(cfg.TriggerMask(), std::memory_order_relaxed);
    holdThresholdMs_.store(cfg.holdThresholdMs < 0 ? 0 : cfg.holdThresholdMs, std::memory_order_relaxed);

    if (wakeEvent_) {
        SetEvent(wakeEvent_);
    }
}

void SmartFnLockEngine::OnKeyEvent(DWORD vkCode, bool isDown) {
    uint8_t bit = VkToKeyBit(vkCode);
    if (bit == 0) return;

    uint8_t prev = isDown
        ? rawKeysMask_.fetch_or(bit, std::memory_order_acq_rel)
        : rawKeysMask_.fetch_and(static_cast<uint8_t>(~bit), std::memory_order_acq_rel);

    uint8_t next = isDown
        ? static_cast<uint8_t>(prev | bit)
        : static_cast<uint8_t>(prev & static_cast<uint8_t>(~bit));

    if (prev == next) return;

    if (!enabled_.load(std::memory_order_relaxed) && !overriddenByUs_.load(std::memory_order_relaxed)) {
        return;
    }

    uint8_t flags = triggerFlags_.load(std::memory_order_relaxed);
    bool wasActive = MaskHasTrigger(prev, flags);
    bool isActive = MaskHasTrigger(next, flags);

    if (wasActive != isActive && wakeEvent_) {
        SetEvent(wakeEvent_);
    }
}

void SmartFnLockEngine::OnPowerResume() {
    powerResumeRequested_.store(true, std::memory_order_release);
    if (wakeEvent_) {
        SetEvent(wakeEvent_);
    }
}

void SmartFnLockEngine::RequestManualToggle() {
    manualToggleRequested_.store(true, std::memory_order_release);
    if (wakeEvent_) {
        SetEvent(wakeEvent_);
    }
}

bool SmartFnLockEngine::SyncStateNow() {
    bool state = false;
    if (driver_.GetFnLockState(state)) {
        if (!overriddenByUs_.load(std::memory_order_relaxed)) {
            cachedFnLockOn_.store(state, std::memory_order_relaxed);
        }
        driverConnected_.store(true, std::memory_order_relaxed);
        return true;
    }
    driverConnected_.store(false, std::memory_order_relaxed);
    return false;
}

bool SmartFnLockEngine::IsActiveTriggerHeld() const {
    if (!enabled_.load(std::memory_order_relaxed)) return false;
    uint8_t mask = rawKeysMask_.load(std::memory_order_acquire);
    uint8_t flags = triggerFlags_.load(std::memory_order_relaxed);
    return MaskHasTrigger(mask, flags);
}

void SmartFnLockEngine::ClearStuckKeysUsingAsyncState() {
    uint8_t mask = rawKeysMask_.load(std::memory_order_relaxed);
    if (mask == 0) return;

    auto isDown = [](int vk) -> bool {
        return (GetAsyncKeyState(vk) & 0x8000) != 0;
    };

    uint8_t stillDown = 0;
    if ((mask & KEY_LCTRL)  && isDown(VK_LCONTROL)) stillDown |= KEY_LCTRL;
    if ((mask & KEY_RCTRL)  && isDown(VK_RCONTROL)) stillDown |= KEY_RCTRL;
    if ((mask & KEY_LALT)   && isDown(VK_LMENU))    stillDown |= KEY_LALT;
    if ((mask & KEY_RALT)   && isDown(VK_RMENU))    stillDown |= KEY_RALT;
    if ((mask & KEY_LSHIFT) && isDown(VK_LSHIFT))   stillDown |= KEY_LSHIFT;
    if ((mask & KEY_RSHIFT) && isDown(VK_RSHIFT))   stillDown |= KEY_RSHIFT;

    if (stillDown != mask) {
        uint8_t dropped = static_cast<uint8_t>(mask & static_cast<uint8_t>(~stillDown));
        rawKeysMask_.fetch_and(static_cast<uint8_t>(~dropped), std::memory_order_acq_rel);
    }
}

void SmartFnLockEngine::PostStateNotification() const {
    if (notifyHwnd_ && IsWindow(notifyHwnd_)) {
        PostMessageW(notifyHwnd_, WM_APP_STATE_CHANGED, 0, 0);
    }
}

DWORD WINAPI SmartFnLockEngine::WorkerThreadProc(LPVOID param) {
    auto* self = static_cast<SmartFnLockEngine*>(param);
    self->WorkerLoop();
    return 0;
}

void SmartFnLockEngine::WorkerLoop() {
    if (driver_.Open()) {
        SyncStateNow();
    } else {
        driverConnected_.store(false, std::memory_order_relaxed);
    }
    PostStateNotification();

    while (running_.load(std::memory_order_acquire)) {
        if (powerResumeRequested_.exchange(false, std::memory_order_acq_rel)) {
            rawKeysMask_.store(0, std::memory_order_release);
            overriddenByUs_.store(false, std::memory_order_release);
            driver_.Open();
            SyncStateNow();
            PostStateNotification();
            continue;
        }

        if (manualToggleRequested_.exchange(false, std::memory_order_acq_rel)) {
            bool current = cachedFnLockOn_.load(std::memory_order_relaxed);
            if (driver_.GetFnLockState(current)) {
                driverConnected_.store(true, std::memory_order_relaxed);
            }
            bool target = !current;
            if (driver_.SetFnLockState(target)) {
                cachedFnLockOn_.store(target, std::memory_order_relaxed);
                overriddenByUs_.store(false, std::memory_order_release);
                driverConnected_.store(true, std::memory_order_relaxed);
            } else {
                driverConnected_.store(false, std::memory_order_relaxed);
            }
            PostStateNotification();
            continue;
        }

        bool wantOverride = IsActiveTriggerHeld();
        bool isOverridden = overriddenByUs_.load(std::memory_order_relaxed);

        if (wantOverride && !isOverridden) {
            if (cachedFnLockOn_.load(std::memory_order_relaxed)) {
                int threshold = holdThresholdMs_.load(std::memory_order_relaxed);
                if (threshold > 0) {
                    ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(threshold);
                    while (running_.load(std::memory_order_acquire) &&
                           IsActiveTriggerHeld() &&
                           !manualToggleRequested_.load(std::memory_order_relaxed) &&
                           !powerResumeRequested_.load(std::memory_order_relaxed)) {
                        ULONGLONG now = GetTickCount64();
                        if (now >= deadline) break;
                        DWORD waitMs = static_cast<DWORD>(deadline - now);
                        WaitForSingleObject(wakeEvent_, waitMs);
                    }

                    if (!running_.load(std::memory_order_acquire)) break;
                    if (!IsActiveTriggerHeld() ||
                        manualToggleRequested_.load(std::memory_order_relaxed) ||
                        powerResumeRequested_.load(std::memory_order_relaxed)) {
                        continue;
                    }
                }

                if (driver_.SetFnLockState(false)) {
                    overriddenByUs_.store(true, std::memory_order_release);
                    cachedFnLockOn_.store(false, std::memory_order_relaxed);
                    driverConnected_.store(true, std::memory_order_relaxed);
                    PostStateNotification();
                    // Immediately re-evaluate so rapid release during IOCTL restores without delay.
                    continue;
                } else {
                    driverConnected_.store(false, std::memory_order_relaxed);
                    PostStateNotification();
                    WaitForSingleObject(wakeEvent_, kDriverErrorBackoffMs);
                    continue;
                }
            }
        } else if (!wantOverride && isOverridden) {
            if (driver_.SetFnLockState(true)) {
                overriddenByUs_.store(false, std::memory_order_release);
                cachedFnLockOn_.store(true, std::memory_order_relaxed);
                driverConnected_.store(true, std::memory_order_relaxed);
                PostStateNotification();
                continue;
            } else {
                driverConnected_.store(false, std::memory_order_relaxed);
                PostStateNotification();
                WaitForSingleObject(wakeEvent_, kDriverErrorBackoffMs);
                continue;
            }
        }

        // Steady state wait
        if (overriddenByUs_.load(std::memory_order_relaxed) ||
            rawKeysMask_.load(std::memory_order_relaxed) != 0) {
            DWORD res = WaitForSingleObject(wakeEvent_, kHeldSanityIntervalMs);
            if (res == WAIT_TIMEOUT && running_.load(std::memory_order_acquire)) {
                ClearStuckKeysUsingAsyncState();
            }
        } else {
            DWORD res = WaitForSingleObject(wakeEvent_, kIdleSyncIntervalMs);
            if (res == WAIT_TIMEOUT && running_.load(std::memory_order_acquire)) {
                bool prevConnected = driverConnected_.load(std::memory_order_relaxed);
                bool prevState = cachedFnLockOn_.load(std::memory_order_relaxed);
                bool hwState = prevState;
                if (driver_.GetFnLockState(hwState)) {
                    driverConnected_.store(true, std::memory_order_relaxed);
                    if (hwState != prevState || !prevConnected) {
                        cachedFnLockOn_.store(hwState, std::memory_order_relaxed);
                        PostStateNotification();
                    }
                } else if (prevConnected) {
                    driverConnected_.store(false, std::memory_order_relaxed);
                    PostStateNotification();
                }
            }
        }
    }

    // Always restore Fn Lock before thread terminates if we temporarily turned it off.
    if (overriddenByUs_.exchange(false, std::memory_order_acq_rel)) {
        driver_.SetFnLockState(true);
    }
}

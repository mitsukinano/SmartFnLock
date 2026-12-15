#pragma once

#include <windows.h>
#include <cstdint>

struct MachineSummary {
    wchar_t productName[64] = {};
    wchar_t family[128] = {};
    bool autoInverted = false;
};

struct DriverBenchmarkResult {
    bool ok = false;
    DWORD lastError = 0;
    bool initialState = false;
    int iterations = 0;
    double readMinMs = 0.0;
    double readAvgMs = 0.0;
    double readMaxMs = 0.0;
    double writeMinMs = 0.0;
    double writeAvgMs = 0.0;
    double writeMaxMs = 0.0;
};

MachineSummary DetectMachineSummary();

class EnergyDriverClient {
public:
    EnergyDriverClient();
    ~EnergyDriverClient();

    EnergyDriverClient(const EnergyDriverClient&) = delete;
    EnergyDriverClient& operator=(const EnergyDriverClient&) = delete;

    void SetInverted(bool inverted);
    bool IsInverted() const;

    bool Open(DWORD* outErr = nullptr);
    void Close();
    bool IsConnected() const;

    bool GetFnLockState(bool& outIsOn, DWORD* outErr = nullptr);
    bool SetFnLockState(bool on, DWORD* outErr = nullptr);

    DriverBenchmarkResult RunBenchmark(int iterations = 10);

private:
    bool OpenLocked(DWORD* outErr);
    void CloseLocked();
    bool SendIoctlLocked(DWORD inVal, DWORD& outVal, DWORD& outErr);

    CRITICAL_SECTION lock_{};
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    bool inverted_ = false;
};

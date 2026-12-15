#include "energy_driver.h"

#include <cwchar>
#include <cwctype>

namespace {

constexpr wchar_t kEnergyDevicePath[] = L"\\\\.\\EnergyDrv";
constexpr DWORD kIoctlEnergySettings = 0x831020E8u;
constexpr DWORD kCmdReadState = 0x2u;
constexpr DWORD kCmdWriteOn   = 0xEu;
constexpr DWORD kCmdWriteOff  = 0xFu;
constexpr DWORD kFnLockBit    = (1u << 10);
constexpr DWORD kDeviceAccess = 0x0001u | 0x0002u; // FILE_READ_DATA | FILE_WRITE_DATA

class CsGuard {
public:
    explicit CsGuard(CRITICAL_SECTION& cs) : cs_(cs) { EnterCriticalSection(&cs_); }
    ~CsGuard() { LeaveCriticalSection(&cs_); }
    CsGuard(const CsGuard&) = delete;
    CsGuard& operator=(const CsGuard&) = delete;
private:
    CRITICAL_SECTION& cs_;
};

void ReadBiosRegString(const wchar_t* valueName, wchar_t* outBuf, DWORD capChars) {
    if (!outBuf || capChars == 0) return;
    outBuf[0] = L'\0';
    DWORD bytes = capChars * sizeof(wchar_t);
    LSTATUS st = RegGetValueW(
        HKEY_LOCAL_MACHINE,
        L"HARDWARE\\DESCRIPTION\\System\\BIOS",
        valueName,
        RRF_RT_REG_SZ,
        nullptr,
        outBuf,
        &bytes);
    if (st != ERROR_SUCCESS) {
        outBuf[0] = L'\0';
    }
}

bool ContainsInsensitive(const wchar_t* haystack, const wchar_t* needle) {
    if (!haystack || !needle || !*needle) return false;
    size_t nLen = wcslen(needle);
    for (const wchar_t* p = haystack; *p; ++p) {
        size_t i = 0;
        while (i < nLen && p[i] != L'\0' && towlower(p[i]) == towlower(needle[i])) {
            ++i;
        }
        if (i == nLen) return true;
    }
    return false;
}

bool IsModernLegionMachineType(const wchar_t* productName) {
    // Matches LenovoLegionToolkit Compatibility.MachineTypeMap entries where
    // LegionSeries > Legion_Legacy and != LOQ (inverted FnLock mapping).
    static const wchar_t* const kInvertedTypes[] = {
        L"83F0", L"83F1", L"83M0", L"83NX", L"83N2", L"83LY", L"83DG", L"83EW", L"83EG", L"83JJ",
        L"82RC", L"82RB", L"82TB", L"83EF", L"82RE", L"82RD", L"83Q7", L"83Q6", L"83RW", L"83VK",
        L"83DH", L"83EX", L"82Y5", L"82Y9", L"82YA", L"83D6",
        L"83LT", L"83F3", L"83DF", L"83F2", L"83LU", L"82WM", L"83NN", L"82WK", L"82JQ",
        L"83KY", L"83FD", L"82UH", L"82TD", L"82N6", L"83V9",
        L"83RU", L"83F5", L"83DE", L"82WR", L"82WQ", L"82WS",
        L"83G0", L"83EY", L"83E1"
    };
    for (const wchar_t* t : kInvertedTypes) {
        if (ContainsInsensitive(productName, t)) {
            return true;
        }
    }
    return false;
}

double TicksToMs(LONGLONG ticks, LONGLONG freq) {
    return (static_cast<double>(ticks) * 1000.0) / static_cast<double>(freq);
}

} // namespace

MachineSummary DetectMachineSummary() {
    MachineSummary ms;
    ReadBiosRegString(L"SystemProductName", ms.productName, 64);
    ReadBiosRegString(L"SystemFamily", ms.family, 128);
    if (ms.family[0] == L'\0') {
        ReadBiosRegString(L"SystemVersion", ms.family, 128);
    }

    if (IsModernLegionMachineType(ms.productName)) {
        ms.autoInverted = true;
    } else if (ContainsInsensitive(ms.family, L"LOQ") ||
               ContainsInsensitive(ms.family, L"IdeaPad") ||
               ContainsInsensitive(ms.family, L"Yoga") ||
               ContainsInsensitive(ms.family, L"ThinkBook") ||
               ContainsInsensitive(ms.family, L"Legion")) {
        ms.autoInverted = false;
    } else {
        ms.autoInverted = false;
    }
    return ms;
}

EnergyDriverClient::EnergyDriverClient() {
    InitializeCriticalSection(&lock_);
}

EnergyDriverClient::~EnergyDriverClient() {
    Close();
    DeleteCriticalSection(&lock_);
}

void EnergyDriverClient::SetInverted(bool inverted) {
    CsGuard g(lock_);
    inverted_ = inverted;
}

bool EnergyDriverClient::IsInverted() const {
    return inverted_;
}

bool EnergyDriverClient::Open(DWORD* outErr) {
    CsGuard g(lock_);
    return OpenLocked(outErr);
}

void EnergyDriverClient::Close() {
    CsGuard g(lock_);
    CloseLocked();
}

bool EnergyDriverClient::IsConnected() const {
    return handle_ != INVALID_HANDLE_VALUE;
}

bool EnergyDriverClient::OpenLocked(DWORD* outErr) {
    CloseLocked();
    HANDLE h = CreateFileW(
        kEnergyDevicePath,
        kDeviceAccess,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);

    if (h == INVALID_HANDLE_VALUE) {
        if (outErr) *outErr = GetLastError();
        return false;
    }

    handle_ = h;
    if (outErr) *outErr = ERROR_SUCCESS;
    return true;
}

void EnergyDriverClient::CloseLocked() {
    if (handle_ != INVALID_HANDLE_VALUE) {
        CloseHandle(handle_);
        handle_ = INVALID_HANDLE_VALUE;
    }
}

bool EnergyDriverClient::SendIoctlLocked(DWORD inVal, DWORD& outVal, DWORD& outErr) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (handle_ == INVALID_HANDLE_VALUE) {
            if (!OpenLocked(&outErr)) {
                return false;
            }
        }

        DWORD bytesReturned = 0;
        outVal = 0;
        if (DeviceIoControl(
                handle_,
                kIoctlEnergySettings,
                &inVal,
                sizeof(inVal),
                &outVal,
                sizeof(outVal),
                &bytesReturned,
                nullptr)) {
            outErr = ERROR_SUCCESS;
            return true;
        }

        outErr = GetLastError();
        CloseLocked();
    }
    return false;
}

bool EnergyDriverClient::GetFnLockState(bool& outIsOn, DWORD* outErr) {
    CsGuard g(lock_);
    DWORD outVal = 0;
    DWORD err = ERROR_SUCCESS;
    if (!SendIoctlLocked(kCmdReadState, outVal, err)) {
        if (outErr) *outErr = err;
        return false;
    }

    bool hwOn = (outVal & kFnLockBit) != 0;
    outIsOn = inverted_ ? !hwOn : hwOn;
    if (outErr) *outErr = ERROR_SUCCESS;
    return true;
}

bool EnergyDriverClient::SetFnLockState(bool on, DWORD* outErr) {
    CsGuard g(lock_);
    bool hwOn = inverted_ ? !on : on;
    DWORD cmd = hwOn ? kCmdWriteOn : kCmdWriteOff;
    DWORD outVal = 0;
    DWORD err = ERROR_SUCCESS;
    bool ok = SendIoctlLocked(cmd, outVal, err);
    if (outErr) *outErr = err;
    return ok;
}

DriverBenchmarkResult EnergyDriverClient::RunBenchmark(int iterations) {
    DriverBenchmarkResult res;
    if (iterations < 1) iterations = 1;
    res.iterations = iterations;

    CsGuard g(lock_);

    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);

    DWORD err = ERROR_SUCCESS;
    DWORD outVal = 0;
    if (!SendIoctlLocked(kCmdReadState, outVal, err)) {
        res.ok = false;
        res.lastError = err;
        return res;
    }

    bool initialHwOn = (outVal & kFnLockBit) != 0;
    res.initialState = inverted_ ? !initialHwOn : initialHwOn;

    double readSum = 0.0;
    res.readMinMs = 1e9;
    res.readMaxMs = 0.0;

    for (int i = 0; i < iterations; ++i) {
        LARGE_INTEGER t0{}, t1{};
        QueryPerformanceCounter(&t0);
        if (!SendIoctlLocked(kCmdReadState, outVal, err)) {
            res.ok = false;
            res.lastError = err;
            return res;
        }
        QueryPerformanceCounter(&t1);
        double ms = TicksToMs(t1.QuadPart - t0.QuadPart, freq.QuadPart);
        readSum += ms;
        if (ms < res.readMinMs) res.readMinMs = ms;
        if (ms > res.readMaxMs) res.readMaxMs = ms;
    }
    res.readAvgMs = readSum / iterations;

    double writeSum = 0.0;
    res.writeMinMs = 1e9;
    res.writeMaxMs = 0.0;
    bool targetHw = initialHwOn;

    for (int i = 0; i < iterations; ++i) {
        targetHw = !targetHw;
        DWORD cmd = targetHw ? kCmdWriteOn : kCmdWriteOff;

        LARGE_INTEGER t0{}, t1{};
        QueryPerformanceCounter(&t0);
        if (!SendIoctlLocked(cmd, outVal, err)) {
            // Best-effort restore initial state before returning error.
            SendIoctlLocked(initialHwOn ? kCmdWriteOn : kCmdWriteOff, outVal, err);
            res.ok = false;
            res.lastError = err;
            return res;
        }
        QueryPerformanceCounter(&t1);
        double ms = TicksToMs(t1.QuadPart - t0.QuadPart, freq.QuadPart);
        writeSum += ms;
        if (ms < res.writeMinMs) res.writeMinMs = ms;
        if (ms > res.writeMaxMs) res.writeMaxMs = ms;
    }

    // Restore initial state if odd number of iterations left it toggled.
    if (targetHw != initialHwOn) {
        SendIoctlLocked(initialHwOn ? kCmdWriteOn : kCmdWriteOff, outVal, err);
    }

    res.writeAvgMs = writeSum / iterations;
    res.ok = true;
    res.lastError = ERROR_SUCCESS;
    return res;
}

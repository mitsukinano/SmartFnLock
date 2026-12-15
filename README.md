<div align="center">

<img src="https://cdn.jsdelivr.net/gh/devicons/devicon/icons/windows11/windows11-original.svg" width="56" alt="Windows" />
&nbsp;&nbsp;&nbsp;
<img src="https://cdn.jsdelivr.net/gh/devicons/devicon/icons/cplusplus/cplusplus-original.svg" width="56" alt="C++" />
&nbsp;&nbsp;&nbsp;
<img src="https://raw.githubusercontent.com/ziglang/logo/master/zig-mark.svg" width="56" alt="Zig" />

# SmartFnLock

**Standalone native C++ tray utility replacing Lenovo Legion Toolkit's Smart Fn Lock**

[![Platform](https://img.shields.io/badge/Platform-Windows%2010%20%7C%2011%20(x64)-0078D6?style=for-the-badge&logo=windows11&logoColor=white)](#requirements)
[![Language](https://img.shields.io/badge/C%2B%2B-20-00599C?style=for-the-badge&logo=cplusplus&logoColor=white)](#build-from-source)
[![Compiler](https://img.shields.io/badge/Built%20with-Zig%200.17-F7A41D?style=for-the-badge&logo=zig&logoColor=white)](https://ziglang.org/)
[![License](https://img.shields.io/badge/License-GPL--3.0-blue?style=for-the-badge)](LICENSE)

</div>

---

When **Fn Lock** is `ON`, holding **`Ctrl`**, **`Alt`**, or **`Shift`** temporarily turns Fn Lock `OFF` so standard shortcuts (`Alt+F4`, `Ctrl+F5`, `Ctrl+Shift+Esc`) work normally, then restores Fn Lock `ON` on release.

> [!NOTE]
> Personal utility replacing LLT's Smart Fn Lock, built with [Google Antigravity](https://antigravity.google/) (4 C++ source files, easy to audit).  
> Verified on **Lenovo LOQ 15IRX9 (`83DV`, Windows 11)**. Other models follow LLT's mapping (untested; override via `InvertHardwareState` in `SmartFnLock.ini`). Provided as-is under GPL-3.0.

---

## Architecture

Two-thread architecture: a non-blocking `WH_KEYBOARD_LL` hook updates an atomic modifier bitmask and signals an above-normal worker thread, which writes directly to `\\.\EnergyDrv` using cached Fn Lock state (skipping pre-write read IOCTLs on key-down).

```mermaid
flowchart LR
    A["Ctrl / Alt / Shift<br/>Key Event"] --> B["WH_KEYBOARD_LL Hook<br/>(Zero-Alloc Atomic Bitmask)"]
    B -- "SetEvent (State Changed)" --> C["Above-Normal Worker Thread<br/>(Cached State + 0 ms Default)"]
    C -- "IOCTL 0x831020E8<br/>(0xE On / 0xF Off)" --> D["\\\\.\\EnergyDrv<br/>(Lenovo ACPIVPC Driver)"]
    C -. "2s Idle Sync (0x2 bit-10)" .-> D
    E["System Tray Menu<br/>(Shell_NotifyIconW)"] --> C
```

---

## Benchmark

Measured on **Lenovo LOQ 15IRX9 (`83DV`, Windows 11)** via `SmartFnLock.exe --test-driver`:

| Metric | Lenovo Legion Toolkit (Smart Fn Lock) | SmartFnLock (Native C++) |
| :--- | :--- | :--- |
| **Hold Threshold** | `180 ms` default | **`0 ms` default** (`0 / 30 / 80 / 180 ms` selectable) |
| **Driver Read (`0x2`)** | Pre-write check + `20 ms` queue cooldown | **0.046 to 0.070 ms** (avg `0.051 ms`, idle-only sync) |
| **Driver Write (`0xE`/`0xF`)** | `DeviceIoControl` + `150 ms` settle lock | **0.078 to 0.163 ms** (avg `0.090 ms`, coalesced) |
| **Runtime** | `.NET` Desktop Runtime | **None** (standard Windows OS DLLs only) |

---

## Features

- **System Tray Controls:**
  - Live **Fn Lock: ON / OFF** indicator & manual click-to-toggle
  - **Enable / Pause** Smart Fn Lock (or double-click tray icon)
  - Individual toggles for **`Ctrl`**, **`Alt`**, and **`Shift`**
  - Selectable **Hold Threshold** (`0 ms Instant`, `30 ms Ultra Fast`, `80 ms Balanced`, `180 ms LLT Default`)
  - Built-in **Benchmark Driver Latency...** dialog
  - **Run at Windows Startup** (`HKCU\Software\Microsoft\Windows\CurrentVersion\Run`)
  - Portable **`SmartFnLock.ini`** next to the executable
- **Behavior & Reliability:**
  - Single-instance mutex (`Local\SmartFnLock_SingleInstance`)
  - Respects manual `Fn+Esc` toggles via lightweight 2-second idle hardware sync
  - Automatic `\\.\EnergyDrv` reconnect & state recovery after Sleep/Hibernate (`WM_POWERBROADCAST`)
  - Stuck-key self-healing (e.g., if `Ctrl+Shift+Esc` shifts focus into an elevated Task Manager window)
  - Automatically restores Fn Lock on `Exit` or Windows shutdown (`WM_ENDSESSION`)

---

## Requirements

- Windows 10 / 11 (x64)
- Compatible Lenovo laptop (LOQ / Legion / IdeaPad / Yoga / ThinkBook) with Lenovo's Energy Management driver running (`ACPIVPC` / `\\.\EnergyDrv`, normally pre-installed with Lenovo Vantage or Lenovo Energy Management).

> [!IMPORTANT]
> Runs as **Standard User** (no UAC). Windows UIPI blocks non-elevated keyboard hooks in Administrator windows unless run as Admin.

> [!TIP]
> If `0 ms` causes BIOS micro-stutter, raise **Hold Threshold** to `30 ms` or `80 ms` via the tray menu, or disable *"Fool proof Fn Lock"* in BIOS.

---

## Configuration (`SmartFnLock.ini`)

Created automatically next to `SmartFnLock.exe` on first run:

```ini
[SmartFnLock]
Enabled=1
TriggerCtrl=1
TriggerAlt=1
TriggerShift=1
HoldThresholdMs=0
InvertHardwareState=-1
```

- `InvertHardwareState`: `-1` = auto-detect from BIOS registry (`LOQ` / legacy = normal; modern Legion types = inverted), `0` = force normal (`0xE` On / `0xF` Off), `1` = force inverted.

---

## Build from Source

Requires [Zig](https://ziglang.org/) (`zig c++`):

```bat
winget install -e --id zig.zig
build.bat
```

Verify `\\.\EnergyDrv` access and measure hardware latency on your machine:

```bat
SmartFnLock.exe --test-driver
```

---

## Credits & Acknowledgements

<table>
  <tr>
    <td align="center" width="110">
      <a href="https://github.com/LenovoLegionToolkit-Team/LenovoLegionToolkit">
        <img src="https://raw.githubusercontent.com/LenovoLegionToolkit-Team/LenovoLegionToolkit/master/assets/logo.png" width="56" alt="Lenovo Legion Toolkit" />
      </a>
    </td>
    <td>
      <strong><a href="https://github.com/LenovoLegionToolkit-Team/LenovoLegionToolkit">Lenovo Legion Toolkit (LLT)</a></strong><br/>
      Originally created by <a href="https://github.com/BartoszCichecki/LenovoLegionToolkit">Bartosz Cichecki</a> and maintained by <strong>LenovoLegionToolkit-Team</strong>.<br/>
      Reference for the <code>\\.\EnergyDrv</code> IOCTL protocol (<code>0x831020E8</code>), <code>FnLockFeature</code> state mapping, <code>SmartFnLockController</code> logic, and Legion/LOQ compatibility table.
    </td>
  </tr>
  <tr>
    <td align="center" width="110">
      <a href="https://antigravity.google/">
        <img src="https://antigravity.google/assets/image/antigravity-logo.png" width="52" alt="Google Antigravity" />
      </a>
    </td>
    <td>
      <strong><a href="https://antigravity.google/">Google Antigravity</a></strong><br/>
      AI coding agent used to write and verify this standalone C++ port.
    </td>
  </tr>
  <tr>
    <td align="center" width="110">
      <a href="https://ziglang.org/">
        <img src="https://raw.githubusercontent.com/ziglang/logo/master/zig-mark.svg" width="52" alt="Zig" />
      </a>
    </td>
    <td>
      <strong><a href="https://ziglang.org/">Zig Toolchain</a></strong><br/>
      Used (<code>zig c++</code>) to compile the standalone Windows binary without Visual Studio.
    </td>
  </tr>
</table>

---

## Disclaimer & License

Not officially affiliated with or endorsed by Lenovo. *Lenovo*, *Legion*, and *LOQ* are trademarks of Lenovo.

Licensed under the **GNU General Public License v3.0** ([LICENSE](LICENSE)). Provided **AS IS** without warranty.

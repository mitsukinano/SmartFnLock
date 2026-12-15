@echo off
setlocal
set ZIG=zig
where zig >nul 2>nul
if errorlevel 1 (
    if exist "%LOCALAPPDATA%\Microsoft\WinGet\Links\zig.exe" (
        set "ZIG=%LOCALAPPDATA%\Microsoft\WinGet\Links\zig.exe"
    )
)

"%ZIG%" rc /fo src\resource.res src\resource.rc
if errorlevel 1 (
    echo Resource build failed!
    exit /b 1
)

"%ZIG%" c++ -target x86_64-windows-gnu -std=c++20 -O2 -s -Wl,--subsystem,windows ^
  -fno-exceptions -fno-rtti ^
  -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -DNOMINMAX ^
  src\main.cpp src\config.cpp src\energy_driver.cpp src\engine.cpp src\resource.res ^
  -luser32 -lshell32 -lgdi32 -ladvapi32 -lkernel32 ^
  -o SmartFnLock.exe

if errorlevel 1 (
    echo Build failed!
    exit /b 1
)

for %%I in (SmartFnLock.exe) do echo Built SmartFnLock.exe (%%~zI bytes)

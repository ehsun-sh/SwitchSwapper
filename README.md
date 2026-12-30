# SwitchSwapper

Ultra-low-latency (`1000 Hz`, `< 1 ms`), zero-dependency native Windows C++17 utility (~98 KB) that reads a Nintendo Switch controller connected in Xbox (XInput) mode and outputs a virtual Xbox 360 controller with **`A ↔ B`** and **`X ↔ Y`** swapped.

---

## Screenshots

| Compact Settings Window | On-Demand Live Controller Tester |
| :---: | :---: |
| <img src="docs/settings.png" alt="SwitchSwapper Settings Window" width="320"> | <img src="docs/tester.png" alt="SwitchSwapper Live Controller Tester" width="520"> |

---

## Download

Download the standalone 64-bit Windows executable from **[GitHub Releases](https://github.com/ehsun-sh/SwitchSwapper/releases/latest)** (statically linked MSVC x64 — no `.NET`, no VC++ Redistributable, no external DLLs):

- **[Download SwitchSwapper.exe (Latest Release)](https://github.com/ehsun-sh/SwitchSwapper/releases/latest/download/SwitchSwapper.exe)**
- **[Download SwitchSwapper-win64.zip (Latest Release)](https://github.com/ehsun-sh/SwitchSwapper/releases/latest/download/SwitchSwapper-win64.zip)**

---

## Prerequisites (One-Time Setup)

1. **[ViGEmBus](https://github.com/nefarius/ViGEmBus/releases)** *(Required)*
   Virtual gamepad bus driver used to emulate the remapped Xbox 360 controller.
2. **[HidHide](https://github.com/nefarius/HidHide/releases)** *(Recommended)*
   Hides your physical controller from games so they only see the remapped virtual controller (prevents double inputs):
   - Open **HidHide Configuration Client**.
   - In the **Applications** tab, add `SwitchSwapper.exe`.
   - In the **Devices** tab, check your physical controller and enable **Enable device hiding**.

---

## Features

### Compact Settings Window
- Independent **`Swap A ↔ B`** and **`Swap X ↔ Y`** toggles.
- **`Rumble Forwarding`** toggle to pass in-game vibration back to your physical controller.
- Selectable **`Polling Speed`**: `250 Hz`, `500 Hz`, or `1000 Hz` (`1 ms`).
- **`Start & Hide to System Tray`** button starts the remapping engine and minimizes straight to the Windows System Tray.

### System Tray Integration
- **Left-click** the tray icon to reopen Settings.
- **Right-click** the tray icon for quick actions:
  - `Open Settings`
  - `Controller Tester (Live Buttons)`
  - Toggle `Swap A ↔ B`, `Swap X ↔ Y`, and `Rumble`
  - `Start / Stop Remapper` and `Quit`

### On-Demand Live Controller Tester
- Opens from the **`Controller Tester (Show Live Keys)`** button in Settings or from the System Tray menu.
- Real-time visual gamepad displaying `ABXY` (showing both the mapped Xbox output and raw controller input), `D-Pad`, `Left/Right Analog Sticks` (`L3`/`R3`), analog `LT/RT` trigger bars, `LB/RB` bumpers, `- / HOME / +` buttons, and live `L-Motor` / `R-Motor` rumble bars.
- Bottom inspector shows **`PHYSICAL BUTTON PRESSED → SENT TO GAME AS XBOX`** in real time.
- Closing the tester window stops all UI rendering (`0%` graphics overhead) while the remapper keeps running in the System Tray.

### Low-Latency Architecture
- Direct `ViGEmBus` kernel IOCTL communication (no `ViGEmClient.dll` required).
- `1000 Hz` worker thread (`THREAD_PRIORITY_HIGHEST` + `timeBeginPeriod(1)`) with zero heap allocations in the hot loop.
- Only submits reports when `dwPacketNumber` changes (`~0%` idle CPU usage).
- Self-loop immune via `IOCTL_XUSB_GET_USER_INDEX` (never reads from its own virtual controller).
- Guide/Home button support via `XInputGetStateEx` (ordinal `100`).
- Bluetooth hot-plug safe: neutralizes inputs immediately on disconnect and auto-reconnects when the controller turns back on.

---

## Build from Source

No third-party SDKs or libraries are required — only standard Windows system libraries.

- **MSVC (Developer Command Prompt for Visual Studio):**
  ```cmd
  cl /O2 /EHsc /std:c++17 switch_swapper.cpp /Fe:SwitchSwapper.exe /link /SUBSYSTEM:WINDOWS
  ```
- **MinGW-w64 / MSYS2:**
  ```cmd
  g++ -O3 -std=c++17 -fno-exceptions -fno-rtti -mwindows -static -s switch_swapper.cpp -o SwitchSwapper.exe -lgdiplus -ldwmapi -lsetupapi -lwinmm -lshell32 -luser32 -lgdi32 -lole32
  ```
- Or run `build.bat`.

---

## License

[MIT](LICENSE)

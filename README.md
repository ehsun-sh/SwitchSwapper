# SwitchSwapper (C++17)

Ultra-low-latency (`<1 ms`, `1000 Hz`), zero-dependency Windows utility that reads a Nintendo Switch controller connected in Xbox (XInput) mode and outputs a virtual Xbox 360 controller with **`A↔B`** and **`X↔Y`** swapped.

برنامه فوق‌سبک و بسیار سریع (تأخیر زیر ۱ میلی‌ثانیه، حجم حدود ۴۸ کیلوبایت) برای ویندوز که ورودی کنترلر Nintendo Switch متصل‌شده در حالت Xbox را می‌خواند و به‌صورت یک کنترلر مجازی Xbox 360 با جای دکمه‌های اصلاح‌شده (`A↔B` و `X↔Y`) تحویل می‌دهد.

---

## Download / دانلود نسخه آماده

فایل آماده `SwitchSwapper.exe` (ویندوز ۶۴-بیتی، فقط ۴۸ کیلوبایت، بدون نیاز به نصب هیچ runtime یا DLL) را مستقیم دانلود کن:
- **[Download SwitchSwapper.exe (Windows x64)](https://github.com/ehsun-sh/SwitchSwapper/raw/main/bin/SwitchSwapper.exe)**

---

## Prerequisites / پیش‌نیازهای یک‌باره در ویندوز

1. **[ViGEmBus](https://github.com/nefarius/ViGEmBus/releases)** *(Required / ضروری)*
   درایور استاندارد ساخت کنترلر مجازی Xbox 360 در ویندوز.
2. **[HidHide](https://github.com/nefarius/HidHide/releases)** *(Recommended / توصیه‌شده)*
   تا بازی‌ها دو دسته هم‌زمان نبینند و فقط کنترلر مجازی اصلاح‌شده را بشناسند:
   - در تب **Applications**: فایل `SwitchSwapper.exe` را اضافه کن.
   - در تب **Devices**: تیک کنترلر فیزیکی‌ات را بزن و گزینه **`Enable device hiding`** را روشن کن.

---

## Features / ویژگی‌ها

- **Direct ViGEmBus kernel IOCTL** — no `ViGEmClient.dll`, no `.NET`, no external libraries.
- **1000 Hz (`1 ms`) polling** with `timeBeginPeriod(1)` and `THREAD_PRIORITY_HIGHEST`.
- **Zero heap allocations** in the hot loop; sends reports only when controller state changes (`dwPacketNumber`) for ~0% idle CPU.
- **Self-loop safe** — queries `IOCTL_XUSB_GET_USER_INDEX` to always ignore its own virtual controller slot.
- **Rumble forwarding** — forwards game vibration (`LargeMotor` / `SmallMotor`) back to your physical controller.
- **Guide/Home button support** via `XInputGetStateEx` (ordinal `100`).
- **Bluetooth hot-plug safe** — automatically neutralizes virtual inputs on disconnect and reconnects seamlessly.

---

## Controls / کلیدهای کنترلی حین اجرا

| Key | Action |
|---|---|
| `Space` | Toggle both `A↔B` and `X↔Y` swap ON/OFF |
| `A` | Toggle `A↔B` swap only |
| `X` | Toggle `X↔Y` swap only |
| `Q` / `Esc` / `Ctrl+C` | Clean exit & unplug virtual controller |

### CLI Flags / آپشن‌های خط فرمان
```cmd
SwitchSwapper.exe [--hz 60..1000] [--no-ab] [--no-xy] [--no-rumble]
```

---

## Build from Source / کامپایل از سورس

No external SDKs needed — only built-in Windows headers (`setupapi.lib`, `winmm.lib`):

- **MSVC (Visual Studio Developer Command Prompt):**
  ```cmd
  cl /O2 /EHsc /std:c++17 switch_swapper.cpp /Fe:SwitchSwapper.exe
  ```
- **MinGW-w64 / MSYS2:**
  ```cmd
  g++ -O3 -std=c++17 -fno-exceptions -fno-rtti -static -s switch_swapper.cpp -o SwitchSwapper.exe -lsetupapi -lwinmm
  ```
- Or just run `build.bat`.

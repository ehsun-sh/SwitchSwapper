# SwitchSwapper (C++17 Native Windows GUI)

Ultra-low-latency (`<1 ms`, `1000 Hz`), zero-dependency Windows GUI utility (~98 KB) that reads a Nintendo Switch controller connected in Xbox (XInput) mode and outputs a virtual Xbox 360 controller with **`A↔B`** and **`X↔Y`** swapped.

برنامه ویندوزی فوق‌سبک و بسیار سریع (فقط ~۹۸ کیلوبایت، تأخیر زیر ۱ میلی‌ثانیه) با رابط کاربری تیره، اجرای پس‌زمینه در **System Tray** و پنجره مجزای **Controller Tester** برای نمایش زنده دکمه‌ها و آنالوگ‌ها.

---

## Download / دانلود نسخه آماده

فایل آماده `SwitchSwapper.exe` (ویندوز ۶۴-بیتی، بدون نیاز به نصب هیچ runtime یا DLL) را مستقیم دانلود کن:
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

## How It Works / امکانات برنامه

### 1. Compact Settings Window (پنجره اصلی تنظیمات)
- **Swap `A ↔ B`** & **Swap `X ↔ Y`** — سوییچ‌های مستقل برای تطابق کامل با چیدمان Nintendo Switch.
- **Rumble Forwarding** — انتقال ویبره بازی‌ها به کنترلر فیزیکی.
- **Polling Speed** — انتخاب سرعت خواندن ورودی (`250Hz` / `500Hz` / `1000Hz`).
- **Start & Hide to System Tray** — با زدن دکمه **Start**، موتور ۱۰۰۰ هرتز فعال می‌شود و برنامه مستقیم به **System Tray** (کنار ساعت ویندوز) می‌رود تا مزاحم بازی نشود.

### 2. System Tray Menu (منوی کنار ساعت ویندوز)
- **کلیک چپ روی آیکون:** باز کردن دوباره پنجره تنظیمات
- **کلیک راست روی آیکون:**
  - `Open Settings`
  - `Controller Tester (Live Buttons)` — باز کردن پنجره نمایش زنده دکمه‌ها
  - `Swap A ↔ B` / `Swap X ↔ Y` / `Rumble`
  - `Start / Stop Remapper`
  - `Quit`

### 3. On-Demand Live Controller Tester (پنجره نمایش زنده دکمه‌ها)
- از دکمه **`Controller Tester (Show Live Keys)`** داخل تنظیمات یا از منوی System Tray باز می‌شود.
- نمایش زنده همه دکمه‌ها روی نقشه کنترلر: `ABXY` (با نمایش هم‌زمان خروجی Xbox و سیگنال خام)، `D-Pad`، آنالوگ چپ و راست (`L3`/`R3`)، تریگرهای آنالوگ (`LT`/`RT`)، بامپرها (`LB`/`RB`)، دکمه‌های `- / HOME / +` و نوار زنده ویبره (`L-Motor` / `R-Motor`).
- نوار پایین پنجره به‌صورت لحظه‌ای نشان می‌دهد **کدام دکمه فیزیکی زده شده ← چه دکمه‌ای به بازی ارسال می‌شود**.
- با بستن پنجره Tester، مصرف گرافیکی به `0%` برمی‌گردد و موتور در System Tray به کارش ادامه می‌دهد.

---

## Build from Source / کامپایل از سورس

No external SDKs needed — only built-in Windows libraries:

- **MSVC (Visual Studio Developer Command Prompt):**
  ```cmd
  cl /O2 /EHsc /std:c++17 switch_swapper.cpp /Fe:SwitchSwapper.exe /link /SUBSYSTEM:WINDOWS
  ```
- **MinGW-w64 / MSYS2:**
  ```cmd
  g++ -O3 -std=c++17 -fno-exceptions -fno-rtti -mwindows -static -s switch_swapper.cpp -o SwitchSwapper.exe -lgdiplus -ldwmapi -lsetupapi -lwinmm -lshell32 -luser32 -lgdi32 -lole32
  ```
- Or just run `build.bat`.

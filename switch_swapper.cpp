// SwitchSwapper - Ultra-low-latency (1000 Hz) Switch-to-Xbox AB/XY Remapper
// Compact Settings GUI -> Start to System Tray + On-Demand Live Controller Tester Window
// Zero external SDK dependencies (Direct ViGEmBus kernel IOCTL + Native Win32/GDI+)
//
// Build (MSVC):
//   cl /O2 /EHsc /std:c++17 switch_swapper.cpp /Fe:SwitchSwapper.exe /link /SUBSYSTEM:WINDOWS
//
// Build (MinGW-w64 / MSYS2):
//   g++ -O3 -std=c++17 -fno-exceptions -fno-rtti -mwindows -static -s switch_swapper.cpp -o SwitchSwapper.exe -lgdiplus -ldwmapi -lsetupapi -lwinmm -lshell32 -luser32 -lgdi32 -lole32

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <winioctl.h>
#include <setupapi.h>
#include <mmsystem.h>
#include <xinput.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>

#ifdef _MSC_VER
#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "ole32.lib")
#endif

#ifndef FILE_DEVICE_BUS_EXTENDER
#define FILE_DEVICE_BUS_EXTENDER 0x0000002a
#endif
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

// ---------------------------------------------------------------------------
// ViGEmBus Kernel Driver Protocol (Zero-Dependency Direct IOCTL)
// ---------------------------------------------------------------------------
namespace vigem {

// {96E42B22-F5E9-42F8-B043-ED0F932F014F}
static constexpr GUID kBusGuid = {
    0x96E42B22, 0xF5E9, 0x42F8,
    { 0xB0, 0x43, 0xED, 0x0F, 0x93, 0x2F, 0x01, 0x4F }
};

static constexpr ULONG kCommonVersion = 0x0001;
static constexpr ULONG kIoctlBase     = 0x801;
static constexpr ULONG kTargetX360    = 0;

static constexpr DWORD kIoctlPluginTarget =
    CTL_CODE(FILE_DEVICE_BUS_EXTENDER, kIoctlBase + 0x000, METHOD_BUFFERED, FILE_WRITE_DATA);
static constexpr DWORD kIoctlUnplugTarget =
    CTL_CODE(FILE_DEVICE_BUS_EXTENDER, kIoctlBase + 0x001, METHOD_BUFFERED, FILE_WRITE_DATA);
static constexpr DWORD kIoctlCheckVersion =
    CTL_CODE(FILE_DEVICE_BUS_EXTENDER, kIoctlBase + 0x002, METHOD_BUFFERED, FILE_WRITE_DATA);
static constexpr DWORD kIoctlWaitDeviceReady =
    CTL_CODE(FILE_DEVICE_BUS_EXTENDER, kIoctlBase + 0x003, METHOD_BUFFERED, FILE_WRITE_DATA);
static constexpr DWORD kIoctlXusbRequestNotification =
    CTL_CODE(FILE_DEVICE_BUS_EXTENDER, kIoctlBase + 0x200, METHOD_BUFFERED, FILE_WRITE_DATA | FILE_READ_DATA);
static constexpr DWORD kIoctlXusbSubmitReport =
    CTL_CODE(FILE_DEVICE_BUS_EXTENDER, kIoctlBase + 0x201, METHOD_BUFFERED, FILE_WRITE_DATA);
static constexpr DWORD kIoctlXusbGetUserIndex =
    CTL_CODE(FILE_DEVICE_BUS_EXTENDER, kIoctlBase + 0x206, METHOD_BUFFERED, FILE_WRITE_DATA | FILE_READ_DATA);

struct CheckVersion { ULONG Size; ULONG Version; };
struct PluginTarget { ULONG Size; ULONG SerialNo; ULONG TargetType; USHORT VendorId; USHORT ProductId; };
struct UnplugTarget { ULONG Size; ULONG SerialNo; };
struct WaitDeviceReady { ULONG Size; ULONG SerialNo; };

struct XusbReport {
    USHORT wButtons;
    BYTE   bLeftTrigger;
    BYTE   bRightTrigger;
    SHORT  sThumbLX;
    SHORT  sThumbLY;
    SHORT  sThumbRX;
    SHORT  sThumbRY;
};

struct XusbSubmitReport { ULONG Size; ULONG SerialNo; XusbReport Report; };
struct XusbRequestNotification { ULONG Size; ULONG SerialNo; UCHAR LargeMotor; UCHAR SmallMotor; UCHAR LedNumber; };
struct XusbGetUserIndex { ULONG Size; ULONG SerialNo; ULONG UserIndex; };

static_assert(sizeof(XusbReport) == sizeof(XINPUT_GAMEPAD), "XusbReport layout mismatch");

static bool isBusInstalled() {
    HDEVINFO devInfo = SetupDiGetClassDevsW(
        &kBusGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devInfo == INVALID_HANDLE_VALUE) return false;
    SP_DEVICE_INTERFACE_DATA ifData{};
    ifData.cbSize = sizeof(ifData);
    bool found = SetupDiEnumDeviceInterfaces(devInfo, nullptr, &kBusGuid, 0, &ifData) != FALSE;
    SetupDiDestroyDeviceInfoList(devInfo);
    return found;
}

class VirtualXbox360 {
public:
    VirtualXbox360() = default;
    ~VirtualXbox360() { close(); }

    VirtualXbox360(const VirtualXbox360&) = delete;
    VirtualXbox360& operator=(const VirtualXbox360&) = delete;

    bool isPluggedIn() const noexcept { return pluggedIn_; }

    bool connectBus() {
        if (bus_ != INVALID_HANDLE_VALUE) return true;

        HDEVINFO devInfo = SetupDiGetClassDevsW(
            &kBusGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (devInfo == INVALID_HANDLE_VALUE) return false;

        SP_DEVICE_INTERFACE_DATA ifData{};
        ifData.cbSize = sizeof(ifData);

        for (DWORD idx = 0;
             SetupDiEnumDeviceInterfaces(devInfo, nullptr, &kBusGuid, idx, &ifData);
             ++idx) {
            DWORD reqSize = 0;
            SetupDiGetDeviceInterfaceDetailW(devInfo, &ifData, nullptr, 0, &reqSize, nullptr);
            if (reqSize == 0) continue;

            auto* detail = static_cast<PSP_DEVICE_INTERFACE_DETAIL_DATA_W>(std::malloc(reqSize));
            if (!detail) continue;
            detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);

            if (SetupDiGetDeviceInterfaceDetailW(devInfo, &ifData, detail, reqSize, &reqSize, nullptr)) {
                HANDLE h = CreateFileW(
                    detail->DevicePath,
                    GENERIC_READ | GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE,
                    nullptr,
                    OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_NO_BUFFERING |
                        FILE_FLAG_WRITE_THROUGH | FILE_FLAG_OVERLAPPED,
                    nullptr);

                if (h != INVALID_HANDLE_VALUE) {
                    CheckVersion cv{ sizeof(CheckVersion), kCommonVersion };
                    if (ioctlSync(h, kIoctlCheckVersion, &cv, cv.Size, nullptr, 0)) {
                        bus_ = h;
                        submitEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                        std::free(detail);
                        SetupDiDestroyDeviceInfoList(devInfo);
                        return submitEvent_ != nullptr;
                    }
                    CloseHandle(h);
                }
            }
            std::free(detail);
        }

        SetupDiDestroyDeviceInfoList(devInfo);
        return false;
    }

    bool plugIn() {
        if (bus_ == INVALID_HANDLE_VALUE || pluggedIn_) return false;

        for (ULONG serial = 1; serial <= 128; ++serial) {
            PluginTarget pt{ sizeof(PluginTarget), serial, kTargetX360, 0x045E, 0x028E };
            if (ioctlSync(bus_, kIoctlPluginTarget, &pt, pt.Size, nullptr, 0)) {
                WaitDeviceReady wdr{ sizeof(wdr), serial };
                if (!ioctlSync(bus_, kIoctlWaitDeviceReady, &wdr, wdr.Size, nullptr, 0)) {
                    if (GetLastError() != ERROR_INVALID_PARAMETER) {
                        UnplugTarget ut{ sizeof(ut), serial };
                        ioctlSync(bus_, kIoctlUnplugTarget, &ut, ut.Size, nullptr, 0);
                        return false;
                    }
                }
                serial_ = serial;
                pluggedIn_ = true;
                return true;
            }
        }
        return false;
    }

    int queryUserIndex(int maxRetries = 40) {
        if (!pluggedIn_) return -1;
        for (int i = 0; i < maxRetries; ++i) {
            XusbGetUserIndex gui{ sizeof(gui), serial_, 0 };
            if (ioctlSync(bus_, kIoctlXusbGetUserIndex, &gui, gui.Size, &gui, gui.Size)) {
                if (gui.UserIndex < 4) return static_cast<int>(gui.UserIndex);
            } else if (GetLastError() == ERROR_INVALID_PARAMETER) {
                return -1;
            }
            Sleep(50);
        }
        return -1;
    }

    bool submitReport(const XusbReport& report) noexcept {
        if (!pluggedIn_) return false;
        XusbSubmitReport req{ sizeof(req), serial_, report };
        OVERLAPPED ol{};
        ol.hEvent = submitEvent_;
        DWORD transferred = 0;
        BOOL ok = DeviceIoControl(bus_, kIoctlXusbSubmitReport, &req, req.Size, nullptr, 0, &transferred, &ol);
        if (!ok && GetLastError() != ERROR_IO_PENDING) return false;
        return GetOverlappedResult(bus_, &ol, &transferred, TRUE) != 0;
    }

    bool waitNotification(HANDLE stopEvent, UCHAR& largeMotor, UCHAR& smallMotor, UCHAR& ledNumber) {
        if (!pluggedIn_) return false;
        HANDLE ioEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!ioEvent) return false;

        OVERLAPPED ol{};
        ol.hEvent = ioEvent;
        XusbRequestNotification xrn{ sizeof(xrn), serial_, 0, 0, 0 };
        DWORD transferred = 0;

        BOOL ok = DeviceIoControl(
            bus_, kIoctlXusbRequestNotification,
            &xrn, xrn.Size, &xrn, xrn.Size,
            &transferred, &ol);

        if (!ok && GetLastError() != ERROR_IO_PENDING) {
            CloseHandle(ioEvent);
            return false;
        }

        HANDLE waits[2] = { stopEvent, ioEvent };
        DWORD res = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
        if (res == WAIT_OBJECT_0) {
            CancelIoEx(bus_, &ol);
            GetOverlappedResult(bus_, &ol, &transferred, TRUE);
            CloseHandle(ioEvent);
            return false;
        }

        bool success = (res == WAIT_OBJECT_0 + 1) &&
                       (GetOverlappedResult(bus_, &ol, &transferred, FALSE) != 0);
        CloseHandle(ioEvent);

        if (success) {
            largeMotor = xrn.LargeMotor;
            smallMotor = xrn.SmallMotor;
            ledNumber  = xrn.LedNumber;
        }
        return success;
    }

    void close() {
        if (bus_ != INVALID_HANDLE_VALUE) {
            if (pluggedIn_) {
                UnplugTarget ut{ sizeof(ut), serial_ };
                ioctlSync(bus_, kIoctlUnplugTarget, &ut, ut.Size, nullptr, 0);
                pluggedIn_ = false;
            }
            CloseHandle(bus_);
            bus_ = INVALID_HANDLE_VALUE;
        }
        if (submitEvent_) {
            CloseHandle(submitEvent_);
            submitEvent_ = nullptr;
        }
        serial_ = 0;
    }

private:
    static bool ioctlSync(HANDLE h, DWORD code, void* inBuf, DWORD inSize, void* outBuf, DWORD outSize) {
        OVERLAPPED ol{};
        ol.hEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!ol.hEvent) return false;

        DWORD transferred = 0;
        BOOL ok = DeviceIoControl(h, code, inBuf, inSize, outBuf, outSize, &transferred, &ol);
        if (!ok && GetLastError() != ERROR_IO_PENDING) {
            DWORD err = GetLastError();
            CloseHandle(ol.hEvent);
            SetLastError(err);
            return false;
        }

        BOOL res = GetOverlappedResult(h, &ol, &transferred, TRUE);
        DWORD err = res ? ERROR_SUCCESS : GetLastError();
        CloseHandle(ol.hEvent);
        SetLastError(err);
        return res != 0;
    }

    HANDLE bus_         = INVALID_HANDLE_VALUE;
    HANDLE submitEvent_ = nullptr;
    ULONG  serial_      = 0;
    bool   pluggedIn_   = false;
};

} // namespace vigem

// ---------------------------------------------------------------------------
// Dynamic XInput Loader (Guide button via XInputGetStateEx ordinal 100)
// ---------------------------------------------------------------------------
struct XInputApi {
    using GetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
    using SetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_VIBRATION*);

    HMODULE    dll      = nullptr;
    GetStateFn getState = nullptr;
    SetStateFn setState = nullptr;
    bool       hasGuide = false;

    bool load() {
        const wchar_t* candidates[] = { L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll" };
        for (const wchar_t* name : candidates) {
            dll = LoadLibraryW(name);
            if (dll) break;
        }
        if (!dll) return false;

        auto loadFn = [](HMODULE mod, LPCSTR proc) -> void* {
            return reinterpret_cast<void*>(GetProcAddress(mod, proc));
        };

        getState = reinterpret_cast<GetStateFn>(loadFn(dll, reinterpret_cast<LPCSTR>(100)));
        if (getState) {
            hasGuide = true;
        } else {
            getState = reinterpret_cast<GetStateFn>(loadFn(dll, "XInputGetState"));
        }
        setState = reinterpret_cast<SetStateFn>(loadFn(dll, "XInputSetState"));
        return getState != nullptr;
    }

    ~XInputApi() {
        if (dll) FreeLibrary(dll);
    }
};

// ---------------------------------------------------------------------------
// Branchless Button Swapper (A <-> B, X <-> Y)
// ---------------------------------------------------------------------------
static inline USHORT remapButtons(USHORT buttons, bool swapAB, bool swapXY) noexcept {
    USHORT out = buttons & 0x0FFFu;
    if (swapAB) {
        out |= static_cast<USHORT>((buttons & 0x1000u) << 1);
        out |= static_cast<USHORT>((buttons & 0x2000u) >> 1);
    } else {
        out |= static_cast<USHORT>(buttons & 0x3000u);
    }
    if (swapXY) {
        out |= static_cast<USHORT>((buttons & 0x4000u) << 1);
        out |= static_cast<USHORT>((buttons & 0x8000u) >> 1);
    } else {
        out |= static_cast<USHORT>(buttons & 0xC000u);
    }
    return out;
}

// ---------------------------------------------------------------------------
// Lock-Free Seqlock Snapshot Shared Between 1000Hz Engine & GUI
// ---------------------------------------------------------------------------
struct LiveSnapshot {
    XINPUT_GAMEPAD raw{};
    XINPUT_GAMEPAD mapped{};
    int            physicalSlot      = -1;
    int            virtualSlot       = -1;
    bool           engineRunning     = false;
    bool           vigemInstalled    = false;
    bool           vigemPlugged      = false;
    UCHAR          rumbleLarge       = 0;
    UCHAR          rumbleSmall       = 0;
    USHORT         lastRawButtons    = 0;
    USHORT         lastMappedButtons = 0;
};

struct SharedState {
    std::atomic<uint32_t> seq{ 0 };
    LiveSnapshot          data{};

    std::atomic<bool> swapAB{ true };
    std::atomic<bool> swapXY{ true };
    std::atomic<bool> rumbleEnabled{ true };
    std::atomic<int>  pollHz{ 1000 };
    std::atomic<bool> forceResubmit{ true };

    std::atomic<bool>  workerAlive{ false };
    std::atomic<int>   physicalSlotAtomic{ -1 };
    std::atomic<UCHAR> rumbleLargeAtomic{ 0 };
    std::atomic<UCHAR> rumbleSmallAtomic{ 0 };

    void write(const LiveSnapshot& snap) noexcept {
        uint32_t s = seq.load(std::memory_order_relaxed);
        seq.store(s + 1, std::memory_order_release);
        data = snap;
        seq.store(s + 2, std::memory_order_release);
    }

    uint32_t read(LiveSnapshot& out) const noexcept {
        for (;;) {
            uint32_t s1 = seq.load(std::memory_order_acquire);
            if (s1 & 1u) continue;
            out = data;
            uint32_t s2 = seq.load(std::memory_order_acquire);
            if (s1 == s2) return s2;
        }
    }
};

// ---------------------------------------------------------------------------
// Remapping Engine (Start / Stop on Demand — 1000 Hz Zero-Alloc Loop)
// ---------------------------------------------------------------------------
struct Engine {
    SharedState           shared;
    XInputApi             xinput;
    vigem::VirtualXbox360 vpad;
    HANDLE                stopEvent    = nullptr;
    HANDLE                workerThread = nullptr;
    HANDLE                rumbleThread = nullptr;

    bool init() {
        if (!xinput.load()) return false;
        refreshIdleStatus();
        return true;
    }

    bool isRunning() const noexcept {
        return shared.workerAlive.load(std::memory_order_acquire);
    }

    void refreshIdleStatus() {
        if (isRunning()) return;
        LiveSnapshot snap{};
        snap.engineRunning  = false;
        snap.vigemInstalled = vigem::isBusInstalled();
        snap.vigemPlugged   = false;
        snap.virtualSlot    = -1;
        snap.physicalSlot   = findFirstController(-1);
        shared.write(snap);
    }

    // Used by Controller Tester in preview mode when engine is stopped
    void pollPreviewForTester(LiveSnapshot& snap) {
        int slot = findFirstController(-1);
        snap.engineRunning  = false;
        snap.vigemInstalled = vigem::isBusInstalled();
        snap.vigemPlugged   = false;
        snap.virtualSlot    = -1;
        snap.physicalSlot   = slot;
        snap.rumbleLarge    = 0;
        snap.rumbleSmall    = 0;

        if (slot >= 0) {
            XINPUT_STATE st{};
            if (xinput.getState(static_cast<DWORD>(slot), &st) == ERROR_SUCCESS) {
                bool sAB = shared.swapAB.load(std::memory_order_relaxed);
                bool sXY = shared.swapXY.load(std::memory_order_relaxed);
                snap.raw    = st.Gamepad;
                snap.mapped = st.Gamepad;
                snap.mapped.wButtons = remapButtons(st.Gamepad.wButtons, sAB, sXY);
                if (st.Gamepad.wButtons != 0) {
                    snap.lastRawButtons    = st.Gamepad.wButtons;
                    snap.lastMappedButtons = snap.mapped.wButtons;
                }
                return;
            }
        }
        snap.raw    = {};
        snap.mapped = {};
    }

    // Starts the 1000Hz ViGEmBus forwarding engine. Returns false if ViGEmBus is not available.
    bool start() {
        if (isRunning()) return true;
        if (!vigem::isBusInstalled()) {
            refreshIdleStatus();
            return false;
        }
        stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        shared.workerAlive.store(true, std::memory_order_release);
        workerThread = CreateThread(nullptr, 0, workerProc, this, 0, nullptr);
        if (!workerThread) {
            shared.workerAlive.store(false, std::memory_order_release);
            if (stopEvent) { CloseHandle(stopEvent); stopEvent = nullptr; }
            return false;
        }
        return true;
    }

    void stop() {
        if (!isRunning() && !workerThread) return;
        shared.workerAlive.store(false, std::memory_order_release);
        if (stopEvent) SetEvent(stopEvent);
        if (workerThread) {
            WaitForSingleObject(workerThread, 3000);
            CloseHandle(workerThread);
            workerThread = nullptr;
        }
        if (rumbleThread) {
            WaitForSingleObject(rumbleThread, 2000);
            CloseHandle(rumbleThread);
            rumbleThread = nullptr;
        }
        vpad.close();
        if (stopEvent) {
            CloseHandle(stopEvent);
            stopEvent = nullptr;
        }
        shared.rumbleLargeAtomic.store(0, std::memory_order_relaxed);
        shared.rumbleSmallAtomic.store(0, std::memory_order_relaxed);
        refreshIdleStatus();
    }

private:
    int findFirstController(int excludeSlot) {
        for (DWORD i = 0; i < 4; ++i) {
            if (static_cast<int>(i) == excludeSlot) continue;
            XINPUT_STATE st{};
            if (xinput.getState(i, &st) == ERROR_SUCCESS) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    static DWORD WINAPI rumbleProc(LPVOID param) {
        auto* self = static_cast<Engine*>(param);
        UCHAR largeMotor = 0, smallMotor = 0, led = 0;
        while (self->shared.workerAlive.load(std::memory_order_acquire)) {
            if (!self->vpad.waitNotification(self->stopEvent, largeMotor, smallMotor, led)) break;
            self->shared.rumbleLargeAtomic.store(largeMotor, std::memory_order_relaxed);
            self->shared.rumbleSmallAtomic.store(smallMotor, std::memory_order_relaxed);

            int slot = self->shared.physicalSlotAtomic.load(std::memory_order_acquire);
            if (slot >= 0 && self->xinput.setState) {
                XINPUT_VIBRATION vib{};
                if (self->shared.rumbleEnabled.load(std::memory_order_relaxed)) {
                    vib.wLeftMotorSpeed  = static_cast<WORD>(largeMotor) * 257u;
                    vib.wRightMotorSpeed = static_cast<WORD>(smallMotor) * 257u;
                }
                self->xinput.setState(static_cast<DWORD>(slot), &vib);
            }
        }
        return 0;
    }

    static DWORD WINAPI workerProc(LPVOID param) {
        auto* self = static_cast<Engine*>(param);
        timeBeginPeriod(1);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

        // Scan existing physical slots BEFORE plugging in virtual controller
        bool preConnected[4]{};
        int physicalSlot = -1;
        for (DWORD i = 0; i < 4; ++i) {
            XINPUT_STATE st{};
            if (self->xinput.getState(i, &st) == ERROR_SUCCESS) {
                preConnected[i] = true;
                if (physicalSlot < 0) physicalSlot = static_cast<int>(i);
            }
        }

        int virtualSlot = -1;
        if (self->vpad.connectBus() && self->vpad.plugIn()) {
            virtualSlot = self->vpad.queryUserIndex();
            if (virtualSlot < 0) {
                Sleep(250);
                for (DWORD i = 0; i < 4; ++i) {
                    XINPUT_STATE st{};
                    if (!preConnected[i] && self->xinput.getState(i, &st) == ERROR_SUCCESS) {
                        virtualSlot = static_cast<int>(i);
                        break;
                    }
                }
            }
            if (self->xinput.setState) {
                self->rumbleThread = CreateThread(nullptr, 0, rumbleProc, self, 0, nullptr);
            }
        }

        self->shared.physicalSlotAtomic.store(physicalSlot, std::memory_order_release);

        LiveSnapshot snap{};
        snap.engineRunning  = true;
        snap.vigemInstalled = true;
        snap.vigemPlugged   = self->vpad.isPluggedIn();
        snap.physicalSlot   = physicalSlot;
        snap.virtualSlot    = virtualSlot;
        self->shared.write(snap);

        DWORD lastPacket    = 0;
        bool  hasLastPacket = false;
        int   rescanTicks   = 0;
        bool  prevRumbleOn  = true;

        while (self->shared.workerAlive.load(std::memory_order_acquire)) {
            int hz = self->shared.pollHz.load(std::memory_order_relaxed);
            DWORD sleepMs = (hz >= 1000) ? 1 : static_cast<DWORD>(1000 / (hz > 0 ? hz : 1000));

            bool rumbleOn = self->shared.rumbleEnabled.load(std::memory_order_relaxed);
            if (!rumbleOn && prevRumbleOn && physicalSlot >= 0 && self->xinput.setState) {
                XINPUT_VIBRATION z{};
                self->xinput.setState(static_cast<DWORD>(physicalSlot), &z);
                self->shared.rumbleLargeAtomic.store(0, std::memory_order_relaxed);
                self->shared.rumbleSmallAtomic.store(0, std::memory_order_relaxed);
            }
            prevRumbleOn = rumbleOn;

            if (physicalSlot < 0) {
                rescanTicks += static_cast<int>(sleepMs);
                if (rescanTicks >= 250) {
                    rescanTicks = 0;
                    int found = self->findFirstController(virtualSlot);
                    if (found >= 0) {
                        physicalSlot = found;
                        self->shared.physicalSlotAtomic.store(physicalSlot, std::memory_order_release);
                        hasLastPacket = false;
                        self->shared.forceResubmit.store(true, std::memory_order_relaxed);
                        snap.physicalSlot = physicalSlot;
                        self->shared.write(snap);
                    }
                }
                Sleep(sleepMs);
                continue;
            }

            XINPUT_STATE state{};
            DWORD res = self->xinput.getState(static_cast<DWORD>(physicalSlot), &state);
            if (res != ERROR_SUCCESS) {
                if (self->vpad.isPluggedIn()) {
                    vigem::XusbReport neutral{};
                    self->vpad.submitReport(neutral);
                }
                physicalSlot = -1;
                self->shared.physicalSlotAtomic.store(-1, std::memory_order_release);
                hasLastPacket = false;
                snap.raw          = {};
                snap.mapped       = {};
                snap.physicalSlot = -1;
                snap.rumbleLarge  = 0;
                snap.rumbleSmall  = 0;
                self->shared.write(snap);
                Sleep(20);
                continue;
            }

            bool forceSubmit = self->shared.forceResubmit.exchange(false, std::memory_order_acq_rel);
            UCHAR rL = self->shared.rumbleLargeAtomic.load(std::memory_order_relaxed);
            UCHAR rS = self->shared.rumbleSmallAtomic.load(std::memory_order_relaxed);
            bool rumbleChanged = (rL != snap.rumbleLarge || rS != snap.rumbleSmall);

            if (forceSubmit || !hasLastPacket || state.dwPacketNumber != lastPacket || rumbleChanged) {
                lastPacket    = state.dwPacketNumber;
                hasLastPacket = true;

                bool sAB = self->shared.swapAB.load(std::memory_order_relaxed);
                bool sXY = self->shared.swapXY.load(std::memory_order_relaxed);

                XINPUT_GAMEPAD mapped = state.Gamepad;
                mapped.wButtons = remapButtons(state.Gamepad.wButtons, sAB, sXY);

                if (self->vpad.isPluggedIn()) {
                    vigem::XusbReport rep{};
                    rep.wButtons      = mapped.wButtons;
                    rep.bLeftTrigger  = mapped.bLeftTrigger;
                    rep.bRightTrigger = mapped.bRightTrigger;
                    rep.sThumbLX      = mapped.sThumbLX;
                    rep.sThumbLY      = mapped.sThumbLY;
                    rep.sThumbRX      = mapped.sThumbRX;
                    rep.sThumbRY      = mapped.sThumbRY;
                    self->vpad.submitReport(rep);
                }

                snap.raw          = state.Gamepad;
                snap.mapped       = mapped;
                snap.physicalSlot = physicalSlot;
                snap.virtualSlot  = virtualSlot;
                snap.vigemPlugged = self->vpad.isPluggedIn();
                snap.rumbleLarge  = rL;
                snap.rumbleSmall  = rS;
                if (state.Gamepad.wButtons != 0) {
                    snap.lastRawButtons    = state.Gamepad.wButtons;
                    snap.lastMappedButtons = mapped.wButtons;
                }
                self->shared.write(snap);
            }

            Sleep(sleepMs);
        }

        if (physicalSlot >= 0 && self->xinput.setState) {
            XINPUT_VIBRATION zeroVib{};
            self->xinput.setState(static_cast<DWORD>(physicalSlot), &zeroVib);
        }
        timeEndPeriod(1);
        return 0;
    }
};

// ---------------------------------------------------------------------------
// Shared Drawing Helpers (GDI+)
// ---------------------------------------------------------------------------
using namespace Gdiplus;

struct UiRect {
    float x, y, w, h;
    bool contains(float px, float py) const noexcept {
        return px >= x && px <= (x + w) && py >= y && py <= (y + h);
    }
};

namespace ui {

static void addRoundedRect(GraphicsPath& p, float x, float y, float w, float h, float r) {
    float d = r * 2.0f;
    if (d > w) d = w;
    if (d > h) d = h;
    p.AddArc(x, y, d, d, 180.0f, 90.0f);
    p.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    p.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    p.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    p.CloseFigure();
}

static void fillRoundRect(Graphics& g, const Brush& b, float x, float y, float w, float h, float r) {
    GraphicsPath p;
    addRoundedRect(p, x, y, w, h, r);
    g.FillPath(&b, &p);
}

static void drawRoundRect(Graphics& g, const Pen& pen, float x, float y, float w, float h, float r) {
    GraphicsPath p;
    addRoundedRect(p, x, y, w, h, r);
    g.DrawPath(&pen, &p);
}

static void drawCenteredText(Graphics& g, const wchar_t* text, const Font& font,
                             const Brush& brush, float x, float y, float w, float h) {
    StringFormat sf;
    sf.SetAlignment(StringAlignmentCenter);
    sf.SetLineAlignment(StringAlignmentCenter);
    RectF rc(x, y, w, h);
    g.DrawString(text, -1, &font, rc, &sf, &brush);
}

static HICON createAppIcon(bool active) {
    Bitmap bmp(32, 32, PixelFormat32bppARGB);
    Graphics g(&bmp);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.Clear(Color(0, 0, 0, 0));

    SolidBrush bg(active ? Color(255, 16, 185, 129) : Color(255, 71, 85, 105));
    fillRoundRect(g, bg, 1.0f, 1.0f, 30.0f, 30.0f, 8.0f);

    SolidBrush white(Color(255, 255, 255, 255));
    fillRoundRect(g, white, 5.0f, 10.0f, 22.0f, 12.0f, 5.0f);

    SolidBrush dark(Color(255, 15, 20, 30));
    g.FillRectangle(&dark, 8.5f, 14.5f, 5.0f, 2.0f);
    g.FillRectangle(&dark, 10.0f, 13.0f, 2.0f, 5.0f);
    g.FillEllipse(&dark, 19.5f, 12.5f, 2.4f, 2.4f);
    g.FillEllipse(&dark, 22.0f, 15.0f, 2.4f, 2.4f);
    g.FillEllipse(&dark, 19.5f, 17.5f, 2.4f, 2.4f);
    g.FillEllipse(&dark, 17.0f, 15.0f, 2.4f, 2.4f);

    HICON icon = nullptr;
    bmp.GetHICON(&icon);
    return icon;
}

static void formatButtonMask(USHORT mask, wchar_t* buf, size_t bufLen, bool physicalLabels) {
    struct Entry { USHORT bit; const wchar_t* xboxName; const wchar_t* switchPhys; };
    static constexpr Entry kEntries[] = {
        { 0x1000, L"A",       L"B (Bottom)" },
        { 0x2000, L"B",       L"A (Right)"  },
        { 0x4000, L"X",       L"Y (Left)"   },
        { 0x8000, L"Y",       L"X (Top)"    },
        { 0x0100, L"LB",      L"L / LB"     },
        { 0x0200, L"RB",      L"R / RB"     },
        { 0x0001, L"D-Up",    L"D-Up"       },
        { 0x0002, L"D-Down",  L"D-Down"     },
        { 0x0004, L"D-Left",  L"D-Left"     },
        { 0x0008, L"D-Right", L"D-Right"    },
        { 0x0010, L"Start",   L"+ / Start"  },
        { 0x0020, L"Back",    L"- / Back"   },
        { 0x0040, L"L3",      L"L3"         },
        { 0x0080, L"R3",      L"R3"         },
        { 0x0400, L"Guide",   L"Home"       }
    };

    buf[0] = L'\0';
    size_t pos = 0;
    for (const auto& e : kEntries) {
        if (mask & e.bit) {
            const wchar_t* name = physicalLabels ? e.switchPhys : e.xboxName;
            if (pos > 0 && pos + 3 < bufLen) {
                pos += static_cast<size_t>(std::swprintf(buf + pos, bufLen - pos, L" + "));
            }
            if (pos + 2 < bufLen) {
                pos += static_cast<size_t>(std::swprintf(buf + pos, bufLen - pos, L"%ls", name));
            }
        }
    }
}

} // namespace ui

// ---------------------------------------------------------------------------
// Application Controller: Compact Settings Window + System Tray + Tester Window
// ---------------------------------------------------------------------------
static constexpr int  kSettingsW  = 436;
static constexpr int  kSettingsH  = 490;
static constexpr int  kTesterW    = 820;
static constexpr int  kTesterH    = 505;
static constexpr UINT kTimerMain  = 1;
static constexpr UINT kTimerTest  = 2;
static constexpr UINT kWmTray     = WM_APP + 100;

enum MenuId {
    kCmdOpenSettings = 1001,
    kCmdOpenTester   = 1002,
    kCmdToggleStart  = 1003,
    kCmdToggleAB     = 1004,
    kCmdToggleXY     = 1005,
    kCmdToggleRumble = 1006,
    kCmdExit         = 1007
};

enum MainHit {
    kMainNone = 0,
    kMainSwapAB,
    kMainSwapXY,
    kMainRumble,
    kMainHz250,
    kMainHz500,
    kMainHz1000,
    kMainPrimary,   // Start -> Tray (when stopped) OR Hide to Tray (when running)
    kMainStop,      // Stop (when running)
    kMainTester,    // Open Live Controller Tester window
    kMainQuit,      // Exit completely
    kMainVigemLink
};

struct App {
    HINSTANCE       hInst       = nullptr;
    Engine          engine;
    HWND            mainHwnd    = nullptr;
    HWND            testerHwnd  = nullptr;
    HICON           iconActive  = nullptr;
    HICON           iconIdle    = nullptr;
    NOTIFYICONDATAW trayData{};
    bool            trayAdded   = false;
    bool            inTray      = false;
    bool            quitting    = false;

    float           dpiScale    = 1.0f;

    // Main Settings Window state
    MainHit         mainHover   = kMainNone;
    uint32_t        mainLastSeq = 0xFFFFFFFFu;
    LiveSnapshot    mainSnap{};
    bool            mainDirty   = true;
    HBITMAP         mainBmp     = nullptr;
    int             mainBufW    = 0;
    int             mainBufH    = 0;

    // Controller Tester Window state
    uint32_t        testLastSeq = 0xFFFFFFFFu;
    LiveSnapshot    testSnap{};
    bool            testDirty   = true;
    HBITMAP         testBmp     = nullptr;
    int             testBufW    = 0;
    int             testBufH    = 0;

    // Settings Window logical layout
    UiRect rcStatusPill  { 20,  62, 396, 34 };
    UiRect rcSwapAB      { 20, 110, 396, 52 };
    UiRect rcSwapXY      { 20, 170, 396, 52 };
    UiRect rcRumble      { 20, 230, 396, 52 };
    UiRect rcHz250       { 216, 299, 60, 28 };
    UiRect rcHz500       { 282, 299, 60, 28 };
    UiRect rcHz1000      { 348, 299, 60, 28 };
    UiRect rcPrimaryFull { 20, 354, 396, 46 };
    UiRect rcPrimaryHalf { 20, 354, 248, 46 };
    UiRect rcStopHalf    { 278, 354, 138, 46 };
    UiRect rcTesterBtn   { 20, 412, 286, 40 };
    UiRect rcQuitBtn     { 316, 412, 100, 40 };

    // --- System Tray ---
    void ensureTrayIcon() {
        bool running = engine.isRunning();
        if (!trayAdded) {
            ZeroMemory(&trayData, sizeof(trayData));
            trayData.cbSize           = sizeof(trayData);
            trayData.hWnd             = mainHwnd;
            trayData.uID              = 1;
            trayData.uFlags           = NIF_ICON | NIF_MESSAGE | NIF_TIP;
            trayData.uCallbackMessage = kWmTray;
            trayData.hIcon            = running ? iconActive : iconIdle;
            std::swprintf(trayData.szTip, 128, L"SwitchSwapper - %ls",
                          running ? L"Active (1000 Hz)" : L"Stopped");
            Shell_NotifyIconW(NIM_ADD, &trayData);
            trayAdded = true;
        } else {
            trayData.uFlags = NIF_ICON | NIF_TIP;
            trayData.hIcon  = running ? iconActive : iconIdle;
            std::swprintf(trayData.szTip, 128, L"SwitchSwapper - %ls",
                          running ? L"Active" : L"Stopped");
            Shell_NotifyIconW(NIM_MODIFY, &trayData);
        }
    }

    void removeTrayIcon() {
        if (!trayAdded) return;
        Shell_NotifyIconW(NIM_DELETE, &trayData);
        trayAdded = false;
    }

    void hideToTray(bool showBalloon) {
        ensureTrayIcon();
        if (showBalloon) {
            trayData.uFlags      = NIF_INFO;
            trayData.dwInfoFlags = NIIF_INFO;
            std::swprintf(trayData.szInfoTitle, 64, L"SwitchSwapper is Running");
            std::swprintf(trayData.szInfo, 256,
                          L"A\u2194B / X\u2194Y remapping is active in the background. Right-click the tray icon for Settings or Controller Tester.");
            Shell_NotifyIconW(NIM_MODIFY, &trayData);
        }
        ShowWindow(mainHwnd, SW_HIDE);
        inTray = true;
    }

    void restoreSettings() {
        ShowWindow(mainHwnd, SW_SHOW);
        ShowWindow(mainHwnd, SW_RESTORE);
        SetForegroundWindow(mainHwnd);
        inTray    = false;
        mainDirty = true;
        InvalidateRect(mainHwnd, nullptr, FALSE);
    }

    void openTesterWindow() {
        if (testerHwnd && IsWindow(testerHwnd)) {
            ShowWindow(testerHwnd, SW_SHOW);
            ShowWindow(testerHwnd, SW_RESTORE);
            SetForegroundWindow(testerHwnd);
            return;
        }

        DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        RECT wr{ 0, 0,
                 static_cast<LONG>(kTesterW * dpiScale),
                 static_cast<LONG>(kTesterH * dpiScale) };
        AdjustWindowRectEx(&wr, style, FALSE, 0);

        int winW = wr.right - wr.left;
        int winH = wr.bottom - wr.top;
        int scrW = GetSystemMetrics(SM_CXSCREEN);
        int scrH = GetSystemMetrics(SM_CYSCREEN);

        testerHwnd = CreateWindowExW(
            0, L"SwitchSwapperTesterClass", L"SwitchSwapper \u2014 Live Controller Tester",
            style, (scrW - winW) / 2, (scrH - winH) / 2, winW, winH,
            nullptr, nullptr, hInst, this);

        if (testerHwnd) {
            ShowWindow(testerHwnd, SW_SHOW);
            UpdateWindow(testerHwnd);
        }
    }

    void showTrayMenu() {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        bool running = engine.isRunning();
        bool sAB     = engine.shared.swapAB.load(std::memory_order_relaxed);
        bool sXY     = engine.shared.swapXY.load(std::memory_order_relaxed);
        bool rmb     = engine.shared.rumbleEnabled.load(std::memory_order_relaxed);

        AppendMenuW(menu, MF_STRING, kCmdOpenSettings, L"Open Settings");
        AppendMenuW(menu, MF_STRING, kCmdOpenTester,   L"Controller Tester (Live Buttons)");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (sAB ? MF_CHECKED : 0), kCmdToggleAB,     L"Swap A \u2194 B");
        AppendMenuW(menu, MF_STRING | (sXY ? MF_CHECKED : 0), kCmdToggleXY,     L"Swap X \u2194 Y");
        AppendMenuW(menu, MF_STRING | (rmb ? MF_CHECKED : 0), kCmdToggleRumble, L"Rumble");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kCmdToggleStart, running ? L"Stop Remapper" : L"Start Remapper");
        AppendMenuW(menu, MF_STRING, kCmdExit,        L"Quit");

        POINT pt{};
        GetCursorPos(&pt);
        SetForegroundWindow(mainHwnd);
        TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, mainHwnd, nullptr);
        DestroyMenu(menu);
    }

    void startAndTray() {
        if (!engine.start()) {
            mainDirty = true;
            InvalidateRect(mainHwnd, nullptr, FALSE);
            int res = MessageBoxW(
                mainHwnd,
                L"ViGEmBus driver was not detected on your system.\n\n"
                L"Please install ViGEmBus first so SwitchSwapper can create a virtual Xbox 360 controller.\n\n"
                L"Open the official ViGEmBus download page now?",
                L"SwitchSwapper - ViGEmBus Required",
                MB_ICONWARNING | MB_YESNO);
            if (res == IDYES) {
                ShellExecuteW(nullptr, L"open", L"https://github.com/nefarius/ViGEmBus/releases",
                              nullptr, nullptr, SW_SHOWNORMAL);
            }
            return;
        }
        SendMessageW(mainHwnd, WM_SETICON, ICON_BIG,   reinterpret_cast<LPARAM>(iconActive));
        SendMessageW(mainHwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(iconActive));
        hideToTray(true);
    }

    void stopEngine() {
        engine.stop();
        SendMessageW(mainHwnd, WM_SETICON, ICON_BIG,   reinterpret_cast<LPARAM>(iconIdle));
        SendMessageW(mainHwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(iconIdle));
        if (trayAdded) ensureTrayIcon();
        mainDirty = true;
        InvalidateRect(mainHwnd, nullptr, FALSE);
    }

    void quitAll() {
        quitting = true;
        if (testerHwnd && IsWindow(testerHwnd)) {
            DestroyWindow(testerHwnd);
            testerHwnd = nullptr;
        }
        DestroyWindow(mainHwnd);
    }

    // -----------------------------------------------------------------------
    // Render 1: Compact Settings Window
    // -----------------------------------------------------------------------
    void drawSettingRow(Graphics& g, const UiRect& rc, const wchar_t* title,
                        const wchar_t* subtitle, bool on, bool hovered) {
        SolidBrush bg(hovered ? Color(255, 29, 39, 58) : Color(255, 21, 28, 42));
        Pen border(on ? Color(170, 16, 185, 129) : Color(255, 42, 54, 78), 1.4f);
        ui::fillRoundRect(g, bg, rc.x, rc.y, rc.w, rc.h, 12.0f);
        ui::drawRoundRect(g, border, rc.x, rc.y, rc.w, rc.h, 12.0f);

        FontFamily ff(L"Segoe UI");
        Font fTitle(&ff, 10.5f, FontStyleBold, UnitPoint);
        Font fSub(&ff, 8.2f, FontStyleRegular, UnitPoint);
        SolidBrush txtMain(Color(255, 241, 245, 249));
        SolidBrush txtMuted(Color(255, 138, 154, 180));

        g.DrawString(title,    -1, &fTitle, PointF(rc.x + 14.0f, rc.y + 8.0f),  &txtMain);
        g.DrawString(subtitle, -1, &fSub,   PointF(rc.x + 14.0f, rc.y + 28.0f), &txtMuted);

        // Toggle switch
        float swW = 42.0f, swH = 22.0f;
        float swX = rc.x + rc.w - swW - 14.0f;
        float swY = rc.y + (rc.h - swH) * 0.5f;
        SolidBrush track(on ? Color(255, 16, 185, 129) : Color(255, 56, 68, 92));
        ui::fillRoundRect(g, track, swX, swY, swW, swH, 11.0f);

        float kx = on ? (swX + swW - 19.0f) : (swX + 3.0f);
        SolidBrush knob(Color(255, 255, 255, 255));
        g.FillEllipse(&knob, kx, swY + 3.0f, 16.0f, 16.0f);
    }

    void renderMain(Graphics& g) {
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        g.ScaleTransform(dpiScale, dpiScale);

        g.Clear(Color(255, 15, 20, 30));

        FontFamily ff(L"Segoe UI");
        Font fTitle(&ff, 16.0f, FontStyleBold, UnitPoint);
        Font fSub(&ff, 8.6f, FontStyleRegular, UnitPoint);
        Font fBtn(&ff, 10.5f, FontStyleBold, UnitPoint);
        Font fSmallBold(&ff, 8.5f, FontStyleBold, UnitPoint);
        Font fTiny(&ff, 8.0f, FontStyleRegular, UnitPoint);

        SolidBrush white(Color(255, 241, 245, 249));
        SolidBrush muted(Color(255, 138, 154, 180));

        // Header
        g.DrawString(L"SwitchSwapper", -1, &fTitle, PointF(20.0f, 14.0f), &white);
        g.DrawString(L"Low-Latency Nintendo Switch \u2192 Xbox Remapper", -1, &fSub, PointF(21.0f, 41.0f), &muted);

        // Status Pill
        bool running = engine.isRunning();
        {
            Color bg, border, dot, txtCol;
            wchar_t msg[128];

            if (!mainSnap.vigemInstalled) {
                bg     = (mainHover == kMainVigemLink) ? Color(255, 76, 36, 28) : Color(255, 58, 28, 24);
                border = Color(255, 249, 115, 22);
                dot    = Color(255, 249, 115, 22);
                txtCol = Color(255, 255, 237, 213);
                std::swprintf(msg, 128, L"ViGEmBus Missing \u2022 Click here to download driver \u2197");
            } else if (running && mainSnap.physicalSlot >= 0) {
                bg     = Color(255, 16, 46, 40);
                border = Color(255, 16, 185, 129);
                dot    = Color(255, 34, 197, 94);
                txtCol = Color(255, 209, 250, 229);
                std::swprintf(msg, 128, L"RUNNING \u2022 Phys Slot %d \u2192 Virtual Xbox Slot %d",
                              mainSnap.physicalSlot, mainSnap.virtualSlot);
            } else if (running) {
                bg     = Color(255, 48, 40, 20);
                border = Color(255, 234, 179, 8);
                dot    = Color(255, 250, 204, 21);
                txtCol = Color(255, 254, 249, 195);
                std::swprintf(msg, 128, L"RUNNING \u2022 Waiting for Bluetooth controller...");
            } else if (mainSnap.physicalSlot >= 0) {
                bg     = Color(255, 24, 33, 50);
                border = Color(255, 56, 189, 248);
                dot    = Color(255, 56, 189, 248);
                txtCol = Color(255, 224, 242, 254);
                std::swprintf(msg, 128, L"READY \u2022 Controller detected on Slot %d (Press Start)",
                              mainSnap.physicalSlot);
            } else {
                bg     = Color(255, 24, 31, 46);
                border = Color(255, 58, 72, 100);
                dot    = Color(255, 148, 163, 184);
                txtCol = Color(255, 190, 204, 224);
                std::swprintf(msg, 128, L"STOPPED \u2022 Connect controller & press Start");
            }

            SolidBrush bBg(bg);
            Pen bPen(border, 1.4f);
            ui::fillRoundRect(g, bBg, rcStatusPill.x, rcStatusPill.y, rcStatusPill.w, rcStatusPill.h, 10.0f);
            ui::drawRoundRect(g, bPen, rcStatusPill.x, rcStatusPill.y, rcStatusPill.w, rcStatusPill.h, 10.0f);

            SolidBrush bDot(dot);
            g.FillEllipse(&bDot, rcStatusPill.x + 12.0f, rcStatusPill.y + 12.0f, 10.0f, 10.0f);

            SolidBrush bTxt(txtCol);
            StringFormat sf;
            sf.SetAlignment(StringAlignmentNear);
            sf.SetLineAlignment(StringAlignmentCenter);
            RectF tr(rcStatusPill.x + 28.0f, rcStatusPill.y, rcStatusPill.w - 34.0f, rcStatusPill.h);
            g.DrawString(msg, -1, &fSmallBold, tr, &sf, &bTxt);
        }

        // Settings Rows
        bool sAB = engine.shared.swapAB.load(std::memory_order_relaxed);
        bool sXY = engine.shared.swapXY.load(std::memory_order_relaxed);
        bool rmb = engine.shared.rumbleEnabled.load(std::memory_order_relaxed);
        int  hz  = engine.shared.pollHz.load(std::memory_order_relaxed);

        drawSettingRow(g, rcSwapAB, L"Swap A \u2194 B",
                       L"Matches Nintendo East (A) & South (B) labels", sAB, mainHover == kMainSwapAB);
        drawSettingRow(g, rcSwapXY, L"Swap X \u2194 Y",
                       L"Matches Nintendo North (X) & West (Y) labels", sXY, mainHover == kMainSwapXY);
        drawSettingRow(g, rcRumble, L"Rumble Forwarding",
                       L"Pass in-game vibration back to your controller", rmb, mainHover == kMainRumble);

        // Polling Rate Row
        {
            UiRect row{ 20, 290, 396, 46 };
            SolidBrush bg(Color(255, 21, 28, 42));
            Pen border(Color(255, 42, 54, 78), 1.4f);
            ui::fillRoundRect(g, bg, row.x, row.y, row.w, row.h, 12.0f);
            ui::drawRoundRect(g, border, row.x, row.y, row.w, row.h, 12.0f);

            Font fRow(&ff, 10.0f, FontStyleBold, UnitPoint);
            StringFormat sf;
            sf.SetAlignment(StringAlignmentNear);
            sf.SetLineAlignment(StringAlignmentCenter);
            RectF lblRc(row.x + 14.0f, row.y, 175.0f, row.h);
            g.DrawString(L"Polling Speed", -1, &fRow, lblRc, &sf, &white);

            auto drawHzPill = [&](const UiRect& r, const wchar_t* lbl, bool sel, bool hov) {
                SolidBrush b(sel ? Color(255, 16, 185, 129)
                                 : (hov ? Color(255, 40, 52, 74) : Color(255, 28, 36, 54)));
                ui::fillRoundRect(g, b, r.x, r.y, r.w, r.h, 7.0f);
                SolidBrush t(sel ? Color(255, 10, 14, 22) : Color(255, 190, 204, 224));
                ui::drawCenteredText(g, lbl, fSmallBold, t, r.x, r.y, r.w, r.h);
            };
            drawHzPill(rcHz250,  L"250Hz",  hz == 250,  mainHover == kMainHz250);
            drawHzPill(rcHz500,  L"500Hz",  hz == 500,  mainHover == kMainHz500);
            drawHzPill(rcHz1000, L"1000Hz", hz == 1000, mainHover == kMainHz1000);
        }

        // Primary Start / Hide to Tray + Stop Buttons
        if (!running) {
            SolidBrush bg(mainHover == kMainPrimary ? Color(255, 20, 204, 142) : Color(255, 16, 185, 129));
            ui::fillRoundRect(g, bg, rcPrimaryFull.x, rcPrimaryFull.y, rcPrimaryFull.w, rcPrimaryFull.h, 12.0f);
            SolidBrush txt(Color(255, 8, 16, 22));
            ui::drawCenteredText(g, L"\u25B6   Start & Hide to System Tray", fBtn, txt,
                                 rcPrimaryFull.x, rcPrimaryFull.y, rcPrimaryFull.w, rcPrimaryFull.h);
        } else {
            SolidBrush bg(mainHover == kMainPrimary ? Color(255, 20, 204, 142) : Color(255, 16, 185, 129));
            ui::fillRoundRect(g, bg, rcPrimaryHalf.x, rcPrimaryHalf.y, rcPrimaryHalf.w, rcPrimaryHalf.h, 12.0f);
            SolidBrush txt(Color(255, 8, 16, 22));
            ui::drawCenteredText(g, L"\u25BC  Hide to Tray", fBtn, txt,
                                 rcPrimaryHalf.x, rcPrimaryHalf.y, rcPrimaryHalf.w, rcPrimaryHalf.h);

            SolidBrush stopBg(mainHover == kMainStop ? Color(255, 185, 38, 48) : Color(255, 130, 32, 42));
            Pen stopPen(Color(255, 239, 68, 68), 1.4f);
            ui::fillRoundRect(g, stopBg, rcStopHalf.x, rcStopHalf.y, rcStopHalf.w, rcStopHalf.h, 12.0f);
            ui::drawRoundRect(g, stopPen, rcStopHalf.x, rcStopHalf.y, rcStopHalf.w, rcStopHalf.h, 12.0f);
            ui::drawCenteredText(g, L"\u25A0  Stop", fBtn, white,
                                 rcStopHalf.x, rcStopHalf.y, rcStopHalf.w, rcStopHalf.h);
        }

        // Bottom Row: Open Controller Tester + Quit
        {
            SolidBrush tBg(mainHover == kMainTester ? Color(255, 34, 48, 72) : Color(255, 22, 30, 46));
            Pen tPen(mainHover == kMainTester ? Color(255, 56, 189, 248) : Color(255, 52, 68, 96), 1.4f);
            ui::fillRoundRect(g, tBg, rcTesterBtn.x, rcTesterBtn.y, rcTesterBtn.w, rcTesterBtn.h, 10.0f);
            ui::drawRoundRect(g, tPen, rcTesterBtn.x, rcTesterBtn.y, rcTesterBtn.w, rcTesterBtn.h, 10.0f);
            SolidBrush cyanTxt(Color(255, 125, 211, 252));
            ui::drawCenteredText(g, L"Controller Tester (Show Live Keys)", fSmallBold, cyanTxt,
                                 rcTesterBtn.x, rcTesterBtn.y, rcTesterBtn.w, rcTesterBtn.h);

            SolidBrush qBg(mainHover == kMainQuit ? Color(255, 44, 34, 44) : Color(255, 22, 30, 46));
            Pen qPen(mainHover == kMainQuit ? Color(255, 239, 68, 68) : Color(255, 52, 68, 96), 1.3f);
            ui::fillRoundRect(g, qBg, rcQuitBtn.x, rcQuitBtn.y, rcQuitBtn.w, rcQuitBtn.h, 10.0f);
            ui::drawRoundRect(g, qPen, rcQuitBtn.x, rcQuitBtn.y, rcQuitBtn.w, rcQuitBtn.h, 10.0f);
            ui::drawCenteredText(g, L"Quit", fSmallBold, muted,
                                 rcQuitBtn.x, rcQuitBtn.y, rcQuitBtn.w, rcQuitBtn.h);
        }

        // Tiny footer tip
        ui::drawCenteredText(g, L"Tip: Use HidHide to hide your physical controller from games.",
                             fTiny, muted, 16.0f, 460.0f, 404.0f, 20.0f);
    }

    // -----------------------------------------------------------------------
    // Render 2: On-Demand Live Controller Tester Window
    // -----------------------------------------------------------------------
    void drawFaceButton(Graphics& g, float cx, float cy, float radius,
                        const wchar_t* outLetter, const wchar_t* rawHint,
                        Color accent, bool pressed, bool isSwapped) {
        if (pressed) {
            SolidBrush glow1(Color(45, accent.GetR(), accent.GetG(), accent.GetB()));
            SolidBrush glow2(Color(95, accent.GetR(), accent.GetG(), accent.GetB()));
            g.FillEllipse(&glow1, cx - radius - 11.0f, cy - radius - 11.0f, (radius + 11.0f) * 2.0f, (radius + 11.0f) * 2.0f);
            g.FillEllipse(&glow2, cx - radius - 5.0f, cy - radius - 5.0f, (radius + 5.0f) * 2.0f, (radius + 5.0f) * 2.0f);
        }
        SolidBrush fill(pressed ? accent : Color(255, 24, 33, 50));
        Pen ring(pressed ? Color(255, 255, 255, 255) : Color(190, accent.GetR(), accent.GetG(), accent.GetB()),
                 pressed ? 2.6f : 2.0f);
        g.FillEllipse(&fill, cx - radius, cy - radius, radius * 2.0f, radius * 2.0f);
        g.DrawEllipse(&ring, cx - radius, cy - radius, radius * 2.0f, radius * 2.0f);

        FontFamily ff(L"Segoe UI");
        Font fBig(&ff, 14.5f, FontStyleBold, UnitPoint);
        SolidBrush txt(pressed ? Color(255, 10, 14, 22) : Color(255, 241, 245, 249));
        ui::drawCenteredText(g, outLetter, fBig, txt,
                             cx - radius, cy - radius - (isSwapped ? 4.0f : 0.0f),
                             radius * 2.0f, radius * 2.0f);

        if (isSwapped && rawHint) {
            Font fSub(&ff, 7.2f, FontStyleRegular, UnitPoint);
            SolidBrush subTxt(pressed ? Color(210, 10, 14, 22) : Color(255, 138, 154, 180));
            ui::drawCenteredText(g, rawHint, fSub, subTxt, cx - radius, cy + 7.0f, radius * 2.0f, 14.0f);
        }
    }

    void drawStick(Graphics& g, float cx, float cy, float r,
                   SHORT sx, SHORT sy, bool clicked, const wchar_t* label) {
        SolidBrush well(Color(255, 16, 22, 34));
        Pen wellPen(clicked ? Color(255, 56, 189, 248) : Color(255, 52, 68, 96), clicked ? 2.5f : 1.6f);
        g.FillEllipse(&well, cx - r, cy - r, r * 2.0f, r * 2.0f);
        g.DrawEllipse(&wellPen, cx - r, cy - r, r * 2.0f, r * 2.0f);

        Pen crossPen(Color(70, 120, 140, 175), 1.0f);
        g.DrawLine(&crossPen, cx - r + 8.0f, cy, cx + r - 8.0f, cy);
        g.DrawLine(&crossPen, cx, cy - r + 8.0f, cx, cy + r - 8.0f);

        float nx = static_cast<float>(sx) / 32767.0f;
        float ny = -static_cast<float>(sy) / 32767.0f;
        float mag = std::sqrt(nx * nx + ny * ny);
        if (mag > 1.0f) { nx /= mag; ny /= mag; }

        float travel = r - 15.0f;
        float kx = cx + nx * travel;
        float ky = cy + ny * travel;
        float kr = 14.0f;
        bool moved = (mag > 0.12f);

        if (clicked || moved) {
            SolidBrush glow(Color(65, 56, 189, 248));
            g.FillEllipse(&glow, kx - kr - 5.0f, ky - kr - 5.0f, (kr + 5.0f) * 2.0f, (kr + 5.0f) * 2.0f);
        }
        SolidBrush knob(clicked ? Color(255, 56, 189, 248)
                                : (moved ? Color(255, 56, 145, 220) : Color(255, 42, 54, 78)));
        Pen knobPen(Color(255, 186, 230, 253), clicked ? 2.2f : 1.3f);
        g.FillEllipse(&knob, kx - kr, ky - kr, kr * 2.0f, kr * 2.0f);
        g.DrawEllipse(&knobPen, kx - kr, ky - kr, kr * 2.0f, kr * 2.0f);

        FontFamily ff(L"Segoe UI");
        Font f(&ff, 8.2f, FontStyleBold, UnitPoint);
        SolidBrush txt(clicked ? Color(255, 10, 14, 22) : Color(255, 210, 225, 245));
        ui::drawCenteredText(g, label, f, txt, kx - kr, ky - kr, kr * 2.0f, kr * 2.0f);
    }

    void drawDpad(Graphics& g, float cx, float cy, USHORT buttons) {
        float arm = 22.0f, thk = 20.0f;
        SolidBrush base(Color(255, 20, 28, 42));
        g.FillRectangle(&base, cx - thk * 0.5f, cy - thk * 0.5f, thk, thk);

        auto drawArm = [&](float x, float y, float w, float h, bool pressed, const wchar_t* arrow) {
            if (pressed) {
                SolidBrush glow(Color(75, 56, 189, 248));
                ui::fillRoundRect(g, glow, x - 3.0f, y - 3.0f, w + 6.0f, h + 6.0f, 6.0f);
            }
            SolidBrush fill(pressed ? Color(255, 56, 189, 248) : Color(255, 26, 36, 54));
            Pen pen(pressed ? Color(255, 255, 255, 255) : Color(255, 58, 74, 104), 1.4f);
            ui::fillRoundRect(g, fill, x, y, w, h, 4.0f);
            ui::drawRoundRect(g, pen, x, y, w, h, 4.0f);

            FontFamily ff(L"Segoe UI");
            Font f(&ff, 8.0f, FontStyleBold, UnitPoint);
            SolidBrush txt(pressed ? Color(255, 10, 14, 22) : Color(255, 130, 148, 178));
            ui::drawCenteredText(g, arrow, f, txt, x, y, w, h);
        };

        drawArm(cx - thk * 0.5f, cy - thk * 0.5f - arm, thk, arm + 2.0f, (buttons & 0x0001) != 0, L"\u25B2");
        drawArm(cx - thk * 0.5f, cy + thk * 0.5f - 2.0f, thk, arm + 2.0f, (buttons & 0x0002) != 0, L"\u25BC");
        drawArm(cx - thk * 0.5f - arm, cy - thk * 0.5f, arm + 2.0f, thk, (buttons & 0x0004) != 0, L"\u25C0");
        drawArm(cx + thk * 0.5f - 2.0f, cy - thk * 0.5f, arm + 2.0f, thk, (buttons & 0x0008) != 0, L"\u25B6");
    }

    void drawTriggerBar(Graphics& g, float x, float y, float w, float h, BYTE value, const wchar_t* label) {
        float pct = static_cast<float>(value) / 255.0f;
        SolidBrush bg(Color(255, 20, 28, 42));
        Pen border(pct > 0.05f ? Color(255, 56, 189, 248) : Color(255, 52, 68, 96), 1.5f);
        ui::fillRoundRect(g, bg, x, y, w, h, 7.0f);
        if (pct > 0.01f) {
            SolidBrush fill(Color(255, 56, 189, 248));
            ui::fillRoundRect(g, fill, x + 1.5f, y + 1.5f, (w - 3.0f) * pct, h - 3.0f, 5.5f);
        }
        ui::drawRoundRect(g, border, x, y, w, h, 7.0f);

        wchar_t txtBuf[32];
        std::swprintf(txtBuf, 32, L"%ls  %d%%", label, static_cast<int>(pct * 100.0f + 0.5f));
        FontFamily ff(L"Segoe UI");
        Font f(&ff, 8.8f, FontStyleBold, UnitPoint);
        SolidBrush txt(pct > 0.55f ? Color(255, 10, 14, 22) : Color(255, 215, 226, 242));
        ui::drawCenteredText(g, txtBuf, f, txt, x, y, w, h);
    }

    void drawBumper(Graphics& g, float x, float y, float w, float h, bool pressed, const wchar_t* label) {
        if (pressed) {
            SolidBrush glow(Color(75, 56, 189, 248));
            ui::fillRoundRect(g, glow, x - 4.0f, y - 4.0f, w + 8.0f, h + 8.0f, 10.0f);
        }
        SolidBrush fill(pressed ? Color(255, 56, 189, 248) : Color(255, 26, 36, 54));
        Pen pen(pressed ? Color(255, 255, 255, 255) : Color(255, 62, 78, 108), 1.6f);
        ui::fillRoundRect(g, fill, x, y, w, h, 8.0f);
        ui::drawRoundRect(g, pen, x, y, w, h, 8.0f);

        FontFamily ff(L"Segoe UI");
        Font f(&ff, 9.5f, FontStyleBold, UnitPoint);
        SolidBrush txt(pressed ? Color(255, 10, 14, 22) : Color(255, 210, 222, 240));
        ui::drawCenteredText(g, label, f, txt, x, y, w, h);
    }

    void renderTester(Graphics& g) {
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        g.ScaleTransform(dpiScale, dpiScale);

        g.Clear(Color(255, 15, 20, 30));

        FontFamily ff(L"Segoe UI");
        Font fSmallBold(&ff, 8.6f, FontStyleBold, UnitPoint);
        Font fSmall(&ff, 8.4f, FontStyleRegular, UnitPoint);
        Font fTag(&ff, 7.6f, FontStyleBold, UnitPoint);
        Font fVal(&ff, 10.5f, FontStyleBold, UnitPoint);

        SolidBrush mutedBrush(Color(255, 138, 154, 180));
        SolidBrush cardBg(Color(255, 21, 28, 42));
        Pen cardBorder(Color(255, 38, 50, 74), 1.4f);

        bool swapAB = engine.shared.swapAB.load(std::memory_order_relaxed);
        bool swapXY = engine.shared.swapXY.load(std::memory_order_relaxed);

        // Main visualizer card
        ui::fillRoundRect(g, cardBg, 20.0f, 18.0f, 780.0f, 356.0f, 16.0f);
        ui::drawRoundRect(g, cardBorder, 20.0f, 18.0f, 780.0f, 356.0f, 16.0f);

        // Status chip top-left of card
        {
            wchar_t hdr[128];
            if (testSnap.physicalSlot >= 0) {
                std::swprintf(hdr, 128, L"LIVE INPUT \u2022 Physical Slot %d  (%ls)",
                              testSnap.physicalSlot,
                              testSnap.engineRunning ? L"Remapper Active" : L"Preview Only - Press Start to Activate");
            } else {
                std::swprintf(hdr, 128, L"NO CONTROLLER DETECTED \u2022 Connect your Bluetooth controller");
            }
            SolidBrush col(testSnap.physicalSlot >= 0 ? Color(255, 52, 211, 153) : Color(255, 250, 204, 21));
            g.DrawString(hdr, -1, &fSmallBold, PointF(38.0f, 30.0f), &col);
        }

        // Controller Silhouette
        {
            SolidBrush bodyBrush(Color(255, 29, 39, 58));
            Pen bodyPen(Color(255, 56, 73, 106), 2.0f);
            ui::fillRoundRect(g, bodyBrush, 126.0f, 114.0f, 568.0f, 224.0f, 86.0f);
            ui::drawRoundRect(g, bodyPen,   126.0f, 114.0f, 568.0f, 224.0f, 86.0f);

            Pen innerPen(Color(60, 148, 163, 184), 1.0f);
            ui::drawRoundRect(g, innerPen, 132.0f, 120.0f, 556.0f, 212.0f, 80.0f);
        }

        const USHORT rawBtn = testSnap.raw.wButtons;
        const USHORT outBtn = testSnap.mapped.wButtons;

        drawTriggerBar(g, 166.0f, 56.0f, 140.0f, 22.0f, testSnap.raw.bLeftTrigger,  L"LT / ZL");
        drawTriggerBar(g, 514.0f, 56.0f, 140.0f, 22.0f, testSnap.raw.bRightTrigger, L"RT / ZR");

        drawBumper(g, 176.0f, 86.0f, 120.0f, 24.0f, (rawBtn & 0x0100) != 0, L"LB / L");
        drawBumper(g, 524.0f, 86.0f, 120.0f, 24.0f, (rawBtn & 0x0200) != 0, L"RB / R");

        drawStick(g, 226.0f, 190.0f, 44.0f, testSnap.raw.sThumbLX, testSnap.raw.sThumbLY, (rawBtn & 0x0040) != 0, L"L3");
        drawDpad(g, 316.0f, 274.0f, rawBtn);
        drawStick(g, 504.0f, 274.0f, 44.0f, testSnap.raw.sThumbRX, testSnap.raw.sThumbRY, (rawBtn & 0x0080) != 0, L"R3");

        // Center System Buttons
        {
            auto drawSysBtn = [&](float cx, float cy, float rx, float ry, bool pressed, const wchar_t* lbl) {
                if (pressed) {
                    SolidBrush glow(Color(80, 56, 189, 248));
                    g.FillEllipse(&glow, cx - rx - 5.0f, cy - ry - 5.0f, (rx + 5.0f) * 2.0f, (ry + 5.0f) * 2.0f);
                }
                SolidBrush fill(pressed ? Color(255, 56, 189, 248) : Color(255, 22, 30, 46));
                Pen pen(pressed ? Color(255, 255, 255, 255) : Color(255, 68, 86, 118), 1.5f);
                g.FillEllipse(&fill, cx - rx, cy - ry, rx * 2.0f, ry * 2.0f);
                g.DrawEllipse(&pen, cx - rx, cy - ry, rx * 2.0f, ry * 2.0f);
                SolidBrush txt(pressed ? Color(255, 10, 14, 22) : Color(255, 180, 194, 218));
                ui::drawCenteredText(g, lbl, fSmallBold, txt, cx - rx, cy - ry, rx * 2.0f, ry * 2.0f);
            };

            drawSysBtn(354.0f, 184.0f, 20.0f, 13.0f, (rawBtn & 0x0020) != 0, L"\u2212");
            drawSysBtn(410.0f, 166.0f, 22.0f, 22.0f, (rawBtn & 0x0400) != 0, L"HOME");
            drawSysBtn(466.0f, 184.0f, 20.0f, 13.0f, (rawBtn & 0x0010) != 0, L"+");

            SolidBrush pillBg(Color(255, 18, 25, 38));
            Pen pillPen(Color(255, 45, 60, 88), 1.0f);
            ui::fillRoundRect(g, pillBg, 346.0f, 210.0f, 128.0f, 24.0f, 12.0f);
            ui::drawRoundRect(g, pillPen, 346.0f, 210.0f, 128.0f, 24.0f, 12.0f);
            SolidBrush modeTxt((swapAB || swapXY) ? Color(255, 52, 211, 153) : Color(255, 148, 163, 184));
            ui::drawCenteredText(g, (swapAB || swapXY) ? L"NINTENDO LAYOUT" : L"XBOX PASSTHROUGH",
                                 fSmallBold, modeTxt, 346.0f, 210.0f, 128.0f, 24.0f);
        }

        // ABXY Face Buttons
        {
            const float dx = 594.0f, dy = 190.0f, sp = 43.0f, br = 22.0f;
            const Color colA(255, 34, 197, 94);
            const Color colB(255, 239, 68, 68);
            const Color colX(255, 59, 130, 246);
            const Color colY(255, 245, 158, 11);

            drawFaceButton(g, dx, dy - sp, br, swapXY ? L"X" : L"Y", swapXY ? L"raw Y" : nullptr,
                           swapXY ? colX : colY, (rawBtn & 0x8000) != 0, swapXY);
            drawFaceButton(g, dx + sp, dy, br, swapAB ? L"A" : L"B", swapAB ? L"raw B" : nullptr,
                           swapAB ? colA : colB, (rawBtn & 0x2000) != 0, swapAB);
            drawFaceButton(g, dx, dy + sp, br, swapAB ? L"B" : L"A", swapAB ? L"raw A" : nullptr,
                           swapAB ? colB : colA, (rawBtn & 0x1000) != 0, swapAB);
            drawFaceButton(g, dx - sp, dy, br, swapXY ? L"Y" : L"X", swapXY ? L"raw X" : nullptr,
                           swapXY ? colY : colX, (rawBtn & 0x4000) != 0, swapXY);
        }

        g.DrawString(L"Big letter = Sent to Game (Xbox)   \u2022   Small label = Raw Controller Signal",
                     -1, &fSmall, PointF(38.0f, 348.0f), &mutedBrush);

        // Bottom Live Input Inspector Card
        ui::fillRoundRect(g, cardBg, 20.0f, 386.0f, 780.0f, 100.0f, 14.0f);
        ui::drawRoundRect(g, cardBorder, 20.0f, 386.0f, 780.0f, 100.0f, 14.0f);

        wchar_t rawStr[160]{}, outStr[160]{};
        bool anyPressed = (rawBtn != 0);
        if (anyPressed) {
            ui::formatButtonMask(rawBtn, rawStr, 160, true);
            ui::formatButtonMask(outBtn, outStr, 160, false);
        } else if (testSnap.lastRawButtons != 0) {
            ui::formatButtonMask(testSnap.lastRawButtons, rawStr, 160, true);
            ui::formatButtonMask(testSnap.lastMappedButtons, outStr, 160, false);
        }

        SolidBrush subBox(Color(255, 15, 20, 30));
        Pen subPen(anyPressed ? Color(255, 56, 189, 248) : Color(255, 38, 50, 74), 1.3f);
        Pen outPen(anyPressed ? Color(255, 16, 185, 129) : Color(255, 38, 50, 74), 1.3f);
        ui::fillRoundRect(g, subBox, 36.0f, 400.0f, 346.0f, 48.0f, 10.0f);
        ui::drawRoundRect(g, subPen, 36.0f, 400.0f, 346.0f, 48.0f, 10.0f);
        ui::fillRoundRect(g, subBox, 438.0f, 400.0f, 346.0f, 48.0f, 10.0f);
        ui::drawRoundRect(g, outPen, 438.0f, 400.0f, 346.0f, 48.0f, 10.0f);

        Font fArrow(&ff, 15.0f, FontStyleBold, UnitPoint);
        SolidBrush arrowBrush(anyPressed ? Color(255, 52, 211, 153) : Color(255, 80, 96, 126));
        ui::drawCenteredText(g, L"\u2192", fArrow, arrowBrush, 384.0f, 400.0f, 52.0f, 48.0f);

        SolidBrush cyanTxt(Color(255, 56, 189, 248));
        SolidBrush greenTxt(Color(255, 52, 211, 153));
        g.DrawString(anyPressed ? L"PHYSICAL BUTTON PRESSED (NOW)" : L"LAST PHYSICAL BUTTON",
                     -1, &fTag, PointF(48.0f, 405.0f), &mutedBrush);
        g.DrawString(anyPressed ? L"SENT TO GAME AS XBOX (NOW)" : L"LAST SENT TO GAME (XBOX)",
                     -1, &fTag, PointF(450.0f, 405.0f), &mutedBrush);
        g.DrawString(rawStr[0] ? rawStr : L"Press any button on your controller...",
                     -1, &fVal, PointF(48.0f, 422.0f), anyPressed ? &cyanTxt : &mutedBrush);
        g.DrawString(outStr[0] ? outStr : L"\u2014",
                     -1, &fVal, PointF(450.0f, 422.0f), anyPressed ? &greenTxt : &mutedBrush);

        // Rumble meters
        g.DrawString(L"Rumble:", -1, &fSmallBold, PointF(38.0f, 458.0f), &mutedBrush);
        auto drawRumbleMini = [&](float x, UCHAR val, const wchar_t* tag) {
            float pct = static_cast<float>(val) / 255.0f;
            SolidBrush bg(Color(255, 15, 20, 30));
            ui::fillRoundRect(g, bg, x, 460.0f, 74.0f, 14.0f, 5.0f);
            if (pct > 0.01f) {
                SolidBrush f(Color(255, 245, 158, 11));
                ui::fillRoundRect(g, f, x + 1.0f, 461.0f, 72.0f * pct, 12.0f, 4.0f);
            }
            Pen p(Color(255, 52, 68, 96), 1.0f);
            ui::drawRoundRect(g, p, x, 460.0f, 74.0f, 14.0f, 5.0f);
            SolidBrush t(Color(255, 210, 222, 240));
            ui::drawCenteredText(g, tag, fTag, t, x, 459.0f, 74.0f, 15.0f);
        };
        drawRumbleMini(94.0f,  testSnap.rumbleLarge, L"L-Motor");
        drawRumbleMini(176.0f, testSnap.rumbleSmall, L"R-Motor");
        g.DrawString(L"Closing this window keeps SwitchSwapper running in the System Tray.",
                     -1, &fSmall, PointF(390.0f, 459.0f), &mutedBrush);
    }

    static void paintDoubleBuffered(HWND hWnd, HDC hdc, HBITMAP& bmp, int& bw, int& bh,
                                    App* app, bool isTester) {
        RECT rc{};
        GetClientRect(hWnd, &rc);
        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;
        if (w <= 0 || h <= 0) return;

        HDC memDC = CreateCompatibleDC(hdc);
        if (!bmp || bw != w || bh != h) {
            if (bmp) DeleteObject(bmp);
            bmp = CreateCompatibleBitmap(hdc, w, h);
            bw = w;
            bh = h;
        }
        HGDIOBJ old = SelectObject(memDC, bmp);
        {
            Graphics g(memDC);
            if (isTester) app->renderTester(g);
            else          app->renderMain(g);
        }
        BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
        SelectObject(memDC, old);
        DeleteDC(memDC);
    }

    MainHit mainHitTest(int px, int py) const noexcept {
        float lx = static_cast<float>(px) / dpiScale;
        float ly = static_cast<float>(py) / dpiScale;
        if (!mainSnap.vigemInstalled && rcStatusPill.contains(lx, ly)) return kMainVigemLink;
        if (rcSwapAB.contains(lx, ly))    return kMainSwapAB;
        if (rcSwapXY.contains(lx, ly))    return kMainSwapXY;
        if (rcRumble.contains(lx, ly))    return kMainRumble;
        if (rcHz250.contains(lx, ly))     return kMainHz250;
        if (rcHz500.contains(lx, ly))     return kMainHz500;
        if (rcHz1000.contains(lx, ly))    return kMainHz1000;
        if (engine.isRunning()) {
            if (rcPrimaryHalf.contains(lx, ly)) return kMainPrimary;
            if (rcStopHalf.contains(lx, ly))    return kMainStop;
        } else {
            if (rcPrimaryFull.contains(lx, ly)) return kMainPrimary;
        }
        if (rcTesterBtn.contains(lx, ly)) return kMainTester;
        if (rcQuitBtn.contains(lx, ly))   return kMainQuit;
        return kMainNone;
    }

    // --- Window Procedures ---
    static LRESULT CALLBACK mainWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        App* app = reinterpret_cast<App*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            app = static_cast<App*>(cs->lpCreateParams);
            SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
            app->mainHwnd = hWnd;
            return TRUE;
        }
        if (!app) return DefWindowProcW(hWnd, msg, wParam, lParam);

        switch (msg) {
            case WM_CREATE: {
                BOOL dark = TRUE;
                DwmSetWindowAttribute(hWnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
                SetTimer(hWnd, kTimerMain, 250, nullptr); // Lightweight 4 Hz status refresh
                return 0;
            }
            case WM_TIMER: {
                if (wParam == kTimerMain && !app->inTray) {
                    if (!app->engine.isRunning()) {
                        app->engine.refreshIdleStatus();
                    }
                    LiveSnapshot cur{};
                    uint32_t seq = app->engine.shared.read(cur);
                    if (seq != app->mainLastSeq ||
                        cur.physicalSlot != app->mainSnap.physicalSlot ||
                        cur.virtualSlot != app->mainSnap.virtualSlot ||
                        cur.vigemInstalled != app->mainSnap.vigemInstalled ||
                        cur.engineRunning != app->mainSnap.engineRunning ||
                        app->mainDirty) {
                        app->mainLastSeq = seq;
                        app->mainSnap    = cur;
                        app->mainDirty   = false;
                        InvalidateRect(hWnd, nullptr, FALSE);
                    }
                }
                return 0;
            }
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                HDC hdc = BeginPaint(hWnd, &ps);
                paintDoubleBuffered(hWnd, hdc, app->mainBmp, app->mainBufW, app->mainBufH, app, false);
                EndPaint(hWnd, &ps);
                return 0;
            }
            case WM_MOUSEMOVE: {
                int x = static_cast<int>(static_cast<short>(LOWORD(lParam)));
                int y = static_cast<int>(static_cast<short>(HIWORD(lParam)));
                MainHit z = app->mainHitTest(x, y);
                if (z != app->mainHover) {
                    app->mainHover = z;
                    app->mainDirty = true;
                    InvalidateRect(hWnd, nullptr, FALSE);
                }
                return 0;
            }
            case WM_SETCURSOR: {
                if (LOWORD(lParam) == HTCLIENT && app->mainHover != kMainNone) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
                break;
            }
            case WM_LBUTTONUP: {
                int x = static_cast<int>(static_cast<short>(LOWORD(lParam)));
                int y = static_cast<int>(static_cast<short>(HIWORD(lParam)));
                MainHit z = app->mainHitTest(x, y);
                switch (z) {
                    case kMainSwapAB: {
                        bool v = !app->engine.shared.swapAB.load(std::memory_order_relaxed);
                        app->engine.shared.swapAB.store(v, std::memory_order_relaxed);
                        app->engine.shared.forceResubmit.store(true, std::memory_order_release);
                        app->mainDirty = true;
                        app->testDirty = true;
                        break;
                    }
                    case kMainSwapXY: {
                        bool v = !app->engine.shared.swapXY.load(std::memory_order_relaxed);
                        app->engine.shared.swapXY.store(v, std::memory_order_relaxed);
                        app->engine.shared.forceResubmit.store(true, std::memory_order_release);
                        app->mainDirty = true;
                        app->testDirty = true;
                        break;
                    }
                    case kMainRumble: {
                        bool v = !app->engine.shared.rumbleEnabled.load(std::memory_order_relaxed);
                        app->engine.shared.rumbleEnabled.store(v, std::memory_order_relaxed);
                        app->mainDirty = true;
                        break;
                    }
                    case kMainHz250:
                        app->engine.shared.pollHz.store(250, std::memory_order_relaxed);
                        app->mainDirty = true;
                        break;
                    case kMainHz500:
                        app->engine.shared.pollHz.store(500, std::memory_order_relaxed);
                        app->mainDirty = true;
                        break;
                    case kMainHz1000:
                        app->engine.shared.pollHz.store(1000, std::memory_order_relaxed);
                        app->mainDirty = true;
                        break;
                    case kMainPrimary:
                        if (!app->engine.isRunning()) app->startAndTray();
                        else                          app->hideToTray(false);
                        return 0;
                    case kMainStop:
                        app->stopEngine();
                        return 0;
                    case kMainTester:
                        app->openTesterWindow();
                        return 0;
                    case kMainQuit:
                        app->quitAll();
                        return 0;
                    case kMainVigemLink:
                        ShellExecuteW(nullptr, L"open", L"https://github.com/nefarius/ViGEmBus/releases",
                                      nullptr, nullptr, SW_SHOWNORMAL);
                        return 0;
                    default:
                        break;
                }
                if (app->mainDirty) InvalidateRect(hWnd, nullptr, FALSE);
                return 0;
            }
            case kWmTray: {
                if (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK) {
                    app->restoreSettings();
                } else if (lParam == WM_RBUTTONUP) {
                    app->showTrayMenu();
                }
                return 0;
            }
            case WM_COMMAND: {
                switch (LOWORD(wParam)) {
                    case kCmdOpenSettings:
                        app->restoreSettings();
                        break;
                    case kCmdOpenTester:
                        app->openTesterWindow();
                        break;
                    case kCmdToggleStart:
                        if (app->engine.isRunning()) app->stopEngine();
                        else                         app->startAndTray();
                        break;
                    case kCmdToggleAB: {
                        bool v = !app->engine.shared.swapAB.load(std::memory_order_relaxed);
                        app->engine.shared.swapAB.store(v, std::memory_order_relaxed);
                        app->engine.shared.forceResubmit.store(true, std::memory_order_release);
                        app->mainDirty = true;
                        app->testDirty = true;
                        break;
                    }
                    case kCmdToggleXY: {
                        bool v = !app->engine.shared.swapXY.load(std::memory_order_relaxed);
                        app->engine.shared.swapXY.store(v, std::memory_order_relaxed);
                        app->engine.shared.forceResubmit.store(true, std::memory_order_release);
                        app->mainDirty = true;
                        app->testDirty = true;
                        break;
                    }
                    case kCmdToggleRumble: {
                        bool v = !app->engine.shared.rumbleEnabled.load(std::memory_order_relaxed);
                        app->engine.shared.rumbleEnabled.store(v, std::memory_order_relaxed);
                        app->mainDirty = true;
                        break;
                    }
                    case kCmdExit:
                        app->quitAll();
                        break;
                }
                return 0;
            }
            case WM_SHOWWINDOW:
                if (wParam) {
                    app->inTray    = false;
                    app->mainDirty = true;
                }
                break;
            case WM_CLOSE:
                if (!app->quitting && app->engine.isRunning()) {
                    app->hideToTray(false);
                    return 0;
                }
                app->quitAll();
                return 0;
            case WM_DESTROY:
                KillTimer(hWnd, kTimerMain);
                app->removeTrayIcon();
                if (app->mainBmp) { DeleteObject(app->mainBmp); app->mainBmp = nullptr; }
                PostQuitMessage(0);
                return 0;
            default:
                break;
        }
        return DefWindowProcW(hWnd, msg, wParam, lParam);
    }

    static LRESULT CALLBACK testerWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        App* app = reinterpret_cast<App*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            app = static_cast<App*>(cs->lpCreateParams);
            SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
            app->testerHwnd = hWnd;
            return TRUE;
        }
        if (!app) return DefWindowProcW(hWnd, msg, wParam, lParam);

        switch (msg) {
            case WM_CREATE: {
                BOOL dark = TRUE;
                DwmSetWindowAttribute(hWnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
                app->testLastSeq = 0xFFFFFFFFu;
                app->testDirty   = true;
                SetTimer(hWnd, kTimerTest, 16, nullptr); // ~60 FPS only while Tester is open
                return 0;
            }
            case WM_TIMER: {
                if (wParam == kTimerTest) {
                    if (app->engine.isRunning()) {
                        LiveSnapshot cur{};
                        uint32_t seq = app->engine.shared.read(cur);
                        if (seq != app->testLastSeq || app->testDirty) {
                            app->testLastSeq = seq;
                            app->testSnap    = cur;
                            app->testDirty   = false;
                            InvalidateRect(hWnd, nullptr, FALSE);
                        }
                    } else {
                        LiveSnapshot cur = app->testSnap;
                        app->engine.pollPreviewForTester(cur);
                        bool changed = app->testDirty ||
                                       cur.physicalSlot != app->testSnap.physicalSlot ||
                                       std::memcmp(&cur.raw, &app->testSnap.raw, sizeof(XINPUT_GAMEPAD)) != 0 ||
                                       std::memcmp(&cur.mapped, &app->testSnap.mapped, sizeof(XINPUT_GAMEPAD)) != 0;
                        if (changed) {
                            app->testSnap  = cur;
                            app->testDirty = false;
                            InvalidateRect(hWnd, nullptr, FALSE);
                        }
                    }
                }
                return 0;
            }
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                HDC hdc = BeginPaint(hWnd, &ps);
                paintDoubleBuffered(hWnd, hdc, app->testBmp, app->testBufW, app->testBufH, app, true);
                EndPaint(hWnd, &ps);
                return 0;
            }
            case WM_CLOSE:
                DestroyWindow(hWnd);
                return 0;
            case WM_DESTROY:
                KillTimer(hWnd, kTimerTest);
                if (app->testBmp) { DeleteObject(app->testBmp); app->testBmp = nullptr; }
                app->testBufW   = 0;
                app->testBufH   = 0;
                app->testerHwnd = nullptr;
                return 0;
            default:
                break;
        }
        return DefWindowProcW(hWnd, msg, wParam, lParam);
    }
};

static float getSystemDpiScale() {
    using SetDpiCtxFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32) {
        auto fn = reinterpret_cast<SetDpiCtxFn>(
            reinterpret_cast<void*>(GetProcAddress(u32, "SetProcessDpiAwarenessContext")));
        if (fn) fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        else    SetProcessDPIAware();
    }
    HDC hdc = GetDC(nullptr);
    int dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSX) : 96;
    if (hdc) ReleaseDC(nullptr, hdc);
    return static_cast<float>(dpi) / 96.0f;
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int nCmdShow) {
    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"Local\\SwitchSwapperSingleInstanceMutex");
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(L"SwitchSwapperMainClass", nullptr);
        if (existing) {
            ShowWindow(existing, SW_SHOW);
            ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
        }
        CloseHandle(hMutex);
        return 0;
    }

    float dpiScale = getSystemDpiScale();

    GdiplusStartupInput gdipIn;
    ULONG_PTR gdipToken = 0;
    if (GdiplusStartup(&gdipToken, &gdipIn, nullptr) != Ok) {
        if (hMutex) CloseHandle(hMutex);
        return 1;
    }

    App app;
    app.hInst      = hInst;
    app.dpiScale   = dpiScale;
    app.iconActive = ui::createAppIcon(true);
    app.iconIdle   = ui::createAppIcon(false);

    if (!app.engine.init()) {
        MessageBoxW(nullptr, L"Failed to load XInput DLL.", L"SwitchSwapper", MB_ICONERROR | MB_OK);
        if (app.iconActive) DestroyIcon(app.iconActive);
        if (app.iconIdle)   DestroyIcon(app.iconIdle);
        GdiplusShutdown(gdipToken);
        if (hMutex) CloseHandle(hMutex);
        return 1;
    }
    app.engine.shared.read(app.mainSnap);

    WNDCLASSEXW wcMain{};
    wcMain.cbSize        = sizeof(wcMain);
    wcMain.style         = CS_HREDRAW | CS_VREDRAW;
    wcMain.lpfnWndProc   = App::mainWndProc;
    wcMain.hInstance     = hInst;
    wcMain.hIcon         = app.iconIdle;
    wcMain.hIconSm       = app.iconIdle;
    wcMain.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wcMain.lpszClassName = L"SwitchSwapperMainClass";
    RegisterClassExW(&wcMain);

    WNDCLASSEXW wcTest{};
    wcTest.cbSize        = sizeof(wcTest);
    wcTest.style         = CS_HREDRAW | CS_VREDRAW;
    wcTest.lpfnWndProc   = App::testerWndProc;
    wcTest.hInstance     = hInst;
    wcTest.hIcon         = app.iconActive;
    wcTest.hIconSm       = app.iconActive;
    wcTest.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wcTest.lpszClassName = L"SwitchSwapperTesterClass";
    RegisterClassExW(&wcTest);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT wr{ 0, 0,
             static_cast<LONG>(kSettingsW * dpiScale),
             static_cast<LONG>(kSettingsH * dpiScale) };
    AdjustWindowRectEx(&wr, style, FALSE, 0);

    int winW = wr.right - wr.left;
    int winH = wr.bottom - wr.top;
    int scrW = GetSystemMetrics(SM_CXSCREEN);
    int scrH = GetSystemMetrics(SM_CYSCREEN);

    HWND hWnd = CreateWindowExW(
        0, wcMain.lpszClassName, L"SwitchSwapper", style,
        (scrW - winW) / 2, (scrH - winH) / 2, winW, winH,
        nullptr, nullptr, hInst, &app);

    if (hWnd) {
        ShowWindow(hWnd, nCmdShow);
        UpdateWindow(hWnd);

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    app.engine.stop();
    if (app.iconActive) DestroyIcon(app.iconActive);
    if (app.iconIdle)   DestroyIcon(app.iconIdle);
    GdiplusShutdown(gdipToken);
    if (hMutex) CloseHandle(hMutex);
    return 0;
}

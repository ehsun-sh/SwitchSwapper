// SwitchXboxSwapper - Ultra-low-latency A<->B and X<->Y remapper for Windows
// Reads physical XInput controller -> outputs virtual Xbox 360 via ViGEmBus.
// Zero external SDK dependencies (talks directly to ViGEmBus kernel driver).
//
// Build (MSVC):
//   cl /O2 /EHsc /std:c++17 switch_swapper.cpp /Fe:SwitchSwapper.exe
//
// Build (MinGW-w64 / MSYS2):
//   g++ -O3 -std=c++17 -static switch_swapper.cpp -o SwitchSwapper.exe -lsetupapi -lwinmm

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#include <mmsystem.h>
#include <xinput.h>
#include <conio.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _MSC_VER
#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "winmm.lib")
#endif

// ---------------------------------------------------------------------------
// ViGEmBus Kernel Driver Protocol Definitions (from Nefarius BusShared.h)
// ---------------------------------------------------------------------------
#ifndef FILE_DEVICE_BUS_EXTENDER
#define FILE_DEVICE_BUS_EXTENDER 0x0000002a
#endif

namespace vigem {

// {96E42B22-F5E9-42F8-B043-ED0F932F014F}
static constexpr GUID kBusGuid = {
    0x96E42B22, 0xF5E9, 0x42F8,
    { 0xB0, 0x43, 0xED, 0x0F, 0x93, 0x2F, 0x01, 0x4F }
};

static constexpr ULONG kCommonVersion = 0x0001;
static constexpr ULONG kIoctlBase     = 0x801;
static constexpr ULONG kTargetX360    = 0; // Xbox360Wired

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

struct CheckVersion {
    ULONG Size;
    ULONG Version;
};

struct PluginTarget {
    ULONG  Size;
    ULONG  SerialNo;
    ULONG  TargetType;
    USHORT VendorId;
    USHORT ProductId;
};

struct UnplugTarget {
    ULONG Size;
    ULONG SerialNo;
};

struct WaitDeviceReady {
    ULONG Size;
    ULONG SerialNo;
};

struct XusbReport {
    USHORT wButtons;
    BYTE   bLeftTrigger;
    BYTE   bRightTrigger;
    SHORT  sThumbLX;
    SHORT  sThumbLY;
    SHORT  sThumbRX;
    SHORT  sThumbRY;
};

struct XusbSubmitReport {
    ULONG      Size;
    ULONG      SerialNo;
    XusbReport Report;
};

struct XusbRequestNotification {
    ULONG Size;
    ULONG SerialNo;
    UCHAR LargeMotor;
    UCHAR SmallMotor;
    UCHAR LedNumber;
};

struct XusbGetUserIndex {
    ULONG Size;
    ULONG SerialNo;
    ULONG UserIndex;
};

static_assert(sizeof(XusbReport) == sizeof(XINPUT_GAMEPAD), "XusbReport must match XINPUT_GAMEPAD");

class VirtualXbox360 {
public:
    VirtualXbox360() = default;
    ~VirtualXbox360() { close(); }

    VirtualXbox360(const VirtualXbox360&) = delete;
    VirtualXbox360& operator=(const VirtualXbox360&) = delete;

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
            PluginTarget pt{};
            pt.Size       = sizeof(pt);
            pt.SerialNo   = serial;
            pt.TargetType = kTargetX360;
            pt.VendorId   = 0x045E; // Microsoft
            pt.ProductId  = 0x028E; // Xbox 360 Controller

            if (ioctlSync(bus_, kIoctlPluginTarget, &pt, pt.Size, nullptr, 0)) {
                WaitDeviceReady wdr{ sizeof(wdr), serial };
                if (!ioctlSync(bus_, kIoctlWaitDeviceReady, &wdr, wdr.Size, nullptr, 0)) {
                    // Pre-v1.17 drivers return ERROR_INVALID_PARAMETER for WAIT_DEVICE_READY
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

    // Returns assigned XInput slot (0..3) or -1 if unavailable.
    int queryUserIndex(int maxRetries = 40) {
        if (!pluggedIn_) return -1;
        for (int i = 0; i < maxRetries; ++i) {
            XusbGetUserIndex gui{ sizeof(gui), serial_, 0 };
            if (ioctlSync(bus_, kIoctlXusbGetUserIndex, &gui, gui.Size, &gui, gui.Size)) {
                if (gui.UserIndex < 4) {
                    return static_cast<int>(gui.UserIndex);
                }
            } else {
                DWORD err = GetLastError();
                if (err == ERROR_INVALID_PARAMETER) {
                    return -1; // Older ViGEmBus without GET_USER_INDEX
                }
            }
            Sleep(50);
        }
        return -1;
    }

    // Hot-path report submission: zero heap allocation, reused OVERLAPPED event.
    bool submitReport(const XusbReport& report) noexcept {
        if (!pluggedIn_) return false;

        XusbSubmitReport req{ sizeof(req), serial_, report };
        OVERLAPPED ol{};
        ol.hEvent = submitEvent_;
        DWORD transferred = 0;

        BOOL ok = DeviceIoControl(
            bus_, kIoctlXusbSubmitReport,
            &req, req.Size, nullptr, 0,
            &transferred, &ol);

        if (!ok && GetLastError() != ERROR_IO_PENDING) {
            return false;
        }
        return GetOverlappedResult(bus_, &ol, &transferred, TRUE) != 0;
    }

    // Blocking wait for next rumble/LED notification; aborts when stopEvent is signaled.
    bool waitNotification(HANDLE stopEvent, UCHAR& largeMotor, UCHAR& smallMotor, UCHAR& ledNumber) {
        if (!pluggedIn_) return false;

        HANDLE ioEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!ioEvent) return false;

        OVERLAPPED ol{};
        ol.hEvent = ioEvent;
        XusbRequestNotification xrn{};
        xrn.Size     = sizeof(xrn);
        xrn.SerialNo = serial_;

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
// Dynamic XInput Loader (supports Guide button via ordinal 100 XInputGetStateEx)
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

        // Try undocumented ordinal 100 (XInputGetStateEx) to capture Guide/Home button (0x0400)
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
// Branchless Button Swapping (A <-> B, X <-> Y)
// ---------------------------------------------------------------------------
static inline USHORT remapButtons(USHORT buttons, bool swapAB, bool swapXY) noexcept {
    USHORT out = buttons & 0x0FFFu; // Preserve D-pad, Start, Back, L3, R3, LB, RB, Guide

    if (swapAB) {
        out |= static_cast<USHORT>((buttons & 0x1000u) << 1); // A -> B
        out |= static_cast<USHORT>((buttons & 0x2000u) >> 1); // B -> A
    } else {
        out |= static_cast<USHORT>(buttons & 0x3000u);
    }

    if (swapXY) {
        out |= static_cast<USHORT>((buttons & 0x4000u) << 1); // X -> Y
        out |= static_cast<USHORT>((buttons & 0x8000u) >> 1); // Y -> X
    } else {
        out |= static_cast<USHORT>(buttons & 0xC000u);
    }

    return out;
}

// ---------------------------------------------------------------------------
// Global Shutdown & Control State
// ---------------------------------------------------------------------------
static std::atomic<bool> gRunning{ true };
static HANDLE            gStopEvent = nullptr;

static BOOL WINAPI consoleCtrlHandler(DWORD ctrlType) {
    switch (ctrlType) {
        case CTRL_C_EVENT:
        case CTRL_BREAK_EVENT:
        case CTRL_CLOSE_EVENT:
        case CTRL_SHUTDOWN_EVENT:
            gRunning.store(false, std::memory_order_release);
            if (gStopEvent) SetEvent(gStopEvent);
            return TRUE;
        default:
            return FALSE;
    }
}

struct RumbleContext {
    vigem::VirtualXbox360* vpad;
    XInputApi*             xinput;
    std::atomic<int>*      physicalSlot;
};

static DWORD WINAPI rumbleWorker(LPVOID param) {
    auto* ctx = static_cast<RumbleContext*>(param);
    UCHAR largeMotor = 0, smallMotor = 0, led = 0;
    while (gRunning.load(std::memory_order_acquire)) {
        if (!ctx->vpad->waitNotification(gStopEvent, largeMotor, smallMotor, led)) {
            break;
        }
        int slot = ctx->physicalSlot->load(std::memory_order_acquire);
        if (slot >= 0) {
            XINPUT_VIBRATION vib{};
            vib.wLeftMotorSpeed  = static_cast<WORD>(largeMotor) * 257u;
            vib.wRightMotorSpeed = static_cast<WORD>(smallMotor) * 257u;
            ctx->xinput->setState(static_cast<DWORD>(slot), &vib);
        }
    }
    return 0;
}

static void printStatus(bool swapAB, bool swapXY, int physicalSlot, int virtualSlot, int pollHz, bool rumble) {
    char physBuf[8], virtBuf[8];
    if (physicalSlot >= 0) std::snprintf(physBuf, sizeof(physBuf), "%d", physicalSlot);
    else                   std::snprintf(physBuf, sizeof(physBuf), "?");
    if (virtualSlot >= 0)  std::snprintf(virtBuf, sizeof(virtBuf), "%d", virtualSlot);
    else                   std::snprintf(virtBuf, sizeof(virtBuf), "?");

    std::printf(
        "\r[Status] Swap: A<->B=%s | X<->Y=%s | Phys=Slot %s | Virt=Slot %s | %dHz | Rumble=%s   ",
        swapAB ? "ON " : "OFF",
        swapXY ? "ON " : "OFF",
        physBuf,
        virtBuf,
        pollHz,
        rumble ? "ON " : "OFF");
    std::fflush(stdout);
}

int main(int argc, char* argv[]) {
    bool swapAB       = true;
    bool swapXY       = true;
    bool enableRumble = true;
    int  pollHz       = 1000; // 1ms interval

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--no-rumble") == 0) {
            enableRumble = false;
        } else if (std::strcmp(argv[i], "--no-ab") == 0) {
            swapAB = false;
        } else if (std::strcmp(argv[i], "--no-xy") == 0) {
            swapXY = false;
        } else if (std::strcmp(argv[i], "--hz") == 0 && i + 1 < argc) {
            pollHz = std::atoi(argv[++i]);
            if (pollHz < 60)   pollHz = 60;
            if (pollHz > 1000) pollHz = 1000;
        } else if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            std::printf(
                "SwitchXboxSwapper - Low-latency Switch->Xbox AB/XY Button Swapper\n"
                "Usage: SwitchSwapper.exe [--hz 60..1000] [--no-ab] [--no-xy] [--no-rumble]\n");
            return 0;
        }
    }

    XInputApi xinput;
    if (!xinput.load()) {
        std::fprintf(stderr, "[ERROR] Failed to load XInput DLL.\n");
        return 1;
    }

    gStopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    SetConsoleCtrlHandler(consoleCtrlHandler, TRUE);

    // 1. Scan connected XInput slots BEFORE plugging in virtual controller
    bool preConnected[4]{};
    int initialPhysical = -1;
    for (DWORD i = 0; i < 4; ++i) {
        XINPUT_STATE st{};
        if (xinput.getState(i, &st) == ERROR_SUCCESS) {
            preConnected[i] = true;
            if (initialPhysical < 0) initialPhysical = static_cast<int>(i);
        }
    }

    // 2. Connect to ViGEmBus and create virtual Xbox 360 controller
    vigem::VirtualXbox360 vpad;
    if (!vpad.connectBus()) {
        std::fprintf(stderr,
            "[ERROR] ViGEmBus driver not found!\n"
            "        Please install ViGEmBus first:\n"
            "        https://github.com/nefarius/ViGEmBus/releases\n");
        CloseHandle(gStopEvent);
        return 1;
    }

    if (!vpad.plugIn()) {
        std::fprintf(stderr, "[ERROR] Failed to plug in virtual Xbox 360 controller.\n");
        CloseHandle(gStopEvent);
        return 1;
    }

    // 3. Identify the virtual controller's XInput slot so we NEVER read from ourselves
    int virtualSlot = vpad.queryUserIndex();
    if (virtualSlot < 0) {
        // Fallback for older ViGEmBus: find whichever slot just appeared
        Sleep(250);
        for (DWORD i = 0; i < 4; ++i) {
            XINPUT_STATE st{};
            if (!preConnected[i] && xinput.getState(i, &st) == ERROR_SUCCESS) {
                virtualSlot = static_cast<int>(i);
                break;
            }
        }
    }

    std::atomic<int> physicalSlot{ initialPhysical };

    // 4. Start rumble forwarding thread
    RumbleContext rumbleCtx{ &vpad, &xinput, &physicalSlot };
    HANDLE rumbleThread = nullptr;
    if (enableRumble && xinput.setState) {
        rumbleThread = CreateThread(nullptr, 0, rumbleWorker, &rumbleCtx, 0, nullptr);
    }

    // 5. High-precision 1ms Windows timer & elevated thread priority for minimal jitter
    timeBeginPeriod(1);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

    std::printf("======================================================================\n");
    std::printf("  SwitchXboxSwapper (C++17 / Direct ViGEmBus / Zero-Alloc Hot Loop)\n");
    std::printf("======================================================================\n");
    std::printf("  Controls: [Space] Toggle All | [A] Toggle A<->B | [X] Toggle X<->Y | [Q] Quit\n");
    std::printf("  Tip: Use HidHide to hide your physical controller from games\n");
    std::printf("       and whitelist SwitchSwapper.exe so games only see 1 controller.\n");
    std::printf("----------------------------------------------------------------------\n");

    printStatus(swapAB, swapXY, physicalSlot.load(), virtualSlot, pollHz, enableRumble);

    const DWORD sleepMs = (pollHz >= 1000) ? 1 : static_cast<DWORD>(1000 / pollHz);
    DWORD lastPacket = 0;
    bool  hasLastPacket = false;
    bool  forceSubmit   = true;
    int   rescanCounter = 0;

    // 6. Ultra-fast main forwarding loop
    while (gRunning.load(std::memory_order_acquire)) {
        // Non-blocking keyboard control check
        if (_kbhit()) {
            int ch = _getch();
            if (ch == 'q' || ch == 'Q' || ch == 27) { // Q or Esc
                gRunning.store(false, std::memory_order_release);
                SetEvent(gStopEvent);
                break;
            } else if (ch == ' ') {
                bool next = !(swapAB || swapXY);
                swapAB = next;
                swapXY = next;
                forceSubmit = true;
                printStatus(swapAB, swapXY, physicalSlot.load(), virtualSlot, pollHz, enableRumble);
            } else if (ch == 'a' || ch == 'A') {
                swapAB = !swapAB;
                forceSubmit = true;
                printStatus(swapAB, swapXY, physicalSlot.load(), virtualSlot, pollHz, enableRumble);
            } else if (ch == 'x' || ch == 'X') {
                swapXY = !swapXY;
                forceSubmit = true;
                printStatus(swapAB, swapXY, physicalSlot.load(), virtualSlot, pollHz, enableRumble);
            }
        }

        int slot = physicalSlot.load(std::memory_order_relaxed);

        // If disconnected, scan for physical controller every ~250ms
        if (slot < 0) {
            if (++rescanCounter >= 250 / static_cast<int>(sleepMs)) {
                rescanCounter = 0;
                for (DWORD i = 0; i < 4; ++i) {
                    if (static_cast<int>(i) == virtualSlot) continue;
                    XINPUT_STATE st{};
                    if (xinput.getState(i, &st) == ERROR_SUCCESS) {
                        slot = static_cast<int>(i);
                        physicalSlot.store(slot, std::memory_order_release);
                        hasLastPacket = false;
                        forceSubmit = true;
                        printStatus(swapAB, swapXY, slot, virtualSlot, pollHz, enableRumble);
                        break;
                    }
                }
            }
            Sleep(sleepMs);
            continue;
        }

        XINPUT_STATE state{};
        DWORD res = xinput.getState(static_cast<DWORD>(slot), &state);
        if (res != ERROR_SUCCESS) {
            // Physical controller disconnected -> neutralize virtual controller
            vigem::XusbReport neutral{};
            vpad.submitReport(neutral);
            physicalSlot.store(-1, std::memory_order_release);
            hasLastPacket = false;
            printStatus(swapAB, swapXY, -1, virtualSlot, pollHz, enableRumble);
            Sleep(50);
            continue;
        }

        if (forceSubmit || !hasLastPacket || state.dwPacketNumber != lastPacket) {
            lastPacket    = state.dwPacketNumber;
            hasLastPacket = true;
            forceSubmit   = false;

            vigem::XusbReport report{};
            report.wButtons      = remapButtons(state.Gamepad.wButtons, swapAB, swapXY);
            report.bLeftTrigger  = state.Gamepad.bLeftTrigger;
            report.bRightTrigger = state.Gamepad.bRightTrigger;
            report.sThumbLX      = state.Gamepad.sThumbLX;
            report.sThumbLY      = state.Gamepad.sThumbLY;
            report.sThumbRX      = state.Gamepad.sThumbRX;
            report.sThumbRY      = state.Gamepad.sThumbRY;

            vpad.submitReport(report);
        }

        Sleep(sleepMs);
    }

    // 7. Clean shutdown
    std::printf("\nShutting down and unplugging virtual controller...\n");
    timeEndPeriod(1);

    // Stop vibration on physical controller if active
    int lastSlot = physicalSlot.load();
    if (lastSlot >= 0 && xinput.setState) {
        XINPUT_VIBRATION zeroVib{};
        xinput.setState(static_cast<DWORD>(lastSlot), &zeroVib);
    }

    SetEvent(gStopEvent);
    if (rumbleThread) {
        WaitForSingleObject(rumbleThread, 2000);
        CloseHandle(rumbleThread);
    }

    vpad.close();
    CloseHandle(gStopEvent);
    return 0;
}

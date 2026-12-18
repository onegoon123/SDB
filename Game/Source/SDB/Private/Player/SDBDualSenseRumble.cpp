#include "Player/SDBDualSenseRumble.h"

#if PLATFORM_WINDOWS
#include "GenericPlatform/IInputInterface.h"
#include "HAL/PlatformTime.h"
#include "Windows/WindowsHWrapper.h"
#include "Windows/AllowWindowsPlatformTypes.h"
#include <hidsdi.h>

DEFINE_LOG_CATEGORY_STATIC(LogSDBDualSense, Log, All);

namespace
{
constexpr uint16 SonyVendor = 0x054c;
constexpr uint16 DualSenseProduct = 0x0ce6;
constexpr uint8 RumbleReportId = 0x02;
constexpr uint8 SelectCompatibleHaptics = 0x02;
constexpr uint8 EnableLegacyRumble = 0x01;
constexpr int32 ImprovedRumbleFlagsOffset = 39;
constexpr uint8 EnableImprovedRumble = 0x04;
constexpr uint8 FirmwareReportId = 0x20;
constexpr int32 FirmwareVersionOffset = 44;
constexpr uint16 ImprovedRumbleVersion = 0x0224;
constexpr int32 MinimumReportSize = 48;

FString FindWiredDualSense()
{
    UINT Count = 0;
    if (GetRawInputDeviceList(nullptr, &Count, sizeof(RAWINPUTDEVICELIST)) == UINT(-1) || Count == 0) return {};
    TArray<RAWINPUTDEVICELIST> Devices;
    Devices.SetNumUninitialized(Count);
    const UINT Listed = GetRawInputDeviceList(Devices.GetData(), &Count, sizeof(RAWINPUTDEVICELIST));
    if (Listed == UINT(-1)) return {};

    FString WiredPath;
    int32 DualSenseCount = 0;
    for (UINT Index = 0; Index < Listed; ++Index)
    {
        const RAWINPUTDEVICELIST& Device = Devices[Index];
        if (Device.dwType != RIM_TYPEHID) continue;
        RID_DEVICE_INFO Info{};
        Info.cbSize = sizeof(Info);
        UINT InfoSize = sizeof(Info);
        if (GetRawInputDeviceInfoW(Device.hDevice, RIDI_DEVICEINFO, &Info, &InfoSize) == UINT(-1) ||
            Info.hid.dwVendorId != SonyVendor || Info.hid.dwProductId != DualSenseProduct ||
            Info.hid.usUsagePage != 1 || Info.hid.usUsage != 5) continue;
        ++DualSenseCount;

        UINT PathLength = 0;
        if (GetRawInputDeviceInfoW(Device.hDevice, RIDI_DEVICENAME, nullptr, &PathLength) == UINT(-1) || !PathLength) continue;
        TArray<WCHAR> Path;
        Path.SetNumZeroed(PathLength + 1);
        if (GetRawInputDeviceInfoW(Device.hDevice, RIDI_DEVICENAME, Path.GetData(), &PathLength) == UINT(-1)) continue;
        const FString DevicePath(Path.GetData());
        if (DevicePath.StartsWith(TEXT("\\\\?\\HID#VID_054C&PID_0CE6&MI_"))) WiredPath = DevicePath;
    }

    // GameInput identifies the model for us. Open the USB collection only when that model is unambiguous.
    return DualSenseCount == 1 ? WiredPath : FString();
}
}

struct FSDBDualSenseRumble::FDevice
{
    static TUniquePtr<FDevice> Open();
    ~FDevice();
    bool CompleteWrite(bool bWait);
    void DrainWrite();
    bool Write(uint8 Left, uint8 Right);
    bool RecordWrite(DWORD Bytes);

    HANDLE File = INVALID_HANDLE_VALUE;
    OVERLAPPED Pending{};
    TArray<uint8> Report;
    bool bWritePending = false;
    bool bImprovedRumble = false;
    bool bNeedsStop = false;
    bool bWriteFailed = false;
    uint8 LastLeft = 0;
    uint8 LastRight = 0;
};

TUniquePtr<FSDBDualSenseRumble::FDevice> FSDBDualSenseRumble::FDevice::Open()
{
    const FString Path = FindWiredDualSense();
    if (Path.IsEmpty()) return nullptr;

    auto Result = MakeUnique<FDevice>();
    Result->File = CreateFileW(*Path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
        OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (Result->File == INVALID_HANDLE_VALUE) return nullptr;

    PHIDP_PREPARSED_DATA Preparsed = nullptr;
    if (!HidD_GetPreparsedData(Result->File, &Preparsed)) return nullptr;
    HIDP_CAPS Caps{};
    const NTSTATUS Status = HidP_GetCaps(Preparsed, &Caps);
    HidD_FreePreparsedData(Preparsed);
    if (Status != HIDP_STATUS_SUCCESS || Caps.OutputReportByteLength < MinimumReportSize) return nullptr;

    Result->Pending.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!Result->Pending.hEvent) return nullptr;

    if (Caps.FeatureReportByteLength > FirmwareVersionOffset + 1)
    {
        TArray<uint8> Firmware;
        Firmware.SetNumZeroed(Caps.FeatureReportByteLength);
        Firmware[0] = FirmwareReportId;
        if (HidD_GetFeature(Result->File, Firmware.GetData(), Firmware.Num()))
        {
            const uint16 Version = Firmware[FirmwareVersionOffset] | (uint16(Firmware[FirmwareVersionOffset + 1]) << 8);
            Result->bImprovedRumble = Version >= ImprovedRumbleVersion;
        }
    }

    Result->Report.SetNumZeroed(Caps.OutputReportByteLength);
    Result->Report[0] = RumbleReportId;
    Result->Report[1] = SelectCompatibleHaptics | (Result->bImprovedRumble ? 0 : EnableLegacyRumble);
    Result->Report[ImprovedRumbleFlagsOffset] = Result->bImprovedRumble ? EnableImprovedRumble : 0;
    UE_LOG(LogSDBDualSense, Verbose, TEXT("Opened USB DualSense rumble: %d bytes, improved=%d"),
        Result->Report.Num(), Result->bImprovedRumble);
    return Result;
}

FSDBDualSenseRumble::FDevice::~FDevice()
{
    if (File != INVALID_HANDLE_VALUE)
    {
        DrainWrite();
        if (bNeedsStop)
        {
            Write(0, 0);
            DrainWrite();
        }
        CloseHandle(File);
    }
    if (Pending.hEvent) CloseHandle(Pending.hEvent);
}

bool FSDBDualSenseRumble::FDevice::CompleteWrite(bool bWait)
{
    if (!bWritePending) return true;
    if (bWait) WaitForSingleObject(Pending.hEvent, 25);
    DWORD Bytes = 0;
    if (!GetOverlappedResult(File, &Pending, &Bytes, FALSE))
    {
        if (GetLastError() == ERROR_IO_INCOMPLETE) return false;
        bWritePending = false;
        bWriteFailed = true;
        return false;
    }
    bWritePending = false;
    return RecordWrite(Bytes);
}

void FSDBDualSenseRumble::FDevice::DrainWrite()
{
    if (CompleteWrite(true) || !bWritePending) return;

    // The pending operation must release its report buffer before the handle and buffer are destroyed.
    CancelIoEx(File, &Pending);
    DWORD Bytes = 0;
    GetOverlappedResult(File, &Pending, &Bytes, TRUE);
    bWritePending = false;
}

bool FSDBDualSenseRumble::FDevice::RecordWrite(DWORD Bytes)
{
    if (Bytes != DWORD(Report.Num()))
    {
        bWriteFailed = true;
        return false;
    }
    LastLeft = Report[4];
    LastRight = Report[3];
    bNeedsStop = LastLeft || LastRight;
    UE_LOG(LogSDBDualSense, Verbose, TEXT("USB rumble sent left=%u right=%u bytes=%u"), LastLeft, LastRight, Bytes);
    return true;
}

bool FSDBDualSenseRumble::FDevice::Write(uint8 Left, uint8 Right)
{
    if (Left == LastLeft && Right == LastRight && (!bNeedsStop || Left || Right)) return true;
    const HANDLE Event = Pending.hEvent;
    Pending = {};
    Pending.hEvent = Event;
    ResetEvent(Pending.hEvent);
    Report[3] = Right;
    Report[4] = Left;
    bNeedsStop |= Left || Right;
    DWORD Bytes = 0;
    if (WriteFile(File, Report.GetData(), Report.Num(), &Bytes, &Pending))
        return RecordWrite(Bytes);
    bWritePending = GetLastError() == ERROR_IO_PENDING;
    return bWritePending;
}

#include "Windows/HideWindowsPlatformTypes.h"
#endif

FSDBDualSenseRumble::FSDBDualSenseRumble() = default;
FSDBDualSenseRumble::~FSDBDualSenseRumble() = default;

void FSDBDualSenseRumble::Update(const FForceFeedbackValues& Values)
{
#if PLATFORM_WINDOWS
    const float Left = FMath::Max(Values.LeftLarge, Values.RightLarge);
    const float Right = FMath::Max(Values.LeftSmall, Values.RightSmall);
    if (!Device)
    {
        const double Now = FPlatformTime::Seconds();
        if ((Left <= 0.0f && Right <= 0.0f) || Now < NextOpenTime) return;
        NextOpenTime = Now + 1.0;
        Device = FDevice::Open();
        if (!Device) return;
    }

    if (!Device->CompleteWrite(false))
    {
        if (Device->bWriteFailed) Device.Reset();
        return;
    }

    const float Scale = Device->bImprovedRumble ? 255.0f : 127.0f;
    if (!Device->Write(uint8(FMath::RoundToInt(FMath::Clamp(Left, 0.0f, 1.0f) * Scale)),
                       uint8(FMath::RoundToInt(FMath::Clamp(Right, 0.0f, 1.0f) * Scale))))
        Device.Reset();
#endif
}

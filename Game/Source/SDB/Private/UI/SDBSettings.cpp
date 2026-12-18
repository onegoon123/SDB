#include "UI/SDBSettings.h"

#include "AudioDevice.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/GameUserSettings.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Player/SDBPlayerController.h"
#include "UnrealClient.h"

namespace SDBOptions
{
const FOption Options[Count] = {
    {TEXT("Window"), 1, 0, 2},
    {TEXT("Resolution"), 0, 0, 0},
    {TEXT("Scale"), 75, 50, 100, 5},
    {TEXT("FrameLimit"), 0, 0, UE_ARRAY_COUNT(FrameLimits)-1},
    {TEXT("VSync"), 0, 0, 1},
    {TEXT("Preset"), 2, 0, 3},
    {TEXT("sg.ViewDistanceQuality"), 2, 0, 3},
    {TEXT("sg.ShadowQuality"), 2, 0, 3},
    {TEXT("sg.TextureQuality"), 2, 0, 3},
    {TEXT("sg.GlobalIlluminationQuality"), 2, 0, 3},
    {TEXT("sg.ReflectionQuality"), 2, 0, 3},
    {TEXT("sg.EffectsQuality"), 2, 0, 3},
    {TEXT("sg.FoliageQuality"), 2, 0, 3},
    {TEXT("sg.AntiAliasingQuality"), 2, 0, 3},
    {TEXT("sg.PostProcessQuality"), 2, 0, 3},
    {TEXT("sg.ShadingQuality"), 2, 0, 3},
    {TEXT("sg.LandscapeQuality"), 2, 0, 3},
    {TEXT("Volume"), 100, 0, 100, 5},
    {TEXT("Minimap"), 1, 0, 1},
    {TEXT("Mouse"), 100, 20, 200, 5},
    {TEXT("Stick"), 100, 20, 200, 5},
    {TEXT("Invert"), 0, 0, 1},
    {TEXT("Vibration"), 1, 0, 1}
};

FValues::FValues()
{
    for (int32 I = 0; I < Count; ++I) Data[I] = Options[I].Default;
}

int32 FValues::Quality() const
{
    for (int32 I = Distance + 1; I <= Landscape; ++I)
        if (Data[I] != Data[Distance]) return -1;
    return Data[Distance];
}

bool FValues::SameDisplay(const FValues& Other) const
{
    return Data[Window] == Other.Data[Window] && (Data[Window] == EWindowMode::WindowedFullscreen || Size == Other.Size);
}

bool FValues::operator==(const FValues& Other) const
{
    return SameDisplay(Other) && FMemory::Memcmp(Data, Other.Data, sizeof(Data)) == 0;
}
}

using namespace SDBOptions;

namespace
{
FString SettingsSlot()
{
#if WITH_DEV_AUTOMATION_TESTS
    if (FApp::IsUnattended()) return TEXT("SDBSettings_Automation");
#endif
    return TEXT("SDBSettings");
}
}

bool USDBSettings::CanResize() const
{
    return GetWorld() && GetWorld()->WorldType == EWorldType::Game;
}

FValues USDBSettings::Snapshot() const
{
    FValues Result = Current;
    if (CanResize())
    {
        if (const auto* View = GetWorld()->GetGameViewport(); View && View->Viewport)
        {
            const FIntPoint Actual = View->Viewport->GetSizeXY();
            if (Actual.X > 0 && Actual.Y > 0) Result.Size = Actual;
            Result.Data[Window] = View->Viewport->GetWindowMode();
        }
    }
    return Result;
}

FValues USDBSettings::Defaults() const
{
    FValues Result;
    Result.Size = DesktopSize;
    if (!CanResize()) return Result;
    if (Resolutions.Contains(FIntPoint(2560, 1440)) && DesktopSize.X >= 2560 && DesktopSize.Y >= 1440)
    {
        Result.Data[Window] = EWindowMode::Windowed;
        Result.Size = FIntPoint(2560, 1440);
    }
    return Result;
}

void USDBSettings::Start(APlayerController& PC)
{
    if (!PC.IsLocalController() || !FApp::CanEverRender() || IsRunningCommandlet()) return;
    if (!bStarted)
    {
        bStarted = true;
        DesktopSize = GEngine->GetGameUserSettings()->GetDesktopResolution();
        if (DesktopSize.X < 1 || DesktopSize.Y < 1) DesktopSize = FIntPoint(1920, 1080);
        UKismetSystemLibrary::GetSupportedFullscreenResolutions(Resolutions);
        Resolutions.RemoveAll([](FIntPoint P) { return P.X < 1280 || P.Y < 720; });
        Resolutions.AddUnique(DesktopSize);
        Resolutions.Sort([](FIntPoint A, FIntPoint B) { return A.X == B.X ? A.Y < B.Y : A.X < B.X; });
        Current = Snapshot();
        if (Current.Size.X <= 0) Current.Size = DesktopSize;
        const bool bBenchmark = FParse::Param(FCommandLine::Get(), TEXT("HanbitBenchmark")) ||
            FParse::Param(FCommandLine::Get(), TEXT("HanbitUncapped")) ||
            (FApp::IsUnattended() && !FParse::Param(FCommandLine::Get(), TEXT("SDBSettings")) &&
                !FParse::Param(FCommandLine::Get(), TEXT("SDBReload")));
        if (CanResize() && FApp::IsUnattended() && FParse::Param(FCommandLine::Get(), TEXT("SDBBenchmark")))
        {
            // Shipping ignores console commands. Use the same High / TSR 75 defaults as a first launch.
            ApplyGraphics();
        }
        else if (CanResize() && !bBenchmark)
        {
            const bool bUHD = FParse::Param(FCommandLine::Get(), TEXT("SDBUHD"));
            const bool bLoad = UGameplayStatics::DoesSaveGameExist(SettingsSlot(), 0) &&
                (!FApp::IsUnattended() || FParse::Param(FCommandLine::Get(), TEXT("SDBReload")));
            if (auto* Saved = bLoad ? Cast<USDBSettingsSave>(UGameplayStatics::LoadGameFromSlot(SettingsSlot(), 0)) : nullptr)
            {
                for (int32 I = 0; I < Count; ++I)
                {
                    const FOption& O = Options[I];
                    if (const int32* Value = Saved->Options.Find(O.Key))
                        Current.Data[I] = FMath::Clamp(*Value, O.Min, O.Max);
                }
                if (Resolutions.Contains(Saved->Resolution)) Current.Size = Saved->Resolution;
                if (Current.Data[Window] == EWindowMode::WindowedFullscreen) Current.Size = DesktopSize;
                if (!bUHD && !Current.SameDisplay(Snapshot())) PreviewDisplay(Current);
            }
            if (bUHD)
            {
                Current = Snapshot();
                Current.Data[Scale] = 50;
            }
            ApplyGraphics();
        }
    }
    ApplyPlayer(PC);
}

void USDBSettings::PreviewDisplay(const FValues& Values) const
{
    if (!CanResize()) return;
    const auto Mode = EWindowMode::Type(Values.Data[Window]);
    const FIntPoint Size = Mode == EWindowMode::WindowedFullscreen ? DesktopSize : Values.Size;
    UGameUserSettings::RequestResolutionChange(Size.X, Size.Y, Mode, false);
    IConsoleManager::Get().CallAllConsoleVariableSinks();
}

void USDBSettings::ApplyGraphics()
{
    // The standalone launcher also supplies console overrides. Preserve their priority on edits.
    auto Set = [this](const TCHAR* Name, int32 Value)
    {
        if (IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(Name))
        {
            if (!CanResize() && !EditorOverrides.Contains(Name)) EditorOverrides.Add(Name, CVar->GetString());
            CVar->SetWithCurrentPriority(Value);
        }
    };
    for (int32 I = Distance; I <= Landscape; ++I) Set(Options[I].Key, Current.Data[I]);
    Set(TEXT("sg.ResolutionQuality"), Current.Data[Scale]);
    Set(TEXT("r.ScreenPercentage"), Current.Data[Scale]);
    Set(TEXT("t.MaxFPS"), FrameLimits[Current.Data[Limit]]);
    Set(TEXT("r.VSync"), Current.Data[VSync]);
    IConsoleManager::Get().CallAllConsoleVariableSinks();
}

void USDBSettings::ApplyPlayer(APlayerController& PC) const
{
    if (FAudioDevice* Device = PC.GetWorld()->GetAudioDeviceRaw())
        Device->SetTransientPrimaryVolume(Current.Data[Volume] * .01f);
    if (auto* Player = Cast<ASDBPlayerController>(&PC))
        Player->ApplyPreferences(Current.Data[Mouse], Current.Data[Stick], Current.Data[Invert] != 0,
            Current.Data[Vibration] != 0, Current.Data[Minimap] != 0);
}

bool USDBSettings::Commit(const FValues& Values, APlayerController& PC)
{
    if (CanResize())
    {
        auto* Save = NewObject<USDBSettingsSave>();
        Save->Resolution = Values.Size;
        for (int32 I = 0; I < Count; ++I)
            Save->Options.Add(Options[I].Key, Values.Data[I]);
        if (!UGameplayStatics::SaveGameToSlot(Save, SettingsSlot(), 0)) return false;
    }
    Current = Values;
    ApplyGraphics();
    ApplyPlayer(PC);
    UE_LOG(LogTemp, Display, TEXT("SDB settings applied: quality=%d scale=%d limit=%d volume=%d minimap=%d"),
        Current.Quality(), Current.Data[Scale], FrameLimits[Current.Data[Limit]], Current.Data[Volume], Current.Data[Minimap]);
    return true;
}

void USDBSettings::Deinitialize()
{
    for (const auto& Pair : EditorOverrides)
        if (auto* Var = IConsoleManager::Get().FindConsoleVariable(*Pair.Key))
            Var->SetWithCurrentPriority(*Pair.Value);
    Super::Deinitialize();
}

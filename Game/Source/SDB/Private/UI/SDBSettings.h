#pragma once

#include "CoreMinimal.h"
#include "GameFramework/SaveGame.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "SDBSettings.generated.h"

class SWidget;

namespace SDBOptions
{
    enum ESetting : int32
    {
        Window, Resolution, Scale, Limit, VSync,
        Preset, Distance, Shadows, Textures, Lighting, Reflections, Effects, Foliage, AA, PostProcess, Shading, Landscape,
        Volume, Minimap,
        Mouse, Stick, Invert, Vibration, Count
    };

    struct FOption
    {
        const TCHAR* Key;
        int32 Default, Min, Max, Step = 1;
    };

    extern const FOption Options[Count];
    inline constexpr int32 FrameLimits[] = {0, 30, 60, 90, 120, 144, 165, 240};

    struct FValues
    {
        FValues();
        int32 Data[Count];
        FIntPoint Size = FIntPoint::ZeroValue;
        int32 Quality() const;
        bool SameDisplay(const FValues& Other) const;
        bool operator==(const FValues& Other) const;
    };

    TSharedRef<SWidget> MakeMenu(APlayerController& PC, FSimpleDelegate Close);
}

UCLASS()
class USDBSettingsSave final : public USaveGame
{
    GENERATED_BODY()
public:
    UPROPERTY(VisibleAnywhere, Category="Settings") TMap<FName, int32> Options;
    UPROPERTY() FIntPoint Resolution = FIntPoint::ZeroValue;
};

UCLASS()
class USDBSettings final : public UGameInstanceSubsystem
{
    GENERATED_BODY()
public:
    void Start(APlayerController& PC);
    virtual void Deinitialize() override;
    bool Commit(const SDBOptions::FValues& Values, APlayerController& PC);
    void PreviewDisplay(const SDBOptions::FValues& Values) const;
    bool CanResize() const;
    const TArray<FIntPoint>& Sizes() const { return Resolutions; }
    FIntPoint Desktop() const { return DesktopSize; }
    SDBOptions::FValues Defaults() const;
    SDBOptions::FValues Snapshot() const;

private:
    void ApplyGraphics();
    void ApplyPlayer(APlayerController& PC) const;
    SDBOptions::FValues Current;
    TArray<FIntPoint> Resolutions;
    FIntPoint DesktopSize = FIntPoint::ZeroValue;
    TMap<FString, FString> EditorOverrides;
    bool bStarted = false;
};

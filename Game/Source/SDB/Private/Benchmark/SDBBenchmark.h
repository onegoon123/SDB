#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "SDBBenchmark.generated.h"

class ACameraActor;
class ASDBPlayerController;
class SWidget;

namespace SDBBench
{
    inline constexpr int32 Version = 1;
    inline constexpr double Duration = 15.;
    inline constexpr const TCHAR* Keys[] = {TEXT("rain"), TEXT("dispatch"), TEXT("combat")};
    inline constexpr const TCHAR* Names[] = {TEXT("빗속의 한빛대로"), TEXT("순찰차 출동"), TEXT("한빛역 교전")};

    struct FFrame
    {
        double Ms, Game, Render, GPU;
    };

    struct FStats
    {
        int32 Frames = 0, Slow = 0;
        double FPS = 0, Low = 0, Worst = 0, Game = 0, Render = 0, GPU = 0;
    };

    struct FScene
    {
        TArray<FFrame> Samples;
        FStats Stats;
        int32 Cars = 0, Officers = 0, Foot = 0, Traffic = 0, Citizens = 0;
    };

    FStats Summarize(TConstArrayView<FFrame> Frames);
}

/** Only the request and report cross level travel. Each run owns a fresh Hanbit world. */
UCLASS()
class USDBBenchmark final : public UGameInstanceSubsystem
{
    GENERATED_BODY()
public:
    void Request();
    void Attach(ASDBPlayerController& Player);
    void Detach(ASDBPlayerController& Player);
    virtual void Deinitialize() override;
    void Cancel() { bCancelled = true; }
    bool IsStarting() const { return bRequested || FrameHandle.IsValid(); }
    bool Returning() const { return bReturning; }
    void Acknowledge() { bReturning = false; }
    bool HasReport() const { return Total.Frames > 0; }
    int32 CurrentScene() const { return Index; }
    float Progress() const;
    double LiveFPS() const { return Rate; }
    const TCHAR* StageLabel() const;

    SDBBench::FScene Scenes[UE_ARRAY_COUNT(SDBBench::Keys)];
    SDBBench::FStats Total;
    FIntPoint Output;
    FString Status, Display, GPUName;

private:
    enum class EStep { Loading, Warmup, Sampling, Daylight, Report, Dismount };
    void Tick();
    void MoveCamera(double Fraction);
    void BeginSample(double Now);
    void Finish(const TCHAR* Error = nullptr);
    void Release();
    void ReadSettings();
    bool WriteReport();
    void CountActors(SDBBench::FScene& Scene);

    TWeakObjectPtr<ASDBPlayerController> PC;
    TWeakObjectPtr<ACameraActor> Camera;
    TSharedPtr<SWidget> Overlay;
    FDelegateHandle FrameHandle;
    TMap<FString, double> Settings;
    EStep Step = EStep::Loading;
    int32 Index = 0;
    bool bSoak = false;
    double SampleDuration() const { return bSoak && Index != 1 ? 300. : SDBBench::Duration; }
    bool bRequested = false, bReturning = false, bCancelled = false, bBatch = false;
    double Deadline = 0, Next = 0, Start = 0, Last = 0, Rate = 0;
};

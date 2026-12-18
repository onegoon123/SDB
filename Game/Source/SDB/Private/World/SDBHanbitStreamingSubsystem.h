#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "WorldPartition/WorldPartitionStreamingSource.h"
#include "SDBHanbitStreamingSubsystem.generated.h"

/** Scope streaming and GC budgets to single-player Hanbit sessions. */
UCLASS()
class USDBHanbitStreamingSubsystem final : public UWorldSubsystem, public IWorldPartitionStreamingSourceProvider
{
    GENERATED_BODY()

public:
    virtual bool DoesSupportWorldType(EWorldType::Type WorldType) const override;
    virtual void OnWorldBeginPlay(UWorld& InWorld) override;
    virtual void OnWorldEndPlay(UWorld& InWorld) override;
    virtual void Deinitialize() override;
    virtual bool GetStreamingSource(FWorldPartitionStreamingSource& Source) const override;
    virtual const UObject* GetStreamingSourceOwner() const override { return this; }
    bool IsLoadingScreenVisible() const { return LoadingScreen.IsValid(); }

private:
    void BeginLoadingScreen(UWorld& World);
    void TickLoadingScreen();
    void OnLoadingGCComplete();
    void EndLoadingScreen();

    TSharedPtr<class SWidget> LoadingScreen;
    TWeakObjectPtr<class UGameViewportClient> LoadingViewport;
    FDelegateHandle LoadingFrameHandle;
    FDelegateHandle LoadingGCHandle;
    double FirstFrameTime = 0.0;
    double LastRosterWait = 0.0;
    double RequestTime = 0.0;
    int32 ReadyFrames = 0;
    int32 RemainingFrames = 0;
    bool bRestoreInput = false;
    bool bShouldCollect = false;
    bool bCollectionFinished = false;


    enum class EPolicy : uint8 { UpperBound, EngineDefaultOnly };
    void Apply(const TCHAR* Name, float Value, EPolicy Policy = EPolicy::UpperBound);
    void Restore();
    TArray<FString> Overrides;
    TWeakObjectPtr<class UWorldPartitionSubsystem> RegisteredPartition;
};

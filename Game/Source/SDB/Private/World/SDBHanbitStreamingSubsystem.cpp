#include "World/SDBHanbitStreamingSubsystem.h"
#include "Benchmark/SDBBenchmark.h"
#include "AI/SDBCityAI.h"

#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformTime.h"
#include "Misc/App.h"
#include "Misc/CoreDelegates.h"
#include "UI/SDBTitleGameMode.h"
#include "HAL/IConsoleManager.h"
#include "Player/SDBPlayerController.h"
#include "Player/SDBFreeRoam.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Vehicles/SDBVehicleDriverComponent.h"
#include "WorldPartition/WorldPartitionSubsystem.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

namespace
{
    const FName HanbitBudgetTag(TEXT("SDB.Hanbit.Streaming"));
    constexpr EConsoleVariableFlags HanbitPriority = ECVF_SetByPluginLowPriority;

    TAutoConsoleVariable<int32> CVarHanbitLoadingGC(
        TEXT("sdb.Hanbit.LoadingGC"), 1,
        TEXT("First Hanbit entry per game instance. 0 = off, 1 = loading cover and one full GC, 2 = cover only."));

    TAutoConsoleVariable<int32> CVarHanbitFrameBudget(
        TEXT("sdb.Hanbit.FrameBudget"), 3,
        TEXT("Read on Hanbit map start. 0 = original streaming, 1 = tighter streaming, 2 = streaming and incremental GC if supported, 3 = tighter async budget and fast vehicle prefetch."));
}

bool USDBHanbitStreamingSubsystem::DoesSupportWorldType(EWorldType::Type WorldType) const
{
    return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void USDBHanbitStreamingSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
    Super::OnWorldBeginPlay(InWorld);
    if (InWorld.GetNetMode() != NM_Standalone ||
        UWorld::RemovePIEPrefix(InWorld.GetPackage()->GetName()) != TEXT("/Game/Maps/L_SDB_HanbitOpenWorld"))
    {
        return;
    }

    BeginLoadingScreen(InWorld);
    const int32 Mode = CVarHanbitFrameBudget.GetValueOnGameThread();
    if (Mode >= 3)
        Apply(TEXT("p.Chaos.Solver.IslandGroups.ParallelMode"), 0.f, EPolicy::EngineDefaultOnly);
    if (UWorldPartitionSubsystem* Partition = InWorld.GetSubsystem<UWorldPartitionSubsystem>())
    {
        Partition->RegisterStreamingSourceProvider(this);
        RegisteredPartition = Partition;
    }

    // Streaming budgets are milliseconds. Zero has special meaning for several of these settings.
    const float AsyncBudgetMs = Mode >= 3 ? 0.8f : (Mode > 0 ? 1.f : 1.5f);
    Apply(TEXT("s.AsyncLoadingTimeLimit"), AsyncBudgetMs);
    Apply(TEXT("s.LevelStreamingActorsUpdateTimeLimit"), Mode > 0 ? 1.f : 1.5f);
    Apply(TEXT("s.LevelStreamingComponentsRegistrationGranularity"), Mode > 0 ? 3.f : 5.f);
    if (Mode > 0)
    {
        Apply(TEXT("s.UnregisterComponentsTimeLimit"), 0.65f);
        Apply(TEXT("s.LevelStreamingComponentsUnregistrationGranularity"), 3.f);
    }

#if defined(UE_WITH_GC_BARRIER) && UE_WITH_GC_BARRIER
    // Incremental reachability requires write barriers. Leave explicit GC settings alone.
    // GC time limits are seconds. Keep the collection interval and low-memory policy intact.
    if (Mode >= 2)
    {
        Apply(TEXT("gc.IncrementalReachabilityTimeLimit"), 0.001f, EPolicy::EngineDefaultOnly);
        Apply(TEXT("gc.IncrementalGatherTimeLimit"), 0.001f, EPolicy::EngineDefaultOnly);
        Apply(TEXT("gc.IncrementalGCTimePerFrame"), 0.001f, EPolicy::EngineDefaultOnly);
        Apply(TEXT("gc.AllowIncrementalGather"), 1.f, EPolicy::EngineDefaultOnly);
        Apply(TEXT("gc.AllowIncrementalReachability"), 1.f, EPolicy::EngineDefaultOnly);
    }
#endif
}

void USDBHanbitStreamingSubsystem::BeginLoadingScreen(UWorld& World)
{
    const int32 Mode = CVarHanbitLoadingGC.GetValueOnGameThread();
    UGameInstance* Instance = World.GetGameInstance();
    UGameViewportClient* Viewport = World.GetGameViewport();
    // A session may revisit Hanbit. Do not force a full purge on subsequent travel.
    static TWeakObjectPtr<UGameInstance> LastCoveredInstance;
    // Repeat measurements need the same traffic warmup and initial GC on every run.
    if (Instance && LastCoveredInstance.Get() == Instance && !Instance->GetSubsystem<USDBBenchmark>()->IsStarting())
    {
        UE_LOG(LogTemp, Display, TEXT("Hanbit loading skipped: same game instance"));
        return;
    }
    if (Mode <= 0 || !Instance || !Viewport ||
        !Viewport->GetGameViewportWidget().IsValid() || !FApp::CanEverRender() || IsRunningCommandlet())
    {
        return;
    }

    LastCoveredInstance = Instance;
    LoadingViewport = Viewport;
    bShouldCollect = Mode == 1;
    bRestoreInput = !Viewport->IgnoreInput();
    if (bRestoreInput)
    {
        Viewport->SetIgnoreInput(true);
    }
    // Cover gameplay only during initial streaming and the first collection.
    LoadingScreen = SDBFrontEnd::MakeLoadingScreen();
    Viewport->AddViewportWidgetContent(LoadingScreen.ToSharedRef(), 10000);
    UE_LOG(LogTemp, Display, TEXT("Hanbit loading shown: inputIgnored=%d"), int32(Viewport->IgnoreInput()));
    LoadingFrameHandle = FCoreDelegates::OnEndFrame.AddUObject(this, &ThisClass::TickLoadingScreen);
}

void USDBHanbitStreamingSubsystem::TickLoadingScreen()
{
    UWorld* World = GetWorld();
    const double Now = FPlatformTime::Seconds();
    if (FirstFrameTime == 0.0)
    {
        FirstFrameTime = Now;
    }
    // PIE loads uncooked MetaHuman wardrobes and may also compile meshes. Only
    // the roster gets the longer editor timeout. Keep the normal map watchdog.
    const auto* City = World ? World->GetSubsystem<USDBPursuitSubsystem>() : nullptr;
    const bool bCrowdPending = City && City->IsLoadingAppearances();
    const double Elapsed = Now - FirstFrameTime;
    const double Limit = WITH_EDITOR ? 90.0 : 15.0;
    if (!World || !GEngine || !LoadingViewport.IsValid() || Elapsed > Limit ||
        (!bCrowdPending && Elapsed - LastRosterWait > 15.0))
    {
        UE_LOG(LogTemp, Warning, TEXT("Hanbit initial loading cover aborted"));
        EndLoadingScreen();
        return;
    }
    if (RequestTime != 0.0)
    {
        if (--RemainingFrames <= 0 && (!bShouldCollect || bCollectionFinished))
        {
            UE_LOG(LogTemp, Display, TEXT("Hanbit loading complete: precollect=%d ready-to-release=%.2fms"),
                int32(bShouldCollect), (Now - RequestTime) * 1000.0);
            EndLoadingScreen();
        }
        return;
    }

    // World Partition can settle before the traffic and crowd packages. Give those
    // loads extra time behind the cover so their temporary objects join the first GC.
    // Never flush or wait for I/O, and don't let unrelated streaming hold the cover.
    // Spend extra time on the initial roster behind the loading screen only.
    if (bCrowdPending)
    {
        LastRosterWait = Elapsed;
        ProcessAsyncLoading(true, false, 0.025);
        return;
    }
    const bool bLoadingPackages = bShouldCollect && Now - FirstFrameTime < 4.0 &&
        ProcessAsyncLoading(true, false, 0.012) != EAsyncPackageState::Complete;
    const APlayerController* PC = World->GetFirstPlayerController();
    UWorldPartitionSubsystem* Partition = World->GetSubsystem<UWorldPartitionSubsystem>();
    const bool bReady = !bLoadingPackages && World->HasBegunPlay() && PC && PC->GetPawn() &&
        Partition && Partition->IsAllStreamingCompleted();
    ReadyFrames = bReady ? ReadyFrames + 1 : 0;
    // A purge already in progress could otherwise satisfy our completion delegate.
    // Initial traffic fills one pedestrian and driver per frame.
    if (ReadyFrames < (LastRosterWait > 0. ? 20 : 3) || IsIncrementalPurgePending() || IsIncrementalReachabilityAnalysisPending())
    {
        return;
    }

    RequestTime = Now;
    RemainingFrames = 2;
    UE_LOG(LogTemp, Display, TEXT("Hanbit loading ready: precollect=%d elapsed=%.2fs"),
        int32(bShouldCollect), Now - FirstFrameTime);
    if (bShouldCollect)
    {
        // Request the engine's next safe GC pass. Do not purge inline in a world tick.
        LoadingGCHandle = FCoreUObjectDelegates::GarbageCollectComplete.AddUObject(
            this, &ThisClass::OnLoadingGCComplete);
        GEngine->ForceGarbageCollection(true);
    }
}

void USDBHanbitStreamingSubsystem::OnLoadingGCComplete()
{
    // Defer Slate and input changes until the end of the frame, outside GC.
    bCollectionFinished = true;
    UE_LOG(LogTemp, Display, TEXT("Hanbit loading GC completed"));
}

void USDBHanbitStreamingSubsystem::EndLoadingScreen()
{
    if (LoadingGCHandle.IsValid())
    {
        FCoreUObjectDelegates::GarbageCollectComplete.Remove(LoadingGCHandle);
        LoadingGCHandle.Reset();
    }
    if (LoadingFrameHandle.IsValid())
    {
        FCoreDelegates::OnEndFrame.Remove(LoadingFrameHandle);
        LoadingFrameHandle.Reset();
    }
    if (UGameViewportClient* Viewport = LoadingViewport.Get())
    {
        if (LoadingScreen.IsValid())
        {
            Viewport->RemoveViewportWidgetContent(LoadingScreen.ToSharedRef());
        }
        if (bRestoreInput)
        {
            Viewport->SetIgnoreInput(false);
        }
        UE_LOG(LogTemp, Display, TEXT("Hanbit loading removed: inputIgnored=%d"), int32(Viewport->IgnoreInput()));
    }
    LoadingScreen.Reset();
    LoadingViewport.Reset();
    bRestoreInput = false;
}

bool USDBHanbitStreamingSubsystem::GetStreamingSource(FWorldPartitionStreamingSource& Source) const
{
    const ASDBPlayerController* PC = Cast<ASDBPlayerController>(GetWorld()->GetFirstPlayerController());
    if (IsValid(PC) && PC->IsDefeated() && PC->IsFreeRoaming())
    {
        Source = FWorldPartitionStreamingSource(TEXT("SDB.Hanbit.Return"), SDBRoam::ReturnStop(PC->IsArrested()).Location,
            FRotator::ZeroRotator, EStreamingSourceTargetState::Activated, false, EStreamingSourcePriority::High, false);
        return true;
    }
    if (CVarHanbitFrameBudget.GetValueOnGameThread() < 3) return false;
    const USDBVehicleDriverComponent* Driver = IsValid(PC) ? PC->VehicleDriver.Get() : nullptr;
    const ASDBDrivableVehicle* Car = IsValid(Driver) && Driver->IsSeated()
        ? Driver->Vehicle.Get() : nullptr;
    if (!Car)
    {
        return false;
    }

    // For the 210 m Hanbit grid, the 80% sphere is contained at a 42 m offset.
    // Extend smoothly up to 43 m beyond the normal radius, following actual motion.
    FVector Velocity = Car->GetVelocity();
    Velocity.Z = 0;
    if (Velocity.SizeSquared() <= FMath::Square(1400.0))
    {
        return false;
    }

    const FVector Ahead = Car->GetActorLocation() + (Velocity * 3.0).GetClampedToMaxSize(8500.0);
    static const FName Name(TEXT("SDB.Hanbit.VehiclePrefetch"));
    Source = FWorldPartitionStreamingSource(Name, Ahead, FRotator::ZeroRotator,
        EStreamingSourceTargetState::Loaded, false, EStreamingSourcePriority::Low, false);
    Source.Shapes.AddDefaulted_GetRef().LoadingRangeScale = 0.8f;
    return true;
}

void USDBHanbitStreamingSubsystem::Apply(const TCHAR* Name, float Value, EPolicy Policy)
{
    IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(Name);
    if (!Variable)
    {
        return;
    }
    const uint32 Priority = Variable->GetFlags() & ECVF_SetByMask;
    if (Policy == EPolicy::EngineDefaultOnly)
    {
        if (Priority != ECVF_SetByConstructor || Variable->GetFloat() == Value)
        {
            return;
        }
    }
    else if (Priority > ECVF_SetBySystemSettingsIni || Variable->GetFloat() <= Value)
    {
        return;
    }
    // UE 5.9 does not allow replacing constructor values in place. This tagged layer
    // sits above project settings and below device profiles and console overrides.
    Variable->Set(Value, HanbitPriority, HanbitBudgetTag);
    Overrides.Add(Name);
}

void USDBHanbitStreamingSubsystem::Restore()
{
    EndLoadingScreen();
    if (UWorldPartitionSubsystem* Partition = RegisteredPartition.Get())
    {
        Partition->UnregisterStreamingSourceProvider(this);
    }
    RegisteredPartition.Reset();

    // CVars are process-wide. Preserve any edits made by the user during PIE.
    for (int32 Index = Overrides.Num() - 1; Index >= 0; --Index)
    {
        const FString& Name = Overrides[Index];
        if (IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(*Name))
        {
            if (Name == TEXT("gc.AllowIncrementalReachability") && IsIncrementalReachabilityAnalysisPending())
            {
                FinalizeIncrementalReachabilityAnalysis();
            }
            Variable->Unset(HanbitPriority, HanbitBudgetTag);
        }
    }
    Overrides.Reset();
}

void USDBHanbitStreamingSubsystem::OnWorldEndPlay(UWorld& InWorld)
{
    Restore();
    Super::OnWorldEndPlay(InWorld);
}

void USDBHanbitStreamingSubsystem::Deinitialize()
{
    Restore();
    Super::Deinitialize();
}

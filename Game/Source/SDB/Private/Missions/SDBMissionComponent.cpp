#include "Missions/SDBMissionComponent.h"
#include "AI/SDBEnemyComponent.h"
#include "AI/SDBPoliceLibrary.h"
#include "Animation/AnimSequence.h"
#include "Components/AudioComponent.h"
#include "DefaultLevelSequenceInstanceData.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "InputKeyEventArgs.h"
#include "Kismet/GameplayStatics.h"
#include "LevelSequence.h"
#include "LevelSequenceActor.h"
#include "LevelSequencePlayer.h"
#include "Player/SDBNavigationComponent.h"
#include "Player/SDBPlayerController.h"
#include "Sound/SoundBase.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Vehicles/SDBVehicleDriverComponent.h"
#include "Weapons/SDBWeaponComponent.h"
#include "WorldPartition/WorldPartitionSubsystem.h"

USDBMissionComponent::USDBMissionComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
}

void USDBMissionComponent::BeginPlay()
{
    Super::BeginPlay();
    PC = Cast<ASDBPlayerController>(GetOwner());
    if (!PC || !PC->IsLocalController() || GetNetMode() != NM_Standalone) return;
    FString MissionRoot = FPaths::ProjectContentDir();
#if WITH_EDITOR
    // Allow an isolated PIE scenario without dirtying the controller Blueprint or the shipped script.
    FString Fixture;
    if (GetWorld()->WorldType == EWorldType::PIE &&
        FParse::Value(FCommandLine::Get(), TEXT("SDBMissionFixture="), Fixture) &&
        FPaths::GetCleanFilename(Fixture) == Fixture && FPaths::GetExtension(Fixture) == TEXT("json"))
    {
        ScriptFile = Fixture;
        MissionRoot = FPaths::ProjectSavedDir() / TEXT("MissionTests");
    }
#endif
    if (ScriptFile.IsEmpty())
    {
        SetComponentTickEnabled(false);
        return;
    }
    if (!Script.Load(MissionRoot / ScriptFile))
    {
        UE_LOG(LogTemp, Error, TEXT("Invalid mission %s at stage %d"), *ScriptFile, Script.Steps.Num());
        return;
    }
    auto* Resume = GetWorld()->GetGameInstance()->GetSubsystem<USDBMissionResume>();
    const FString Stage = Resume->Map == Script.Map ? Resume->Stage : FString();
    Resume->Stage.Reset();
    Resume->Map.Reset();
    if (UWorld::RemovePIEPrefix(GetWorld()->GetPackage()->GetName()) != Script.Map) return;
    Phase = EPhase::Available;
    const int32 At = Script.Steps.IndexOfByPredicate([&](const auto& S){ return S.Id == Stage && !S.Checkpoint.IsEmpty(); });
    if (At != INDEX_NONE)
    {
        Index = Checkpoint = At;
        Phase = EPhase::Streaming;
    }
}

void USDBMissionComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    if (PC && Phase != EPhase::Off) ClearCast();
    Super::EndPlay(Reason);
}

bool USDBMissionComponent::IsScene() const { return Phase == EPhase::Running && Step().Action == ESDBMissionAction::Scene; }
bool USDBMissionComponent::IsFailed() const { return Phase == EPhase::Failed; }
bool USDBMissionComponent::IsAvailable() const { return Phase == EPhase::Available; }
bool USDBMissionComponent::HasWon() const { return Phase == EPhase::Won; }
bool USDBMissionComponent::BlocksInput() const { return bLocked || Phase == EPhase::Streaming; }
bool USDBMissionComponent::HasPresentation() const { return Phase != EPhase::Off; }
FName USDBMissionComponent::CurrentStage() const { return Phase == EPhase::Running ? FName(*Step().Id) : NAME_None; }

void USDBMissionComponent::SaveRestart()
{
    if (Phase != EPhase::Running && Phase != EPhase::Failed && Phase != EPhase::Streaming) return;
    auto* Resume = GetWorld()->GetGameInstance()->GetSubsystem<USDBMissionResume>();
    Resume->Map = Script.Map;
    Resume->Stage = Script.Steps[Checkpoint].Id;
}

void USDBMissionComponent::RetryCheckpoint()
{
    if (!IsFailed() || PC->IsDefeated()) return;
    SaveRestart();
    PC->RestartLevel();
}

void USDBMissionComponent::AbandonMission()
{
    if ((Phase != EPhase::Running && !IsFailed()) || PC->IsDefeated()) return;
    ClearCast();
    Phase = EPhase::Available;
    Index = Checkpoint = 0;
    bLeftStart = false;
}

bool USDBMissionComponent::Input(const FInputKeyEventArgs& Args)
{
    if (!BlocksInput() || Args.Event == IE_Released || Args.Key == EKeys::Escape) return false;
    if (Args.Event == IE_Pressed)
    {
        if (Args.Key == EKeys::Enter || Args.Key == EKeys::Gamepad_Special_Right)
        {
            if (IsFailed()) RetryCheckpoint();
            else SkipScene();
        }
        else if (IsFailed() && (Args.Key == EKeys::BackSpace || Args.Key == EKeys::Gamepad_FaceButton_Right))
            AbandonMission();
    }
    return true;
}

void USDBMissionComponent::SetLocked(bool bLock)
{
    if (bLocked == bLock) return;
    bLocked = bLock;
    if (bLock)
    {
        PC->CityMap->CloseMap();
        PC->FlushPressedKeys();
        PC->Weapons->StopFire();
    }
    PC->SetIgnoreMoveInput(bLock);
    PC->SetIgnoreLookInput(bLock);
}

void USDBMissionComponent::Start(int32 At)
{
    Index = Checkpoint = At;
    Phase = EPhase::Running;
    bSavedGoal = PC->CityMap->bHasDestination;
    SavedGoal = PC->CityMap->Destination;
    Walk = LoadObject<UAnimSequence>(nullptr, *Script.Walk);
    Idle = LoadObject<UAnimSequence>(nullptr, *Script.Idle);
    FTransform Pose = Point(Script.StartPartner);
    if (At && Step().PartnerPoint.IsEmpty())
    {
        Pose = Point(Step().Checkpoint);
        Pose.AddToTranslation(Pose.GetRotation().GetRightVector() * 105. - FVector(0,0,96));
    }
    if (!IsValid(Companion)) Companion = SpawnPartner(Pose);
    if (!Companion) { Fail(TEXT("준호를 불러올 수 없습니다")); return; }
    USDBPoliceLibrary::SetPoliceEnabled(Companion, false);
    Enter();
}

void USDBMissionComponent::Enter()
{
    Elapsed = 0.;
    NextLine = 0;
    const auto& S = Step();
    if (!S.Checkpoint.IsEmpty()) Checkpoint = Index;
    if (!S.VehiclePoint.IsEmpty() && !PrepareCar(S.VehiclePoint))
    {
        Fail(TEXT("차량을 배치할 공간이 없습니다"));
        return;
    }
    if (!S.PartnerPoint.IsEmpty())
    {
        Companion->SetActorTransform(Point(S.PartnerPoint));
        Trail.Reset();
    }
    using E = ESDBMissionAction;
    if (S.Action == E::Ride)
    {
        PartnerDriver = FSDBRoadDriver();
        bRideArrived = false;
        LastRideProgress = 0.;
        LastRidePosition = Car->GetActorLocation();
    }
    if (S.Action == E::Scene) StartScene();
    if (S.Action == E::Encounter)
    {
        for (const FString& Spawn : S.Spawns)
        {
            if (auto* NPC = USDBEnemyComponent::SpawnRival(*PC->GetPawn(), Point(Spawn), *PC->Weapons))
                Rivals.Add(NPC);
        }
        if (Rivals.IsEmpty()) { Fail(TEXT("대치 장면을 시작할 수 없습니다")); return; }
    }
    if (S.Action == E::Drive || S.Action == E::Chase || S.Action == E::Ride)
    {
        PC->CityMap->SetDestination(Point(S.Point).GetLocation());
        bRouting = true;
    }
    else if (bRouting)
    {
        PC->CityMap->ClearDestination();
        bRouting = false;
    }
    if (S.Action == E::Chase)
    {
        ChaseTime = NextBurst = SuppressedUntil = 0.;
        StartChase();
    }
    UE_LOG(LogTemp, Display, TEXT("SDB mission: %s"), *S.Id);
    OnStageStarted.Broadcast(CurrentStage());
}

void USDBMissionComponent::Advance()
{
    if (Step().Action == ESDBMissionAction::Chase) EndChase();
    StopScene();
    StopVoice();
    if (++Index < Script.Steps.Num()) { Enter(); return; }
    Phase = EPhase::Won;
    Elapsed = 0.;
    // Leave the getaway car where the player parked it.
    Car = nullptr;
    ClearCast();
    OnMissionEnded.Broadcast(true, FString());
}

void USDBMissionComponent::Fail(const FString& Reason)
{
    StopScene();
    StopVoice();
    EndChase();
    if (IsValid(Car) && Step().Action == ESDBMissionAction::Ride) Car->Park();
    Failure = Reason;
    Phase = EPhase::Failed;
    SetLocked(true);
    OnMissionEnded.Broadcast(false, Failure);
}

void USDBMissionComponent::ClearCast()
{
    StopScene();
    StopVoice();
    SetLocked(false);
    EndChase();
    for (auto& NPC : Rivals) if (NPC.IsValid()) NPC->GetOwner()->Destroy();
    Rivals.Reset();
    if (IsValid(Companion))
    {
        USDBPoliceLibrary::SetPoliceEnabled(Companion, true);
        Companion->Destroy();
    }
    Companion = nullptr;
    if (IsValid(Car) && PC->VehicleDriver->Vehicle.Get() != Car) Car->Destroy();
    else if (IsValid(Car) && Script.Steps.IsValidIndex(Index) && Step().Action == ESDBMissionAction::Ride)
        Car->Park();
    if (IsValid(FirstCar) && PC->VehicleDriver->Vehicle.Get() != FirstCar) FirstCar->Destroy();
    FirstCar = nullptr;
    Car = nullptr;
    CarPoint.Reset();
    Trail.Reset();
    bWalking = bSeated = false;
    SeatPhase = 0;
    NextPartnerAttempt = 0.;
    if (bRouting) PC->CityMap->ClearDestination();
    if (bSavedGoal) PC->CityMap->SetDestination(SavedGoal);
    bRouting = bSavedGoal = false;
}

void USDBMissionComponent::StartScene()
{
    SetLocked(true);
    if (Step().Sequence.IsEmpty()) return;
    if (auto* Film = LoadObject<ULevelSequence>(nullptr, *Step().Sequence))
    {
        ALevelSequenceActor* Actor = nullptr;
        FMovieSceneSequencePlaybackSettings Settings;
        Playback = ULevelSequencePlayer::CreateLevelSequencePlayer(GetWorld(), Film, Settings, Actor);
        SequenceActor = Actor;
        if (Actor && Step().bRelativeCamera)
        {
            if (auto* Data = Cast<UDefaultLevelSequenceInstanceData>(Actor->DefaultInstanceData))
            {
                FVector Offset = PC->GetPawn()->GetActorLocation() - Point(Step().Point).GetLocation();
                Offset.Z -= 88.;
                Data->TransformOrigin = FTransform(Offset);
                Actor->bOverrideInstanceData = true;
                Companion->SetActorLocation(PC->GetPawn()->GetActorLocation() + FVector(108, 0, -88));
                Companion->SetActorRotation(FRotator(0,180,0));
            }
        }
        if (Playback) Playback->Play();
    }
}

void USDBMissionComponent::StopScene()
{
    if (IsValid(Playback)) Playback->Stop();
    if (IsValid(SequenceActor)) SequenceActor->Destroy();
    Playback = nullptr;
    SequenceActor = nullptr;
    if (bLocked && PC->GetPawn()) PC->SetViewTarget(PC->GetPawn());
    SetLocked(false);
}

void USDBMissionComponent::SkipScene()
{
    if (IsScene()) Advance();
}

void USDBMissionComponent::StopVoice()
{
    if (IsValid(Voice)) Voice->Stop();
    Voice = nullptr;
}

void USDBMissionComponent::Dialogue(double Time)
{
    const auto& Lines = Step().Lines;
    if (Time >= VoiceEnd) StopVoice();
    if (!Lines.IsValidIndex(NextLine) || Lines[NextLine].At > Time) return;
    while (Lines.IsValidIndex(NextLine+1) && Lines[NextLine+1].At <= Time) ++NextLine;
    const auto& Cue = Lines[NextLine++];
    StopVoice();
    VoiceEnd = Cue.At + Cue.Duration;
    if (Time >= VoiceEnd) return;
    if (!Cue.Voice.IsEmpty())
    {
        if (auto* Clip = LoadObject<USoundBase>(nullptr, *Cue.Voice))
            Voice = UGameplayStatics::SpawnSound2D(this, Clip);
    }
    OnDialogue.Broadcast(CurrentStage(), Cue.Speaker, Cue.Text);
}

bool USDBMissionComponent::RequiresPassengerSeat(const ASDBDrivableVehicle& Vehicle) const
{
    return Phase == EPhase::Running && Step().Action == ESDBMissionAction::Ride && Car == &Vehicle;
}

bool USDBMissionComponent::Driving() const
{
    return IsValid(Car) && PC->VehicleDriver->Vehicle.Get() == Car && PC->VehicleDriver->IsSeated();
}

int32 USDBMissionComponent::Remaining() const
{
    int32 Count = 0;
    for (const auto& NPC : Rivals) if (NPC.IsValid() && NPC->GetEnemyState() != ESDBEnemyState::Defeated) ++Count;
    return Count;
}

FString USDBMissionComponent::Objective() const
{
    if (IsFailed()) return Failure;
    if (Phase == EPhase::Streaming) return TEXT("체크포인트 불러오는 중");
    if (Phase == EPhase::Off || HasWon()) return {};
    using E = ESDBMissionAction;
    if (Step().Action == E::Ride)
    {
        if (bRideArrived) return TEXT("목적지에 도착했다. 차에서 내려라");
        if (!Driving()) return TEXT("임무 차량의 조수석에 타라");
    }
    if (Step().Action == E::Encounter)
        return FString::Printf(TEXT("%s   ·   %d명 남음"), *Step().Objective, Remaining());
    if ((Step().Action == E::Drive || Step().Action == E::Chase) && !Driving())
        return TEXT("준호와 함께 타던 차량으로 돌아가라");
    return Step().Objective;
}

bool USDBMissionComponent::Marker(FVector& Out) const
{
    if (!IsAvailable() && Phase != EPhase::Running) return false;
    using E = ESDBMissionAction;
    if (IsScene()) return false;
    if (Step().Action == E::Encounter)
    {
        for (const auto& NPC : Rivals)
            if (NPC.IsValid() && NPC->GetEnemyState() != ESDBEnemyState::Defeated)
            {
                Out = NPC->GetOwner()->GetActorLocation();
                return true;
            }
        return false;
    }
    if (IsValid(Car) && (Step().Action == E::Board ||
        ((Step().Action == E::Drive || Step().Action == E::Chase || Step().Action == E::Ride) && !Driving())))
        Out = Car->GetActorLocation();
    else Out = Point(Step().Point).GetLocation();
    return true;
}

void USDBMissionComponent::TickComponent(float Delta, ELevelTick TickType, FActorComponentTickFunction* Fn)
{
    Super::TickComponent(Delta, TickType, Fn);
    if (Phase == EPhase::Off || IsFailed() || !PC || !PC->GetPawn() || PC->IsDefeated()) return;
    APawn* Player = PC->GetPawn();
    Elapsed += Delta;
    if (HasWon())
    {
        if (Elapsed > 6.) Phase = EPhase::Off;
        return;
    }
    const auto& S = Step();
    if (Phase == EPhase::Streaming)
    {
        if (Elapsed > 25.) { Fail(TEXT("체크포인트를 불러올 수 없습니다")); return; }
        const FTransform& Spawn = Point(S.Checkpoint);
        auto* WP = GetWorld()->GetSubsystem<UWorldPartitionSubsystem>();
        if (!bLocked || FVector::Dist(Player->GetActorLocation(), Spawn.GetLocation()) > 120.)
        {
            SetLocked(true);
            Player->SetActorTransform(Spawn, false, nullptr, ETeleportType::TeleportPhysics);
            PC->SetControlRotation(Spawn.Rotator());
            return;
        }
        if (Elapsed < .65 || (WP && !WP->IsAllStreamingCompleted() && Elapsed < 12.)) return;
        Player->SetActorTransform(Spawn, false, nullptr, ETeleportType::TeleportPhysics);
        SetLocked(false);
        Start(Index);
        return;
    }
    const bool bFoot = !PC->VehicleDriver->BlocksOnFootActions();
    const FVector Here = Driving() ? Car->GetActorLocation() : Player->GetActorLocation();
    const FVector Goal = Point(S.Point).GetLocation();
    const double Distance = FVector::Dist2D(Here, Goal);
    const bool bNear = Distance <= S.Radius && FMath::Abs(Here.Z - Goal.Z) < 240.;
    if (IsAvailable())
    {
        if (!bNear) bLeftStart = true;
        if (bLeftStart && Distance < 8500. && !IsValid(Companion) && Elapsed >= NextPartnerAttempt)
        {
            Companion = SpawnPartner(Point(Script.StartPartner));
            NextPartnerAttempt = Elapsed + 5.;
        }
        if (Distance > 12000. && IsValid(Companion))
        {
            Companion->Destroy();
            Companion = nullptr;
        }
        if (bNear && bLeftStart && bFoot && !PC->CityMap->bMapOpen) Start(0);
        return;
    }
    if (!IsValid(Companion)) { Fail(TEXT("준호와 헤어졌습니다")); return; }
    using E = ESDBMissionAction;
    const bool bVehicle = S.Action == E::Board || S.Action == E::Drive || S.Action == E::Park || S.Action == E::Chase || S.Action == E::Ride;
    if (bVehicle && (!IsValid(Car) || Car->IsDriveDisabled()))
    {
        Fail(TEXT("임무 차량을 사용할 수 없습니다"));
        return;
    }
    if (bVehicle && !Driving() && FVector::Dist2D(Here, Car->GetActorLocation()) > 14000.)
    {
        Fail(TEXT("임무 차량에서 너무 멀어졌습니다"));
        return;
    }
    if ((S.Action == E::Walk || S.Action == E::Encounter) && Distance > 9500. + S.Radius)
    {
        Fail(TEXT("금화회관을 이탈했습니다"));
        return;
    }
    Follow(Delta);
    Dialogue(IsValid(Playback) ? Playback->GetCurrentTime().AsSeconds() : Elapsed);
    if (Phase != EPhase::Running || &Step() != &S) return;
    switch (S.Action)
    {
    case E::Scene:
        if (IsValid(Playback) ? !Playback->IsPlaying() : Elapsed >= S.Duration) Advance();
        break;
    case E::Walk:
        if (bFoot && bNear) Advance();
        break;
    case E::Board:
        if (Driving()) Advance();
        break;
    case E::Ride:
        if (PC->VehicleDriver->Vehicle.Get() == Car && PC->VehicleDriver->State == ESDBVehicleDriverState::Exiting)
            bRideArrived = FVector::Dist2D(Car->GetActorLocation(), Goal) <= S.Radius &&
                FMath::Abs(Car->GetActorLocation().Z - Goal.Z) < 240.;
        if (bRideArrived && bFoot && Car->IsStopped()) { Advance(); break; }
        if (!Driving())
        {
            LastRideProgress = Elapsed;
            break;
        }
        if (!bSeated || Companion->GetAttachParentActor() != Car ||
            PC->VehicleDriver->State != ESDBVehicleDriverState::Riding)
        {
            Fail(TEXT("동료가 운전석에 탑승하지 못했습니다"));
            break;
        }
        if (bNear)
        {
            bRideArrived = Car->BrakeForExit(true);
            LastRideProgress = Elapsed;
            break;
        }
        bRideArrived = false;
        if (FVector::DistSquared2D(Here, LastRidePosition) > FMath::Square(200.))
        {
            LastRideProgress = Elapsed;
            LastRidePosition = Here;
        }
        if (Elapsed - LastRideProgress > 25.)
        {
            Fail(TEXT("차량이 더 이상 이동할 수 없습니다"));
            break;
        }
        PartnerDriver.Stopped = Car->IsStopped() ? PartnerDriver.Stopped + Delta : 0.f;
        PartnerDriver.Drive(*Car, Goal, GetWorld()->GetTimeSeconds(), 1450., S.Radius * .55, Companion, Player);
        break;
    case E::Drive:
        if (Driving() && bNear) Advance();
        break;
    case E::Park:
        if (bFoot && bNear && FVector::Dist2D(Car->GetActorLocation(), Goal) <= S.Radius && Car->GetVelocity().Size2D() < 70.) Advance();
        break;
    case E::Encounter:
        if (Remaining() == 0) Advance();
        break;
    case E::Chase:
        if (TickChase(Delta)) Advance();
        break;
    }
}

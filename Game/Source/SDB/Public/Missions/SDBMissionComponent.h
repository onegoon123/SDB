#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "AI/SDBPolicePatrol.h"
#include "SDBMissionComponent.generated.h"

class ALevelSequenceActor;
class ASDBDrivableVehicle;
class ASDBPlayerController;
class UAnimSequence;
class ULevelSequencePlayer;
class USDBEnemyComponent;
struct FInputKeyEventArgs;

// One-shot handoff across the controller's existing RestartLevel path. No disk save.
UCLASS()
class SDB_API USDBMissionResume : public UGameInstanceSubsystem
{
    GENERATED_BODY()
public:
    FString Map, Stage;
};

enum class ESDBMissionAction : uint8 { Scene, Board, Drive, Park, Walk, Encounter, Chase, Ride };

struct FSDBMissionLine
{
    double At = 0., Duration = 0.;
    FString Speaker, Text, Voice;
};

struct FSDBMissionStep
{
    FString Id, Objective, Point, Checkpoint, Sequence, VehiclePoint, PartnerPoint;
    ESDBMissionAction Action = ESDBMissionAction::Walk;
    double Radius = 0., Duration = 0.;
    bool bRelativeCamera = false;
    TArray<FString> Spawns;
    TArray<FSDBMissionLine> Lines;
};

struct FSDBMissionScript
{
    FString Title, Map, Vehicle, Partner, Walk, Idle, StartPartner;
    TMap<FString, FTransform> Points;
    TArray<FSDBMissionStep> Steps;
    bool Load(const FString& File);
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FSDBMissionStepEvent, FName, Stage);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FSDBMissionResultEvent, bool, bCompleted, const FString&, Reason);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FSDBMissionDialogueEvent, FName, Stage, const FString&, Speaker, const FString&, Line);

UCLASS(ClassGroup=(SDB))
class SDB_API USDBMissionComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    USDBMissionComponent();
    /** Content-relative mission script. Leave empty for free roam. */
    UPROPERTY(EditDefaultsOnly, Category="Mission") FString ScriptFile;
    UPROPERTY(BlueprintAssignable, Category="Mission") FSDBMissionStepEvent OnStageStarted;
    UPROPERTY(BlueprintAssignable, Category="Mission") FSDBMissionDialogueEvent OnDialogue;
    UPROPERTY(BlueprintAssignable, Category="Mission") FSDBMissionResultEvent OnMissionEnded;
    UFUNCTION(BlueprintPure, Category="Mission") FName CurrentStage() const;
    UFUNCTION(BlueprintCallable, Category="Mission") void SkipScene();
    UFUNCTION(BlueprintCallable, Category="Mission") void RetryCheckpoint();
    UFUNCTION(BlueprintCallable, Category="Mission") void AbandonMission();
    bool Input(const FInputKeyEventArgs& Args);
    void SaveRestart();
    bool RequiresPassengerSeat(const ASDBDrivableVehicle& Vehicle) const;
    bool IsScene() const;
    bool BlocksInput() const;
    bool HasPresentation() const;
    bool IsFailed() const;
    bool HasWon() const;
    bool IsAvailable() const;
    FString Objective() const;
    bool Marker(FVector& Out) const;
    const FString& Title() const { return Script.Title; }

protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction) override;

private:
    enum class EPhase : uint8 { Off, Available, Streaming, Running, Failed, Won };
    EPhase Phase = EPhase::Off;
    FSDBMissionScript Script;
    int32 Index = 0, Checkpoint = 0, NextLine = 0;
    double Elapsed = 0., VoiceEnd = 0., NextBurst = 0., SuppressedUntil = 0., ChaseTime = 0.;
    FString Failure, CarPoint;
    FVector SavedGoal = FVector::ZeroVector;
    bool bSavedGoal = false, bRouting = false, bLocked = false, bSeated = false, bWalking = false;
    bool bLeftStart = true, bChaseStarted = false, bPassedGoal = false;
    double RetryAt = 0., NextPartnerAttempt = 0.;
    FSDBRoadDriver PartnerDriver;
    bool bRideArrived = false;
    double LastRideProgress = 0.;
    FVector LastRidePosition = FVector::ZeroVector;
    uint8 SeatPhase = 0;
    TArray<FVector> Trail;
    TArray<TWeakObjectPtr<USDBEnemyComponent>> Rivals;
    UPROPERTY(Transient) TObjectPtr<ASDBPlayerController> PC;
    UPROPERTY(Transient) TObjectPtr<AActor> Companion;
    UPROPERTY(Transient) TObjectPtr<ASDBDrivableVehicle> FirstCar;
    UPROPERTY(Transient) TObjectPtr<ASDBDrivableVehicle> Car;
    UPROPERTY(Transient) TObjectPtr<UAnimSequence> Walk;
    UPROPERTY(Transient) TObjectPtr<UAnimSequence> Idle;
    UPROPERTY(Transient) TObjectPtr<ULevelSequencePlayer> Playback;
    UPROPERTY(Transient) TObjectPtr<ALevelSequenceActor> SequenceActor;
    UPROPERTY(Transient) TObjectPtr<UAudioComponent> Voice;
    UPROPERTY(Transient) FSDBPolicePatrol Chase;

    const FSDBMissionStep& Step() const { return Script.Steps[Index]; }
    const FTransform& Point(const FString& Key) const { return Script.Points.FindChecked(Key); }
    void Start(int32 At);
    void Enter();
    void Advance();
    void Fail(const FString& Reason);
    void ClearCast();
    void SetLocked(bool bLock);
    void StartScene();
    void StopScene();
    void Dialogue(double Time);
    void StopVoice();
    bool PrepareCar(const FString& Key);
    AActor* SpawnPartner(const FTransform& Transform);
    void Follow(float Delta);
    bool StartChase();
    bool TickChase(float Delta);
    void EndChase();
    bool Driving() const;
    int32 Remaining() const;
};

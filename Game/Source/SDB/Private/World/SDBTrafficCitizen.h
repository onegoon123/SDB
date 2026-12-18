#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "SDBTrafficCitizen.generated.h"

class ASDBDrivableVehicle;
class USDBHealthComponent;
class UAnimSequence;
class UCapsuleComponent;
class USkeletalMesh;
class USkeletalMeshComponent;

UENUM(BlueprintType)
enum class ESDBCitizenState : uint8
{
    Walking, Driving, Startled, Leaving, Down, Fleeing, Calling, Defending, Confronting, Fighting, VehicleImpact
};

/** A street pedestrian and a driver use the same health, collision and reaction rules. */
UCLASS()
class ASDBTrafficCitizen : public APawn
{
    GENERATED_BODY()

public:
    ASDBTrafficCitizen();
    void Configure(USkeletalMesh* Model, UAnimSequence* Walk, UAnimSequence* Run, float RunClipSpeed, FName TrafficRole);
    void React(APawn& Player, bool Attacked);
    void ReactToMelee(APawn& Player, bool bCounter);
    void BeginCall(double Seconds);
    void EndCall();
    bool IsInImpact() const { return State == ESDBCitizenState::VehicleImpact; }
    bool IsReacting() const { return IsInImpact() || ReactionUntil>0.; }
    double FightUntil() const { return State == ESDBCitizenState::Fighting ? ReactionUntil : 0.; }
    bool IsPreparingStrike(const AActor* Victim, double Contact) const
    {
        return State == ESDBCitizenState::Fighting && Threat.Get() == Victim && CounterAt == Contact;
    }
    float CruiseScale = 1.f;
    float Pace = 1.f;
    void ObserveStreet(const FVector& Player, const FVector* PassingCar, ASDBTrafficCitizen* Neighbor, bool bRain, double Now);
    void PlanChat(double At) { NextIdle = At; }
    void KnockDown(const FVector& From);
    bool IsProne(double Now) const { return Now < RiseAt; }
    void ObserveIncident(const FVector& Location, bool Record);
    void BeginDispute(ASDBTrafficCitizen& Opponent, bool First);
    void Protest(APawn& Player);
    void HearHorn(const FVector& Origin);
    bool IsYielding(double Now) const { return Now < YieldUntil; }
    bool IsIdle(double Now) const { return Now < IdleUntil; }
    UFUNCTION(BlueprintPure, Category="Citizen") bool HasUmbrella() const;
    UFUNCTION(BlueprintPure, Category="Citizen") bool IsTakingCover() const { return bHasCover; }
    UFUNCTION(BlueprintPure, Category="Citizen") bool IsChatting() const { return Partner.IsValid(); }
    bool Sit(ASDBDrivableVehicle& Vehicle);
    void SetPoseInterval(float Seconds);
    bool CanReuseWalker() const;
    bool RelocateWalker(const FVector& Center, const FRotator& Facing);
    bool CanRemoveBody() const;
    void RemoveBody(const FVector& Center);
    bool FindStepOut(const ASDBDrivableVehicle& Vehicle, bool bRight, FVector& OutCenter) const;
    void SetExtractionPose(UAnimSequence& Clip, float Time, const FTransform& Origin);
    void StepOut(const FVector& Center, bool bRight, bool bFlee = true);
    void WalkTo(const FVector& Feet, const FVector& Direction, float DeltaSeconds);
    bool IsEscaping() const { return EscapeUntil > 0 && !IsDown(); }
    void Escape(float Dt, const FVector& Street, const FVector& ExitDirection);
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
    USkeletalMeshComponent* GetImpactBody() const { return Body.Get(); }
    void BeginVehicleImpact();
    void EndVehicleImpact();
    bool IsDown() const { return State == ESDBCitizenState::Down; }
    bool IsDriving() const { return State == ESDBCitizenState::Driving; }
    virtual FVector GetVelocity() const override { return WalkVelocity; }
    virtual void Tick(float DeltaSeconds) override;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Citizen")
    ESDBCitizenState State = ESDBCitizenState::Walking;

private:
    UPROPERTY(VisibleAnywhere, Category="Citizen")
    TObjectPtr<UCapsuleComponent> Capsule;

    UPROPERTY(VisibleAnywhere, Category="Citizen")
    TObjectPtr<USkeletalMeshComponent> Body;

    UPROPERTY(VisibleAnywhere, Category="Citizen")
    TObjectPtr<USDBHealthComponent> Health;

    UPROPERTY(Transient)
    TObjectPtr<UAnimSequence> WalkAnimation;

    UPROPERTY(Transient)
    TObjectPtr<UAnimSequence> RunAnimation;

    UPROPERTY(Transient) TObjectPtr<class USDBNPCComponent> Identity;
    UPROPERTY(Transient) TObjectPtr<class UStaticMeshComponent> Phone;
    friend class USDBFittedPose;
    friend class USDBStreetEvents;
    UPROPERTY(Transient) TObjectPtr<class UStaticMeshComponent> Umbrella;
    TWeakObjectPtr<ASDBTrafficCitizen> Partner;
    FVector LookAtPoint = FVector::ZeroVector;
    FVector CoverPoint = FVector::ZeroVector;
    FVector Separation = FVector::ZeroVector;
    double IdleFrom = 0., IdleUntil = 0., NextIdle = 0., LookUntil = 0., YieldUntil = 0., CoverUntil = 0.;
    double AvoidUntil = 0., FlinchFrom = 0., DuckUntil = 0.;
    bool bHasCover = false, bBrowsing = false;
    void ShowPhone();
    void CancelRoutine();
    void SeekShelter(const FVector& Origin, double Now);
    double RiseAt=0., LimpUntil=0.;
    bool bRecording=false;
    double ReactionUntil=0., CounterAt=0., NextReaction=0.;
    double NextPunchAt = 0.;
    bool bRightPunch = false;
    bool FightPlayer(float Dt, double Now);
    TWeakObjectPtr<APawn> Threat;
    void Gesture(bool Calling,bool Counter,float Duration);
    void HearGunshot(const FVector& Origin);
    FVector ChooseEscapePath(const FVector& Preferred) const;
    FVector Danger = FVector::ZeroVector;
    FVector EscapeDirection = FVector::ZeroVector;
    double EscapeUntil = 0;
    double NextSteer = 0;
    float ClipSpeed = 0;
    float RunSpeed = 0;
    float CurrentSpeed = 0;
    float Side = 1;
    void MoveOnFoot(const FVector& Target, const FRotator& Facing);
    UPROPERTY(Transient) TObjectPtr<UAnimSequence> IdleAnimation;
    void StartWalking();
    void UpdateStride(bool bRunning = false);
    bool TryDetour(const FVector& From, const FVector& Toward);
    FVector Detour = FVector::ZeroVector;
    double DetourUntil = 0.;
    double BlockedFor = 0.;
    double NextDetour = 0.;
    float BypassSide = 1.f;
    void HealthChanged(float Remaining);
    double PauseUntil = 0;
    float SavedPoseInterval = 0.f;
    FVector WalkVelocity = FVector::ZeroVector;
    FVector Retreat = FVector::ZeroVector;
};

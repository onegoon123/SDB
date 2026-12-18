#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "MoverSimulationTypes.h"
#include "SDBEnemyComponent.generated.h"

class AAIController;
class APawn;
class UMaterialInstanceDynamic;
class USDBWeaponComponent;
class USDBWeaponDefinition;
class USDBWeaponOverlayAnimInstance;
enum class ESDBWantedLevel : uint8;

UENUM(BlueprintType)
enum class ESDBEnemyState : uint8
{
    Idle,
    Pursuing,
    Windup,
    Recovering,
    Returning,
    Defeated,
    Firing,
    WatchingLastSeen,
    Investigating,
    Searching,
    TakingCover,
    InCover,
    Guarding,
    Evading,
    Countering
};

/** Runs the enemy encounter rules on an existing GASP Pawn. */
UCLASS(ClassGroup=(SDB))
class SDB_API USDBEnemyComponent : public UActorComponent, public IMoverInputProducerInterface
{
    GENERATED_BODY()

public:
    USDBEnemyComponent();
    static void SpawnFromMarkers(const APawn& TemplatePawn, const USDBWeaponComponent& PlayerWeapons);
#if !UE_BUILD_SHIPPING
    static void SpawnSparringGroup(UWorld* World);
#endif
    bool IsPreparingStrike(const AActor* Victim, double Contact) const
    {
        return IsComponentTickEnabled() && Target.Get() == Victim && ActionEndsAt == Contact &&
            (State == ESDBEnemyState::Windup || State == ESDBEnemyState::Countering);
    }
    static USDBEnemyComponent* SpawnRival(const APawn& Player, const FTransform& Transform,
        const USDBWeaponComponent& PlayerWeapons, bool bDriver = false);
    static USDBEnemyComponent* SpawnHideoutGuard(const APawn& Player, const FTransform& Transform,
        const USDBWeaponComponent& PlayerWeapons, bool bHasFirearms, bool bRifle);
    static USDBEnemyComponent* SpawnOfficer(const APawn& Player, const FTransform& Transform,
        const USDBWeaponComponent& PlayerWeapons, ESDBWantedLevel Level, bool bDriver = false);
    void ResumeFootPursuit();
    void ReactToStrike(bool bCounter);
    void AnticipateStrike(APawn& Attacker, bool bKick);
    float DefendStrike(const APawn& Attacker, float Damage) const;
    void PunishMiss(APawn& Attacker);
    void SetVehicleMode(bool Seated);
    void CommandWalk(const FVector& Point);
    void PursueHideout(const FVector& Lead);
    void ReleaseWalk() { WalkCommand.Reset(); }
    bool IsGang() const { return bGang; }
    virtual void ProduceInput_Implementation(int32 SimTimeMs, FMoverInputCmdContext& InputCmdResult) override;
    UFUNCTION(BlueprintPure, Category="Police") bool IsPoliceOfficer() const { return bPolice; }
    void SetPoliceSlot(int32 Slot) { PoliceSlot = Slot; }
    bool HasWalkCommand() const { return WalkCommand.IsSet(); }
    void AuthorizePistol(const USDBWeaponComponent& PlayerWeapons);
    bool CanSee(const APawn& Other) const;
    UFUNCTION(BlueprintPure, Category="Enemy") ESDBEnemyState GetEnemyState() const { return State; }
    UFUNCTION(BlueprintPure, Category="Enemy") bool IsRifleEnemy() const;
    UFUNCTION(BlueprintPure, Category="Enemy") bool IsPistolEnemy() const;
    UFUNCTION(BlueprintPure, Category="Enemy") bool IsLowCover() const { return State == ESDBEnemyState::InCover && bLowCover; }
    float CoverElapsed(double Now) const { return static_cast<float>(Now - CoverStarted); }
    UFUNCTION(BlueprintPure, Category="Enemy") bool IsArmedEnemy() const { return WeaponDefinition != nullptr; }

protected:
    void BeginPlay() override;
    void EndPlay(const EEndPlayReason::Type Reason) override;
    void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction) override;

private:
    void HandleHealthChanged(float NewHealth);
    void EquipRangedWeapon(APawn& Pawn);
    bool CanUseRangedWeapon() const;
    FLinearColor GetIdleTint() const;
    void SetTint(const FLinearColor& Color) const;
    enum class ERole : uint8 { Enemy, Officer, Gang };
    enum class ELoadout : uint8 { Unarmed, Pistol, Rifle };
    static USDBEnemyComponent* SpawnNPC(const APawn& TemplatePawn, const FTransform& Transform,
        const USDBWeaponComponent& PlayerWeapons, ELoadout Loadout, ERole Role, bool bDriver = false);
    void FollowPoliceLead(const FVector& Goal, double Now, ESDBWantedLevel Level, bool bRestrain = false);
    bool FlankOnFoot(const FVector& Position, const FVector& Lead, double Now);
    bool FireRangedShot(const APawn& Player, double Now);
    int32 PoliceSlot = 0;
    double NextFlank = 0.;
    double FlankUntil = 0.;
    FVector FlankOffset = FVector::ZeroVector;
    bool bPolice = false;
    bool bGang = false;
    TOptional<FVector> WalkCommand;
    TOptional<FVector> HideoutLead;
    double AdvanceUntil = 0.;
    bool bPatrolDriver = false;
    bool bWrapsPawnInput = false;
    FVector DirectVelocity = FVector::ZeroVector;
    double NextDecision = 0.0;
    struct FRangedExposure
    {
        FVector AimPoint = FVector::ZeroVector;
        double Fraction = 0.0;
    };

    FRangedExposure SampleRangedExposure(const APawn& Other, const FVector& Origin, bool bSightOnly = false) const;
    double GetRangedAimError(const APawn& Other, const FRangedExposure& Shot) const;
    void ClearAttackFocus();
    void AimAtLocation(const FVector& Location);
    void StartReturning();
    void UpdateRangedSearch(double Now, bool bLostBehindCover);
    void BeginSearch(const FVector& Center, double Now);
    void AdvanceSearch(double Now);
    void UpdateRangedAttack(APawn* Player, const TOptional<FRangedExposure>& Shot, double Now);
    void BeginRangedAttack(APawn& Player, const FVector& AimPoint, double Now);
    void FinishAttack(double Now, double Recovery, bool bKeepAim = false);
    void BeginMelee(APawn& Player, bool bCounter);
    bool CanRespond(const APawn& Attacker) const;
    double NextDefense = 0.;
    double ResponseAfter = 0.;
    double GuardAfter = 0.;
    bool bStepRight = false;
    void MoveTowards(const FVector& Goal, float AcceptanceRadius, double Now);
    bool TryTakeCover(const APawn& Player, double Now, float Range);
    bool UpdateCover(APawn& Player, double Now, float Range, int32 ShotsPerAttack);
    void LeaveCover();
    TWeakObjectPtr<AActor> CoverActor;
    FVector CoverGoal = FVector::ZeroVector;
    double NextCoverScan = 0.;
    double CoverStarted = 0.;
    double NextCoverAttack = 0.;
    bool bLowCover = false;

    UPROPERTY(Transient) TObjectPtr<AAIController> AI;
    UPROPERTY(Transient) TObjectPtr<USDBWeaponComponent> RangedWeapon;
    UPROPERTY(Transient) TObjectPtr<USDBWeaponDefinition> WeaponDefinition;
    UPROPERTY(Transient) TSubclassOf<USDBWeaponOverlayAnimInstance> CombatOverlayClass;
    UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInstanceDynamic>> TintMaterials;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Enemy|Aim", meta=(AllowPrivateAccess="true", Units="cm"))
    double AimErrorRadius = 0.0;
    TWeakObjectPtr<APawn> Target;
    FVector Home = FVector::ZeroVector;
    FVector LastSeenPosition = FVector::ZeroVector;
    FVector LastSeenAimPoint = FVector::ZeroVector;
    FVector LastMoveGoal = FVector::ZeroVector;
    FVector InvestigationGoal = FVector::ZeroVector;
    TArray<FVector> SearchPoints;
    int32 NextSearchPoint = 0;
    bool bLookingAround = false;
    double LastSeenAt = 0.0;
    double NextMoveAt = 0.0;
    double ActionEndsAt = 0.0;
    double BurstExpiresAt = 0.0;
    int32 BurstShotsRemaining = 0;
    int32 CoverShotsRemaining = 0;
    double NextCoverShotAt = 0.0;
    double CoverFireEndsAt = 0.0;
    ESDBEnemyState State = ESDBEnemyState::Idle;
    FTimerHandle HitFlashTimer;
};

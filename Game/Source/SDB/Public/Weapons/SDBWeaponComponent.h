#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Weapons/SDBWeaponDefinition.h"
#include "MoverSimulationTypes.h"
#include "SDBWeaponComponent.generated.h"

class ASDBWeaponActor;
class ASDBDrivableVehicle;
class APlayerController;
class APawn;
class UAudioComponent;
class USkeletalMeshComponent;
class UAnimSequence;
class USDBWeaponOverlayAnimInstance;
class UMoverComponent;
enum class EVisibilityBasedAnimTickOption : uint8;

UENUM(BlueprintType)
enum class ESDBWeaponState : uint8 { Holstered, Equipping, Ready, Reloading, Switching, Holstering };

enum class ESDBHitConfirmation : uint8 { None, Hit, EnemyKilled };

UCLASS(ClassGroup=(SDB), meta=(BlueprintSpawnableComponent))
class SDB_API USDBWeaponComponent : public UActorComponent, public IMoverInputProducerInterface
{
    GENERATED_BODY()
public:
    USDBWeaponComponent();
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Weapons") TArray<TObjectPtr<USDBWeaponDefinition>> WeaponDefinitions;
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Weapons") TSubclassOf<USDBWeaponOverlayAnimInstance> OverlayClass;
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Weapons|Animation", meta=(ClampMin="0.01", ClampMax="2.0"))
    float PistolEquipBlendInSeconds = .20f;
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Weapons|Animation", meta=(ClampMin="0.01", ClampMax="2.0"))
    float PistolHolsterBlendInSeconds = .12f;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Weapons") ESDBWeaponState WeaponState = ESDBWeaponState::Holstered;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Weapons") int32 SelectedIndex = INDEX_NONE;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Weapons") int32 PendingWeaponIndex = INDEX_NONE;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Weapons") int32 ShotsFired = 0;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Weapons") int32 HitsRegistered = 0;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Weapons") float LastShotTime = -100.f;
    UFUNCTION(BlueprintCallable, Category="Weapons") void EquipWeapon(int32 Index);
    UFUNCTION(BlueprintCallable, Category="Weapons") void HolsterWeapon();
    UFUNCTION(BlueprintCallable, Category="Weapons") void ToggleWeapon();
    UFUNCTION(BlueprintCallable, Category="Weapons") void CycleWeapon();
    void StepWeapon(int32 Direction);
    UFUNCTION(BlueprintCallable, Category="Weapons") void StartFire();
    UFUNCTION(BlueprintCallable, Category="Weapons") void StopFire();
    UFUNCTION(BlueprintCallable, Category="Weapons") void Reload();
    UFUNCTION(BlueprintPure, Category="Weapons") USDBWeaponDefinition* GetDefinition() const;
    UFUNCTION(BlueprintPure, Category="Weapons") int32 GetAmmo() const;
    UFUNCTION(BlueprintPure, Category="Weapons") int32 GetReserveAmmo() const;
    UFUNCTION(BlueprintPure, Category="Weapons") bool IsAiming() const;
    UFUNCTION(BlueprintPure, Category="Weapons") float GetSpreadDegrees() const;
    double GetLastConfirmedHitTime() const { return LastConfirmedHitTime; }
    ESDBHitConfirmation GetLastHitConfirmation() const { return LastHitConfirmation; }
    UFUNCTION(BlueprintPure, Category="Weapons") bool ShouldUseAimPose() const;
    UFUNCTION(BlueprintPure, Category="Weapons") bool IsUsingMovingPose() const;
    UFUNCTION(BlueprintPure, Category="Weapons") FVector GetAimTargetWorld() const;
    /** First intervening surface on the unspread player shot, or a wall at point blank range. */
    UFUNCTION(BlueprintPure, Category="Weapons") bool GetAimObstruction(FVector& ImpactPoint) const;
    virtual void ProduceInput_Implementation(int32 SimTimeMs, FMoverInputCmdContext& InputCmdResult) override;
    void SetPawn(APawn* Pawn);
    bool Resupply(ESDBWeaponType Type, bool bSingleMagazine = false);
    ASDBWeaponActor* DropOnDeath(const FVector& InheritedVelocity);
    void SetVehicleInputSuspended(bool bSuspended);
    void SetDrivingVehicle(ASDBDrivableVehicle* Vehicle, bool bRiding = false);
    void EquipDrivingPistol();
    bool IsDrivingWeaponMode() const { return DrivingVehicle.IsValid(); }
    bool IsVehicleAiming() const;
    bool IsPassengerRifle() const;
    FVector GetPassengerWindowCenter() const;
    FVector GetDrivingForward() const;
    void SetAITarget(APawn* Target, TOptional<FVector> AimPoint = {});
    void SetAIAimPoint(const FVector& Point);
    FVector GetAIMuzzleLocation() const;
    bool TryFireAIShot(double AimErrorRadius);
    bool TryDischargeTaser(APawn& Target);
    UFUNCTION(BlueprintPure, Category="Weapons|Animation") float GetActionTime() const;
    UFUNCTION(BlueprintPure, Category="Weapons|Animation") float GetActionPlaybackTime() const;
    UFUNCTION(BlueprintPure, Category="Weapons|Animation") float GetActionBlendInTime() const;
    uint32 GetActionRevision() const { return ActionRevision; }
    float GetActionWeight() const;
    float GetHandGripWeight() const;
    UAnimSequence* GetActionAnimation() const;
    bool ShouldOverlay() const;
    bool IsBoundToPawn(const APawn* Pawn) const { return ControlledPawn.Get() == Pawn; }
protected:
    virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction) override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
private:
    UPROPERTY() TObjectPtr<APawn> ControlledPawn;
    UPROPERTY() TObjectPtr<USkeletalMeshComponent> CharacterMesh;
    UPROPERTY() TObjectPtr<ASDBWeaponActor> WeaponActor;
    UPROPERTY() TObjectPtr<UMoverComponent> CharacterMover;
    UPROPERTY() TArray<TObjectPtr<UObject>> OriginalInputProducers;
    TArray<int32> MagazineAmmo;
    TArray<int32> ReserveAmmo;
    TWeakObjectPtr<APawn> AITarget;
    TWeakObjectPtr<ASDBDrivableVehicle> DrivingVehicle;
    TOptional<EVisibilityBasedAnimTickOption> OriginalMeshTickOption;
    TOptional<FVector> AITargetAimPoint;
    FVector LastAIAimPoint = FVector::ZeroVector;
    bool bAimingAtPoint = false;
    bool bVehicleInputSuspended = false;
    int32 OnFootWeaponIndex = INDEX_NONE;
    bool bRestoreOnFootWeapon = false;
    bool bInitializedDrivingLoadout = false;
    bool bPassengerSeat = false;
    FBox PassengerWindow = FBox(ForceInit);
    void SetPassengerWindow(bool bOpen);
    bool IsInputSuspended() const;
    bool bTriggerHeld = false;
    bool bPendingShot = false;
    bool bAttachedToHand = false;
    bool bPawnDefeated = false;
    float ActionStartTime = 0.f;
    float ActionDuration = 0.f;
    int32 NextReloadSound = 0;
    TArray<TWeakObjectPtr<UAudioComponent>, TInlineAllocator<3>> ActiveReloadSounds;
    float SwitchStartTime = 0.f;
    uint32 ActionRevision = 0;
    float SpreadBloom = 0.f;
    double LastConfirmedHitTime = -1.0;
    ESDBHitConfirmation LastHitConfirmation = ESDBHitConfirmation::None;
    FVector2D RecoilKick = FVector2D::ZeroVector;
    FVector2D RecoilOffset = FVector2D::ZeroVector;
    FVector2D AppliedRecoil = FVector2D::ZeroVector;
    void BeginEquip(int32 Index);
    void BeginHolster(int32 Destination = INDEX_NONE);
    void ResetWeapon();
    void EnsureAmmo();
    bool CanFire(float Now) const;
    FHitResult TracePlayerLine(const FVector& Start, const FVector& End) const;
    FVector TraceCameraAim(const FVector& Start, const FVector& End) const;
    FHitResult TracePlayerShot(const FVector& VisualMuzzle, const FVector& AimPoint, FVector& Direction) const;
    void RecordShot(float Now);
    float GetRecoveredBloom(float Now) const;
    void UpdateCameraRecoil(APlayerController& Controller, float DeltaTime);
    ESDBHitConfirmation ApplyWeaponHit(FHitResult& Hit, const FVector& Direction, AController& Shooter, bool bSpawnParticles);
    void TryFire();
    void CancelFireRequests();
    bool IsTraversing() const;
    UFUNCTION() void OnMovementModeChanged(const FName& PreviousMode, const FName& NewMode);
    void CancelReload();
    void AttachToHand();
    void DestroyVisual();
    void RestoreMoverInput();
    void InstallMoverInput();
};

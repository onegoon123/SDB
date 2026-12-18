#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Vehicles/SDBVehicleRider.h"
#include "SDBVehicleImpactRecoveryComponent.generated.h"

class APlayerController;
class ASDBDrivableVehicle;

/** Keeps collision recovery on the struck pawn even after the vehicle drives away. */
UCLASS(ClassGroup=(SDB))
class SDB_API USDBVehicleImpactRecoveryComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    USDBVehicleImpactRecoveryComponent();
    static void ApplyImpact(APawn& Victim, ASDBDrivableVehicle& Vehicle, float Damage, const FVector& Velocity,
                             const FVector& ImpactDirection);
    static void ApplyBlast(APawn& Victim, ASDBDrivableVehicle& Vehicle, float Damage, const FVector& Velocity);
    static void KnockDown(APawn& Victim, const FVector& Direction);
    static bool ApplyStun(APawn& Victim, const FVector& Direction, double Duration);
    bool IsStunRagdoll() const { return bRagdollActive && !bGettingUp && StunEnds > 0.; }
    static bool IsRecovering(const APawn* Victim);

    UFUNCTION(BlueprintPure, Category="Vehicle|Impact")
    bool IsInVehicleImpactRagdoll() const { return bRagdollActive; }

protected:
    virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction) override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    UPROPERTY(Transient) FSDBVehicleRider Recovery;
    TWeakObjectPtr<APlayerController> LockedPlayer;
    double ShockStarted = 0.;
    int32 LastPulse = -1;
    double ProneUntil = 0.;
    double StunEnds = 0.;
    double NextImpactAt = 0.0;
    TMap<FName, FVector2f> OriginalDamping;
    void SettlePedestrian(USkeletalMeshComponent& Body, bool bRestore);
    bool bRagdollActive = false;
    bool bGettingUp = false;

    static USDBVehicleImpactRecoveryComponent& GetOrCreate(APawn& Victim);
    void StartRagdoll(APawn& Victim, const ASDBDrivableVehicle& Vehicle, const FVector& Velocity,
                      const FVector& ImpactDirection, double Now);
    void UnlockMovement();
};

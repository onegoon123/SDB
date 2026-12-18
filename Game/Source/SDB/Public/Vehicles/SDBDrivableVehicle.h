#pragma once

#include "CoreMinimal.h"
#include "WheeledVehiclePawn.h"
#include "SDBDrivableVehicle.generated.h"

class UAnimSequence;
class UAnimMontage;
class UBoxComponent;
class UCameraComponent;
class USpringArmComponent;
class UStaticMeshComponent;
class USDBVehicleDamageComponent;

UCLASS(Blueprintable)
class SDB_API ASDBDrivableVehicle : public AWheeledVehiclePawn
{
    GENERATED_BODY()

public:
    ASDBDrivableVehicle();

    // The animation origin is measured in vehicle space. The driver clips face mesh +Y.
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Vehicle|Driver")
    FTransform DriverAnimationOrigin = FTransform(FRotator(0, -90, 0), FVector(-32, -46, 0));

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Vehicle|Driver")
    FVector DriverDoor = FVector(-60, -150, 0);

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Vehicle|Driver")
    TObjectPtr<UAnimSequence> EnterAnimation;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Vehicle|Driver")
    TObjectPtr<UAnimSequence> DriveAnimation;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Vehicle|Driver")
    TObjectPtr<UAnimSequence> ExitAnimation;

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Vehicle|Driver", meta=(ClampMin="2", Units="km/h"))
    float MaxWalkOutSpeedKmh = 8.0f;

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Vehicle|Driver")
    TObjectPtr<UAnimSequence> JumpExitAnimation;

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Vehicle|Driver")
    TObjectPtr<UAnimMontage> FaceDownGetUp;

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Vehicle|Driver")
    TObjectPtr<UAnimMontage> FaceUpGetUp;

    // Time and capsule position where the car-space jump pose hands off to Mover.
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Vehicle|Driver", meta=(ClampMin="0"))
    float JumpExitReleaseTime = 0.48f;

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Vehicle|Driver")
    FVector JumpExitLaunchOffset = FVector(5, -152, 102);

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Vehicle|Passenger")
    FTransform PassengerAnimationOrigin = FTransform(FRotator(0, -90, 0), FVector(-32, 46, 0));

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Vehicle|Passenger")
    FVector PassengerDoor = FVector(-60, 150, 0);

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Vehicle|Passenger")
    TObjectPtr<UAnimSequence> PassengerEnterAnimation;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Vehicle|Passenger")
    TObjectPtr<UAnimSequence> PassengerIdleAnimation;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Vehicle|Passenger")
    TObjectPtr<UAnimSequence> PassengerExitAnimation;

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Vehicle|Impact", meta=(ClampMin="1", Units="km/h"))
    float MinimumImpactSpeedKmh = 15.0f;

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Vehicle|Impact", meta=(ClampMin="1", Units="km/h"))
    float FullDamageImpactSpeedKmh = 55.0f;

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Vehicle|Impact", meta=(ClampMin="0"))
    float MinimumImpactDamage = 12.0f;

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Vehicle|Impact", meta=(ClampMin="0"))
    float MaximumImpactDamage = 100.0f;

    bool IsStopped() const;
    bool CanWalkOut() const;
    bool BrakeForExit(bool bExitAnimationFinished = false);
    void Park();
    bool RepositionTrafficCar(const FVector& Location, const FRotator& Rotation);
    bool CanReduceTrafficDetail() const;
    void SetTrafficInterval(float Seconds);
    void Drive(float Throttle, float Brake, float Steering, bool bHandbrake);
    void ApplyServiceBrake(float Strength, float Steering, bool bHandbrake);
    void CutDrivePower();
    bool IsDriveDisabled() const;
    USDBVehicleDamageComponent& GetOrCreateChainDamage(const USDBVehicleDamageComponent& Source);
    void AimCamera(double YawOffset, double Pitch);

protected:
    virtual void BeginPlay() override;
    virtual void Tick(float DeltaSeconds) override;

private:
    void ApplyDriveInputs(float Throttle, float Brake, float Steering, bool bHandbrake);
    void InitializePedestrianImpacts();
    void CheckPedestrianImpacts(float DeltaSeconds);

    TWeakObjectPtr<UBoxComponent> ImpactGuard;
    TWeakObjectPtr<UStaticMeshComponent> WalkingHull;
    TWeakObjectPtr<USDBVehicleDamageComponent> DamageComponent;
    FTransform PreviousImpactTransform;
    FVector PreviousImpactVelocity = FVector::ZeroVector;
    float TrafficInterval = 0.f;
    float FullMeshInterval = 0.f;
    bool bRestoreChaseArm = false;

    UPROPERTY(VisibleAnywhere, Category="Vehicle|Camera")
    TObjectPtr<USpringArmComponent> ChaseArm;

    UPROPERTY(VisibleAnywhere, Category="Vehicle|Camera")
    TObjectPtr<UCameraComponent> ChaseCamera;
};

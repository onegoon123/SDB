#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Vehicles/SDBVehicleRider.h"
#include "SDBVehicleDriverComponent.generated.h"

class ASDBDrivableVehicle;
class ASDBPlayerController;
class ASDBTrafficCitizen;

UENUM(BlueprintType)
enum class ESDBVehicleDriverState : uint8
{
    OnFoot,
    Entering,
    Driving,
    Exiting,
    JumpingOut,
    Ragdoll,
    GettingUp,
    SwitchingSeats,
    Riding,
    Carjacking
};

UCLASS(ClassGroup=(SDB))
class SDB_API USDBVehicleDriverComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    USDBVehicleDriverComponent();
    void Interact();
    void ReleaseDriver();
    ASDBDrivableVehicle* FindBoardableVehicle(APawn& Pawn, bool& bPassengerDoor) const;
    bool IsSeated() const { return State == ESDBVehicleDriverState::Driving || State == ESDBVehicleDriverState::Riding; }

    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Vehicle")
    bool bPassengerSide = false;
    static bool FindDoorFloor(const ASDBDrivableVehicle& Car, const UCapsuleComponent& Capsule,
                              const FVector& DoorOffset, FVector& OutLocation);
    bool BlocksOnFootActions() const { return State != ESDBVehicleDriverState::OnFoot; }

    UFUNCTION(BlueprintPure, Category="Vehicle")
    bool ShouldShowBlockedExit() const;

    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Vehicle")
    ESDBVehicleDriverState State = ESDBVehicleDriverState::OnFoot;

    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Vehicle")
    TWeakObjectPtr<ASDBDrivableVehicle> Vehicle;

protected:
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction) override;

private:
    UPROPERTY(Transient) FSDBVehicleRider Driver;
    UPROPERTY(Transient) TObjectPtr<UAnimSequence> SeatSwitch;
    UPROPERTY(Transient) TObjectPtr<UAnimSequence> JackDriver;
    UPROPERTY(Transient) TObjectPtr<UAnimSequence> JackPassenger;
    UPROPERTY(Transient) TObjectPtr<UAnimSequence> JackDriverVictim;
    UPROPERTY(Transient) TObjectPtr<UAnimSequence> JackPassengerVictim;
    UPROPERTY(Transient) TObjectPtr<UAnimSequence> CrossCabin;
    TWeakObjectPtr<ASDBTrafficCitizen> DisplacedDriver;
    FTransform JackOutside, JackInside, VictimInside, VictimOutside, CrossStart, CrossEnd;
    FVector LastSafeExit = FVector::ZeroVector;
    void UpdateCarjack(ASDBDrivableVehicle& Car);
    void FinishCarjack();
    FTransform SwitchStart, SwitchEnd;
    bool bRideWithPartner = false;
    void BeginSeatSwitch(ASDBDrivableVehicle& Car, double Now);
    double BlockedExitUntil = 0.0;
    FRotator LastCameraControlRotation = FRotator::ZeroRotator;
    double CameraYaw = 0.0;
    double CameraPitch = -12.0;
    bool bAlternateExitRequested = false;
    float ReverseHoldRemaining = 0.0f;
    float OriginalBrakeRiseRate = 0.0f;
    float OriginalThrottleFallRate = 0.0f;

    void DrivePlayer(ASDBDrivableVehicle& Car, float DeltaTime, float Throttle, float Brake,
                     float Steering, bool bHandbrake);
    void RestorePedalsAndPark();
    void TryEnter(ASDBPlayerController& Controller);
    void TryExit();
    bool FindJumpExit(const ASDBDrivableVehicle& Car, FTransform& OutTransform) const;
    bool IsRecovering() const;
    bool IsInVehicle() const { return BlocksOnFootActions() && !IsRecovering(); }
    void LeaveVehicle(APawn* Pawn, ESDBVehicleDriverState NextState);
    void FinishDriverExit();
    void RestoreDriver(const FTransform& ExitTransform, const TOptional<FVector>& LaunchVelocity = {});
    bool FindExit(const ASDBDrivableVehicle& Car, const FVector& DoorOffset, FTransform& OutTransform) const;
    bool FindAlternateExit(const ASDBDrivableVehicle& Car, FTransform& OutTransform) const;
    bool ReleaseDeadDriver(const ASDBDrivableVehicle& Car);
};

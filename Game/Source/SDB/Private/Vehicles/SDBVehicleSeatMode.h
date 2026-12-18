#pragma once

#include "MovementMode.h"
#include "SDBVehicleSeatMode.generated.h"

class UPrimitiveComponent;
class USkeletalMeshComponent;

/** Keeps the GASP capsule with the vehicle or the driver during a jump exit. */
UCLASS()
class USDBVehicleSeatMode : public UBaseMovementMode
{
    GENERATED_BODY()

public:
    static const FName ModeName;
    void SetSeat(UPrimitiveComponent& InVehicleBody, const FTransform& InSeatTransform);
    void FollowRagdoll(USkeletalMeshComponent& InMesh, const FTransform& InAnchor);
    void SetWorldAnchor(const FTransform& InAnchor);
    virtual void SimulationTick_Implementation(const FSimulationTickParams& Params, FMoverTickEndData& Output) override;

private:
    TWeakObjectPtr<UPrimitiveComponent> VehicleBody;
    TWeakObjectPtr<USkeletalMeshComponent> RagdollMesh;
    FTransform SeatTransform;
    FTransform WorldAnchor;
};

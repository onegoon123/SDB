#include "Vehicles/SDBVehicleSeatMode.h"

#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "MoverDataModelTypes.h"

const FName USDBVehicleSeatMode::ModeName(TEXT("SDBVehicleSeat"));

void USDBVehicleSeatMode::SetSeat(UPrimitiveComponent& InVehicleBody, const FTransform& InSeatTransform)
{
    VehicleBody = &InVehicleBody;
    RagdollMesh.Reset();
    SeatTransform = InSeatTransform;
}

void USDBVehicleSeatMode::FollowRagdoll(USkeletalMeshComponent& InMesh, const FTransform& InAnchor)
{
    SetWorldAnchor(InAnchor);
    RagdollMesh = &InMesh;
}

void USDBVehicleSeatMode::SetWorldAnchor(const FTransform& InAnchor)
{
    VehicleBody.Reset();
    RagdollMesh.Reset();
    WorldAnchor = InAnchor;
}

void USDBVehicleSeatMode::SimulationTick_Implementation(const FSimulationTickParams& Params, FMoverTickEndData& Output)
{
    FTransform Target = WorldAnchor;
    FVector Velocity = FVector::ZeroVector;
    FVector AngularVelocity = FVector::ZeroVector;
    if (const UPrimitiveComponent* Body = VehicleBody.Get())
    {
        Target = SeatTransform * Body->GetComponentTransform();
        WorldAnchor = Target;
        Velocity = Body->GetPhysicsLinearVelocityAtPoint(Target.GetLocation());
        AngularVelocity = Body->GetPhysicsAngularVelocityInDegrees();
    }
    else if (const USkeletalMeshComponent* Ragdoll = RagdollMesh.Get())
    {
        static const FName PelvisBone(TEXT("pelvis"));
        Target.SetLocation(Ragdoll->GetSocketLocation(PelvisBone) + FVector(0, 0, 48.0));
        Velocity = Ragdoll->GetPhysicsLinearVelocity(PelvisBone);
    }
    FMoverDefaultSyncState& State = Output.SyncState.SyncStateCollection.FindOrAddMutableDataByType<FMoverDefaultSyncState>();
    State.SetTransforms_WorldSpace(Target.GetLocation(), Target.Rotator(), Velocity, AngularVelocity);
}

#include "Vehicles/SDBVehicleQueryMeshComponent.h"

bool USDBVehicleQueryMeshComponent::ShouldCreateRenderState() const
{
    return !bHiddenInGame && Super::ShouldCreateRenderState();
}

void USDBVehicleQueryMeshComponent::OnHiddenInGameChanged()
{
    Super::OnHiddenInGameChanged();
    // MarkRenderStateDirty only queues components that already have a state.
    // Create the first one explicitly without re-registering the query body.
    if (IsRegistered() && !IsRenderStateCreated() && ShouldCreateRenderState())
        RecreateRenderState_Concurrent();
}

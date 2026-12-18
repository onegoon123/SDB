#pragma once

#include "CoreMinimal.h"
#include "Components/StaticMeshComponent.h"
#include "SDBVehicleQueryMeshComponent.generated.h"

// Runtime traffic parts have ordinary Chaos query bodies, but no rendering work
// until a previously hidden pane needs to be drawn separately.
UCLASS(Transient)
class USDBVehicleQueryMeshComponent final : public UStaticMeshComponent
{
    GENERATED_BODY()

protected:
    virtual bool ShouldCreateRenderState() const override;
    virtual void OnHiddenInGameChanged() override;
};

#pragma once

#include "Animation/AnimSingleNodeInstance.h"
#include "SDBVehicleFatalHit.generated.h"

class ASDBDrivableVehicle;

/** One reaction over the occupied seat. No root motion or generic walking fall. */
UCLASS(Transient)
class USDBVehicleFatalHit : public UAnimSingleNodeInstance
{
    GENERATED_BODY()
public:
    static constexpr float SettleSeconds = 1.25f;
    static bool Start(APawn& Pawn, ASDBDrivableVehicle& Car, const FVector& Direction);
    virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;
};

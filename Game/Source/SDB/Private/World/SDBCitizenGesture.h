#pragma once

#include "Animation/AnimSingleNodeInstance.h"
#include "SDBCitizenGesture.generated.h"

UCLASS(Transient)
class USDBCitizenGesture : public UAnimSingleNodeInstance
{
    GENERATED_BODY()
public:
    void Drive(UAnimationAsset& Clip);
    void Start(UAnimationAsset& Base, bool Calling, bool Counter, float Duration);
    virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;
};

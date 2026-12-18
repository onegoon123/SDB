#pragma once

#include "Animation/AnimSingleNodeInstance.h"
#include "SDBVehicleBoardingAnimInstance.generated.h"

UCLASS(Transient)
class USDBVehicleBoardingAnimInstance : public UAnimSingleNodeInstance
{
    GENERATED_BODY()

public:
    void Start(UAnimationAsset& Animation, TArray<FTransform>&& SourceBones, int32 PelvisBoneIndex,
               const FTransform& SourcePelvis, float BlendSeconds, float PlayRate);

protected:
    virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;
};

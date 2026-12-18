#pragma once

#include "Camera/CameraModifier.h"
#include "SDBVehicleAimCamera.generated.h"

UCLASS()
class USDBVehicleAimCamera : public UCameraModifier
{
    GENERATED_BODY()

public:
    USDBVehicleAimCamera();
    virtual bool ModifyCamera(float DeltaTime, FMinimalViewInfo& InOutPOV) override;

private:
    float AimBlend = 0.0f;
};

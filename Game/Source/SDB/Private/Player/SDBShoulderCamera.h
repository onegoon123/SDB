#pragma once

#include "Camera/CameraModifier.h"
#include "SDBShoulderCamera.generated.h"

UCLASS()
class USDBShoulderCamera : public UCameraModifier
{
    GENERATED_BODY()

public:
    USDBShoulderCamera();
    void ToggleShoulder() { bLeftShoulder = !bLeftShoulder; }
    virtual bool ModifyCamera(float DeltaTime, FMinimalViewInfo& InOutPOV) override;

private:
    bool bLeftShoulder = false;
    float LeftBlend = 0.0f;
};

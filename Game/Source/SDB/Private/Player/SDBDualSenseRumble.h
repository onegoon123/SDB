#pragma once

#include "CoreMinimal.h"

struct FForceFeedbackValues;

class FSDBDualSenseRumble
{
public:
    FSDBDualSenseRumble();
    ~FSDBDualSenseRumble();

    void Update(const FForceFeedbackValues& Values);

private:
#if PLATFORM_WINDOWS
    struct FDevice;
    TUniquePtr<FDevice> Device;
    double NextOpenTime = 0.0;
#endif
};

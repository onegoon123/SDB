#pragma once

#include "CoreMinimal.h"

// Time ranges in aim.fbx, in seconds. The return blends into the next concealed pose.
struct FSDBCoverSample
{
    explicit FSDBCoverSample(bool bLow, float Elapsed, bool bRifle = false)
    {
        // Stretch only the raised portion to fit a burst even at a 10 Hz AI tick.
        const float Hold = bRifle ? .4f : 0.f;
        const float Clock = FMath::Fmod(FMath::Max(0.f, Elapsed), 2.8f + Hold);
        const float Phase = Clock - Hold * FMath::Clamp((Clock - 1.12f) / (.7f + Hold), 0.f, 1.f);
        Start = bLow ? 14.1f : 7.65f;
        Time = Start + FMath::Min(Phase, 2.57f);
        ReturnBlend = FMath::SmoothStep(2.45f, 2.8f, Phase);
        Raise = FMath::SmoothStep(.56f, 1.08f, Phase) * (1.f - FMath::SmoothStep(1.85f, 2.28f, Phase));
        bExposed = Phase >= 1.12f && Phase <= 1.82f;
        bAtRest = Phase < .56f;
    }

    float Start, Time, ReturnBlend, Raise;
    bool bExposed, bAtRest;
};

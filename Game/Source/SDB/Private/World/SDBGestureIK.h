#pragma once

#include "CoreMinimal.h"
#include "TwoBoneIK.h"

namespace SDBGesture
{
// Component-space deltas. The hand and fingers travel with the forearm.
// Steering, weapons and planted feet have their own authored contact rotations.
struct FArmMotion
{
    FQuat Upper = FQuat::Identity;
    FQuat Lower = FQuat::Identity;
    FVector Elbow;
    FVector Wrist;

    FArmMotion(const FVector& A, const FVector& B, const FVector& C, const FVector& Goal,
        const FVector& Pole, double Weight) : Elbow(B), Wrist(C)
    {
        if (Weight <= 0. || (Goal-A).IsNearlyZero()) return;
        const FVector Humerus = B-A, Forearm = C-B;
        const double Length = Humerus.Size()+Forearm.Size();
        if (Humerus.IsNearlyZero() || Forearm.IsNearlyZero()) return;

        // Solve the final pose once. Blending the wrist in a straight line from
        // the hip to the temple folds the arm against the ribs halfway up.
        const FVector Target = A+(Goal-A).GetClampedToMaxSize(Length*.985);
        FVector EndB, EndC;
        AnimationCore::SolveTwoBoneIK(A,B,C,A+Pole*40.,Target,EndB,EndC,false,1.,1.);
        const FQuat Shoulder = FQuat::FindBetweenVectors(Humerus,EndB-A);
        const FQuat Flex = FQuat::FindBetweenVectors(Forearm,Shoulder.UnrotateVector(EndC-EndB));
        Upper = FQuat::Slerp(FQuat::Identity,Shoulder,Weight);
        Lower = Upper * FQuat::Slerp(FQuat::Identity,Flex,Weight);
        Elbow = A + Upper.RotateVector(Humerus);
        Wrist = Elbow + Lower.RotateVector(Forearm);
    }
};
}

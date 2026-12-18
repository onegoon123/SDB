#pragma once

#include "CoreMinimal.h"

class UAnimSequence;
struct FCompactPose;

namespace SDBVehiclePose
{
FVector GetBonePosition(const UAnimSequence& Sequence, FName Bone, float Time);
void BlendFromSnapshot(FCompactPose& Pose, TConstArrayView<FTransform> SourceBones,
                       int32 PelvisBoneIndex, const FTransform& SourcePelvis, float Alpha);
}

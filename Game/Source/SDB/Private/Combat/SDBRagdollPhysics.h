#pragma once

#include "Components/SkeletalMeshComponent.h"
#include "PhysicsEngine/PhysicsAsset.h"

namespace SDBRagdollPhysics
{
inline const FName Pelvis(TEXT("pelvis"));

inline bool HasBody(const USkeletalMeshComponent& Mesh)
{
    const UPhysicsAsset* Asset = Mesh.GetPhysicsAsset();
    return Asset && Asset->FindBodyIndex(Pelvis) != INDEX_NONE;
}

inline bool SimulateFromCurrentPose(USkeletalMeshComponent& Mesh)
{
    Mesh.UpdateKinematicBonesToAnim(Mesh.GetComponentSpaceTransforms(), ETeleportType::TeleportPhysics,
                                   false, EAllowKinematicDeferral::DisallowDeferral);
    Mesh.bPauseAnims = true;
    Mesh.SetAllBodiesSimulatePhysics(true);
    Mesh.SetAllBodiesPhysicsBlendWeight(1.0f, false);
    return Mesh.IsSimulatingPhysics(Pelvis);
}
}

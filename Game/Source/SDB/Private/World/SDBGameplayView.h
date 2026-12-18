#pragma once

#include "ConvexVolume.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "GameFramework/PlayerController.h"
#include "SceneView.h"

/** Conservative screen bounds for spawning and releasing actors, including camera blends. */
class FSDBGameplayView
{
public:
    explicit FSDBGameplayView(const APlayerController& Controller)
    {
        const ULocalPlayer* Player = Controller.GetLocalPlayer();
        const UGameViewportClient* Viewport = Player ? Player->ViewportClient.Get() : nullptr;
        FSceneViewProjectionData Projection;
        if (!Viewport || !Viewport->Viewport || !Player->GetProjectionData(Viewport->Viewport, Projection)) return;
        const FIntRect& Rect = Projection.GetConstrainedViewRect();
        if (Rect.Width() <= 0 || Rect.Height() <= 0) return;
        Eye = Projection.ViewOrigin;
        GetViewFrustumBounds(Frustum, Projection.ComputeViewProjectionMatrix(), true);
    }

    bool IsValid() const { return Frustum.Planes.Num() >= 4; }
    const FVector& GetOrigin() const { return Eye; }

    bool IsOutside(const FVector& Center, float BodyRadius) const
    {
        // Without a usable camera, defer changes. Leave extra room for camera
        // motion so a vehicle cannot appear with its nose just inside the frame.
        if (!IsValid()) return false;
        const float CameraMargin = static_cast<float>(FVector::Dist(Eye, Center) * .12);
        return !Frustum.IntersectSphere(Center, BodyRadius + CameraMargin);
    }

    bool CanRelease(const AActor& Actor, const FVector& Player, double MinDistance,
        double Now, double& HiddenSince, float Radius = 430.f) const
    {
        const FVector Location = Actor.GetActorLocation();
        if (FVector::DistSquared2D(Location, Player) <= FMath::Square(MinDistance) ||
            !IsOutside(Location, Radius) || Actor.WasRecentlyRendered(.6f))
        {
            HiddenSince = -1.;
            return false;
        }
        if (HiddenSince < 0.) HiddenSince = Now;
        return Now - HiddenSince >= 1.5;
    }

private:
    FVector Eye = FVector::ZeroVector;
    FConvexVolume Frustum;
};

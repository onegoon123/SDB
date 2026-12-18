#include "Vehicles/SDBVehicleImpactRecoveryComponent.h"

#include "AIController.h"
#include "World/SDBTrafficCitizen.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "Combat/SDBHealthComponent.h"
#include "Engine/World.h"
#include "Player/SDBPlayerController.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Vehicles/SDBDrivableVehicle.h"

USDBVehicleImpactRecoveryComponent::USDBVehicleImpactRecoveryComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.bStartWithTickEnabled = false;
    PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

bool USDBVehicleImpactRecoveryComponent::IsRecovering(const APawn* Victim)
{
    const auto* Impact = Victim ? Victim->FindComponentByClass<USDBVehicleImpactRecoveryComponent>() : nullptr;
    return Impact && Impact->IsInVehicleImpactRagdoll();
}

void USDBVehicleImpactRecoveryComponent::ApplyImpact(APawn& Victim, ASDBDrivableVehicle& Vehicle,
                                                     float Damage, const FVector& Velocity, const FVector& ImpactDirection)
{
    if (!Victim.CanBeDamaged() || !Victim.GetActorEnableCollision() || Victim.GetAttachParentActor()) return;
    USDBHealthComponent* Health = USDBHealthComponent::FindOrAdd(Victim);
    if (!Health->IsAlive()) return;

    USDBVehicleImpactRecoveryComponent& Impact = GetOrCreate(Victim);
    const double Now = Victim.GetWorld()->GetTimeSeconds();
    if (Impact.bRagdollActive || Now < Impact.NextImpactAt) return;
    Impact.StartRagdoll(Victim, Vehicle, Velocity, ImpactDirection, Now);
    UGameplayStatics::ApplyDamage(&Victim, Damage, Vehicle.GetController(), &Vehicle, nullptr);
}

void USDBVehicleImpactRecoveryComponent::ApplyBlast(APawn& Victim, ASDBDrivableVehicle& Vehicle, float Damage,
                                                    const FVector& Velocity)
{
    if (!Victim.CanBeDamaged()) return;
    if (Victim.GetActorEnableCollision() && !Victim.GetAttachParentActor())
    {
        USDBVehicleImpactRecoveryComponent& Impact = GetOrCreate(Victim);
        if (!Impact.bRagdollActive)
            Impact.StartRagdoll(Victim, Vehicle, Velocity, Velocity.GetSafeNormal2D(), Victim.GetWorld()->GetTimeSeconds());
        else if (!Impact.bGettingUp)
            Impact.Recovery.AddRagdollVelocity(Velocity);
    }
    UGameplayStatics::ApplyDamage(&Victim, Damage, Vehicle.GetController(), &Vehicle, nullptr);
}

USDBVehicleImpactRecoveryComponent& USDBVehicleImpactRecoveryComponent::GetOrCreate(APawn& Victim)
{
    if (auto* Existing = Victim.FindComponentByClass<USDBVehicleImpactRecoveryComponent>()) return *Existing;
    auto* Impact = NewObject<USDBVehicleImpactRecoveryComponent>(&Victim);
    Victim.AddInstanceComponent(Impact);
    Impact->RegisterComponent();
    return *Impact;
}

bool USDBVehicleImpactRecoveryComponent::ApplyStun(APawn& Victim, const FVector& Direction, double Duration)
{
    auto* PC = Cast<ASDBPlayerController>(Victim.GetController());
    if (!PC || !PC->CanUseOnFootActions() || Victim.GetAttachParentActor()) return false;
    auto& Impact = GetOrCreate(Victim);
    if (Impact.bRagdollActive) return false;
    const auto* Clips = GetDefault<ASDBDrivableVehicle>();
    const double Now = Victim.GetWorld()->GetTimeSeconds();
    // Retain momentum without launching the player like a vehicle collision.
    const FVector Velocity = Victim.GetVelocity().GetClampedToMaxSize2D(330.) + Direction.GetSafeNormal2D()*42.;
    if (!Impact.Recovery.BeginImpactRagdoll(Impact, Victim, Velocity, Direction.GetSafeNormal2D(),
                                           Clips->FaceDownGetUp, Clips->FaceUpGetUp, Now)) return false;
    Impact.ShockStarted = Now;
    Impact.LastPulse = -1;
    Impact.StunEnds = Now + Duration;
    Impact.bRagdollActive = true;
    Impact.LockedPlayer = PC;
    PC->FlushPressedKeys();
    PC->SetIgnoreMoveInput(true);
    Impact.SetComponentTickEnabled(true);
    return true;
}

void USDBVehicleImpactRecoveryComponent::KnockDown(APawn& Victim, const FVector& Direction)
{
    auto& Impact = GetOrCreate(Victim);
    const double Now = Victim.GetWorld()->GetTimeSeconds();
    if (Impact.bRagdollActive || Now < Impact.NextImpactAt || Victim.GetAttachParentActor()) return;
    Impact.StartRagdoll(Victim,*GetDefault<ASDBDrivableVehicle>(),Direction*165.,Direction,Now);
    if (Impact.bRagdollActive) Impact.ProneUntil=Now+1.85;
}

void USDBVehicleImpactRecoveryComponent::StartRagdoll(APawn& Victim, const ASDBDrivableVehicle& Vehicle, const FVector& Velocity,
                                                     const FVector& ImpactDirection, double Now)
{
    NextImpactAt = Now + 0.65;
    bRagdollActive = Recovery.BeginImpactRagdoll(*this, Victim, Velocity, ImpactDirection,
                                                Vehicle.FaceDownGetUp, Vehicle.FaceUpGetUp, Now);
    if (!bRagdollActive) return;

    if (APlayerController* Player = Cast<APlayerController>(Victim.GetController()))
    {
        LockedPlayer = Player;
        Player->SetIgnoreMoveInput(true);
    }
    if (AAIController* AI = Cast<AAIController>(Victim.GetController())) AI->StopMovement();
    SetComponentTickEnabled(true);
}

void USDBVehicleImpactRecoveryComponent::SettlePedestrian(USkeletalMeshComponent& Mesh, bool bRestore)
{
    // The street skeletons can inject energy through joint contacts on the pavement.
    // Dampen each body after landing, without changing the flight or the next impact.
    if (bRestore)
    {
        for (const auto& Saved : OriginalDamping)
            if (auto* Body = Mesh.GetBodyInstance(Saved.Key, false))
            {
                Body->LinearDamping = Saved.Value.X;
                Body->AngularDamping = Saved.Value.Y;
                Body->UpdateDampingProperties();
            }
        OriginalDamping.Reset();
        return;
    }
    if (!OriginalDamping.IsEmpty() || !Mesh.GetPhysicsAsset()) return;
    const FVector Pelvis = Mesh.GetSocketLocation(TEXT("pelvis"));
    FHitResult Floor;
    if (!GetWorld()->LineTraceSingleByObjectType(Floor, Pelvis, Pelvis-FVector(0,0,36),
            FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionQueryParams(SCENE_QUERY_STAT(PedestrianLanding),false,GetOwner()))
        || Floor.ImpactNormal.Z < .75) return;
    for (const USkeletalBodySetup* Setup : Mesh.GetPhysicsAsset()->SkeletalBodySetups)
    {
        auto* Body = Setup ? Mesh.GetBodyInstance(Setup->BoneName,false) : nullptr;
        if (!Body || !Body->IsInstanceSimulatingPhysics()) continue;
        OriginalDamping.Add(Setup->BoneName, FVector2f(Body->LinearDamping,Body->AngularDamping));
        Body->LinearDamping = FMath::Max(Body->LinearDamping, 12.f);
        Body->AngularDamping = FMath::Max(Body->AngularDamping, 12.f);
        Body->UpdateDampingProperties();
    }
}

void USDBVehicleImpactRecoveryComponent::TickComponent(float DeltaTime, ELevelTick TickType,
                                                       FActorComponentTickFunction* TickFunction)
{
    Super::TickComponent(DeltaTime, TickType, TickFunction);
    const auto* Health = GetOwner()->FindComponentByClass<USDBHealthComponent>();
    const double Now = GetWorld()->GetTimeSeconds();
    const bool Street = GetOwner()->IsA<ASDBTrafficCitizen>();
    if (Street && !bGettingUp && Recovery.IsValid())
        SettlePedestrian(*Recovery.GetBodyMesh(),false);
    if (!Recovery.IsValid())
    {
        if (Recovery.Pawn.IsValid()) Recovery.Restore(Recovery.EntryTransform);
    }
    else if (Health && !Health->IsAlive())
    {
        if (!bGettingUp)
        {
            if (!Street || !OriginalDamping.IsEmpty() || Now > NextImpactAt + 5.)
                SetComponentTickEnabled(false);
            return;
        }
        Recovery.Restore(Recovery.GetRecoveryTransform());
    }
    else if (!bGettingUp)
    {
        if (StunEnds > 0.)
        {
            const auto* PC = Cast<ASDBPlayerController>(Recovery.Pawn->GetController());
            // Opposing impulses twitch the limbs without propelling the pelvis.
            const int32 Pulse = FMath::FloorToInt((Now - ShockStarted) / .074);
            if (Pulse > LastPulse && Pulse < 5 && Now < StunEnds)
            {
                LastPulse = Pulse;
                const FVector Kick = FVector::UpVector * ((Pulse % 2 ? -1. : 1.) * (48. - Pulse * 6.));
                Recovery.GetBodyMesh()->AddImpulse(Kick, TEXT("lowerarm_l"), true);
                Recovery.GetBodyMesh()->AddImpulse(-Kick, TEXT("lowerarm_r"), true);
                Recovery.GetBodyMesh()->AddImpulse(-Kick*.65, TEXT("calf_l"), true);
                Recovery.GetBodyMesh()->AddImpulse(Kick*.65, TEXT("calf_r"), true);
            }
            if (PC && PC->IsArrested())
            {
                // Draw the wrists together gently, leaving collisions and limits to Chaos.
                auto* Body = Recovery.GetBodyMesh();
                const FVector Delta = Body->GetSocketLocation(TEXT("hand_r")) - Body->GetSocketLocation(TEXT("hand_l"));
                if (Delta.SizeSquared() > FMath::Square(15.))
                {
                    const FVector Relative = Body->GetPhysicsLinearVelocity(TEXT("lowerarm_r")) -
                        Body->GetPhysicsLinearVelocity(TEXT("lowerarm_l"));
                    const FVector Pull = (Delta.GetSafeNormal()*(Delta.Size()-15.)*72. - Relative*10.).GetClampedToMaxSize(1900.);
                    Body->AddForce(Pull, TEXT("lowerarm_l"), true);
                    Body->AddForce(-Pull, TEXT("lowerarm_r"), true);
                }
                return;
            }
            if (Now < StunEnds || (PC && PC->IsDefeated())) return;
        }
        if (Now < ProneUntil) return;
        bGettingUp = Recovery.TryBeginGetUp(Now);
        if (bGettingUp && Street) SettlePedestrian(*Recovery.GetBodyMesh(),true);
        if (StunEnds <= 0. || bGettingUp || Now < StunEnds + 5.) return;
        // A wedged body may never find a valid montage landing. Recover at the last standing pose.
        Recovery.Restore(Recovery.EntryTransform);
    }
    else
    {
        if (!Recovery.TickGetUp(Now)) return;
        const FTransform GetUpTransform = Recovery.GetRecoveryTransform();
        Recovery.Restore(GetUpTransform);
    }

    StunEnds = 0.;
    bRagdollActive = false;
    bGettingUp = false;
    NextImpactAt = Now + 0.45;
    UnlockMovement();
    SetComponentTickEnabled(false);
}

void USDBVehicleImpactRecoveryComponent::UnlockMovement()
{
    if (APlayerController* Player = LockedPlayer.Get()) Player->SetIgnoreMoveInput(false);
    LockedPlayer.Reset();
}

void USDBVehicleImpactRecoveryComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    UnlockMovement();
    Super::EndPlay(Reason);
}

#include "AI/SDBCityAI.h"
#include "World/SDBStreetEvents.h"

#include "AI/SDBEnemyComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Missions/SDBMissionComponent.h"
#include "Player/SDBPlayerController.h"
#include "Weapons/SDBWeaponComponent.h"

ASDBHideout::ASDBHideout()
{
    SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("Yard")));
}

USDBHideoutProgress& ASDBHideout::Progress() const
{
    return *GetGameInstance()->GetSubsystem<USDBHideoutProgress>();
}

bool ASDBHideout::IsLooted() const
{
    return Progress().Cooldowns.Contains(SiteId);
}

double ASDBHideout::RemainingSeconds() const
{
    return Progress().Cooldowns.FindRef(SiteId);
}

FVector ASDBHideout::LootPosition() const
{
    return GetActorTransform().TransformPosition(Stash);
}

bool ASDBHideout::IsFreeRoam(const ASDBPlayerController& PC)
{
    return !PC.IsDefeated() && (!PC.Mission || !PC.Mission->HasPresentation() ||
        PC.Mission->IsAvailable() || PC.Mission->HasWon());
}

bool ASDBHideout::CanLoot(const ASDBPlayerController& PC) const
{
    if (!IsCleared() || !IsFreeRoam(PC) || !PC.GetPawn() || !PC.CanUseOnFootActions()) return false;
    const FVector Location = PC.GetPawn()->GetActorLocation();
    return Inside(Location) &&
        FVector::DistSquared(Location,LootPosition()) <= FMath::Square(185.);
}

bool ASDBHideout::TryLoot(ASDBPlayerController& PC)
{
    if (!CanLoot(PC)) return false;
    auto& State = Progress();
    State.Cash += CashReward;
    State.Cooldowns.Add(SiteId, FMath::Max(1.f, RespawnSeconds));
    return true;
}

void ASDBHideout::GuardHit(AActor*, float Damage, const UDamageType*, AController* InstigatorController, AActor*)
{
    if (Damage <= 0.f || !InstigatorController || !InstigatorController->IsPlayerController()) return;
    if (const APawn* Player = InstigatorController->GetPawn())
    {
        if (!Engaged()) GetWorld()->GetSubsystem<USDBCrimeSubsystem>()->Cancel();
        Case.See(Player->GetActorLocation(), Player->GetAttachParentActor() != nullptr, GetWorld()->GetTimeSeconds());
    }
}

bool ASDBHideout::Inside(const FVector& Location) const
{
    const FVector P = GetActorTransform().InverseTransformPosition(Location).GetAbs();
    return P.X < HalfWidth && P.Y < HalfDepth && P.Z < 1000.;
}

void ASDBHideout::Disturb(const FVector& Position)
{
    if (Inside(Position)) DisturbedUntil = GetWorld()->GetTimeSeconds() + 2.;
}

void ASDBHideout::Unload()
{
    for (auto& Member : Guards)
        if (Member.IsValid()) Member->GetOwner()->Destroy();
    Guards.Reset();
    Case = FSDBPursuit();
    DisturbedUntil = 0.;
}

void ASDBHideout::EndPlay(const EEndPlayReason::Type Reason)
{
    Unload();
    Super::EndPlay(Reason);
}

void ASDBHideout::Step(ASDBPlayerController& PC, double Time, float Dt)
{
    APawn& Player = *PC.GetPawn();
    const FVector P = Player.GetActorLocation();
    const double Distance = FVector::Dist2D(P, GetActorLocation());
    if (!Guards.IsEmpty() && (Distance > 18000. || !IsFreeRoam(PC))) Unload();

    auto& Cooldowns = Progress().Cooldowns;
    if (double* Remaining = Cooldowns.Find(SiteId))
    {
        *Remaining = FMath::Max(0., *Remaining - Dt);
        if (*Remaining > 0. || Distance < 7500.) return;
        Unload();
        Defeated.Reset();
        Cooldowns.Remove(SiteId);
    }
    if (!IsFreeRoam(PC) || IsCleared() || (Guards.IsEmpty() && Distance > 13000.)) return;

    // Only a confirmed defeat counts. Retry missing slots without duplicating
    // their neighbours, and keep progress when a distant yard streams out.
    Guards.SetNum(Posts.Num());
    const FTransform Frame = GetActorTransform();
    const bool Local = Inside(P);
    const bool InPursuitRange = Distance < 15000.;
    bool Seen = false;
    int32 Budget = 2;
    for (int32 I = 0; I < Guards.Num(); ++I)
    {
        if (Defeated.Contains(I)) continue;
        auto& Member = Guards[I];
        if (!Member.IsValid() && Budget > 0)
        {
            --Budget;
            const FVector Home = Frame.TransformPosition(Posts[I]);
            const FVector Look = Frame.TransformPosition(Entrance) - Home;
            Member = USDBEnemyComponent::SpawnHideoutGuard(Player, FTransform(Look.Rotation(), Home),
                *PC.Weapons, bHasFirearms, bHasRifles && I % 4 == 0);
            if (Member.IsValid())
                Member->GetOwner()->OnTakeAnyDamage.AddUniqueDynamic(this, &ThisClass::GuardHit);
        }
        if (!Member.IsValid()) continue;
        if (Member->GetEnemyState() == ESDBEnemyState::Defeated)
        {
            if (Member->GetOwner()->ActorHasTag(TEXT("SDB.PlayerKill")))
                if (auto* Events=USDBStreetEvents::Find(PC)) Events->Bounty(SiteId,I,PC);
            Defeated.Add(I);
            continue;
        }
        if (I==0 && Distance<5500.)
            if (auto* Events=USDBStreetEvents::Find(PC)) Events->MarkBounty(SiteId,Member->GetOwner());
        if (!Seen && (Local || Case.InProgress()) && InPursuitRange) Seen = Member->CanSee(Player);
    }
    if (IsCleared() || !InPursuitRange || Case.Advance(Time, 30.)) Case = FSDBPursuit();
    if (IsCleared()) return;
    if (Seen || (Time < DisturbedUntil && InPursuitRange))
    {
        if (!Case.InProgress()) GetWorld()->GetSubsystem<USDBCrimeSubsystem>()->Cancel();
        Case.See(P, Player.GetAttachParentActor() != nullptr, Time);
    }
    for (int32 I = 0; I < Guards.Num(); ++I)
    {
        auto* Member = Guards[I].Get();
        if (!Member || Defeated.Contains(I)) continue;
        if (Engaged())
        {
            const bool AtLead = FVector::DistSquared2D(Member->GetOwner()->GetActorLocation(), Case.Lead) < FMath::Square(1200.);
            Member->PursueHideout(AtLead ? Case.SearchPoint(Time, I, false, Guards.Num()) : Case.Lead);
        }
        else Member->CommandWalk(Frame.TransformPosition(Posts[I]));
    }
}

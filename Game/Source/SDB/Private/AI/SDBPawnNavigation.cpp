#include "SDBPawnNavigation.h"

#include "AIController.h"
#include "Components/PrimitiveComponent.h"
#include "DefaultMovementSet/NavMoverComponent.h"
#include "GameFramework/Pawn.h"
#include "NavigationData.h"
#include "NavigationSystem.h"

void SDBPawnNavigation::ConfigureMover(APawn& Pawn)
{
    Pawn.SetCanAffectNavigationGeneration(false, true);
    TInlineComponentArray<UPrimitiveComponent*> Primitives(&Pawn);
    for (UPrimitiveComponent* Primitive : Primitives)
        Primitive->SetCanEverAffectNavigation(false);
    // GASP's AI input consumes the NavMover's requested velocity.
    if (UNavMoverComponent* NavMover = Pawn.FindComponentByClass<UNavMoverComponent>())
        NavMover->GetNavMovementProperties()->bUseAccelerationForPaths = false;
}

bool SDBPawnNavigation::RequestMove(AAIController& Controller, const FVector& Goal, float AcceptanceRadius)
{
    const APawn* Pawn = Controller.GetPawn();
    const UNavMoverComponent* NavMover = Pawn ? Pawn->FindComponentByClass<UNavMoverComponent>() : nullptr;
    UNavigationSystemV1* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(Controller.GetWorld());
    const ANavigationData* NavData = Nav ? Nav->GetDefaultNavDataInstance(FNavigationSystem::DontCreate) : nullptr;
    if (!NavMover || !NavData) return false;

    const FVector QueryExtent(150.0, 150.0, 300.0);
    FNavLocation StartOnMesh;
    FNavLocation GoalOnMesh;
    if (!Nav->ProjectPointToNavigation(NavMover->GetFeetLocation(), StartOnMesh, QueryExtent, NavData) ||
        !Nav->ProjectPointToNavigation(Goal, GoalOnMesh, QueryExtent, NavData))
        return false;

    FPathFindingQuery Query(&Controller, *NavData, StartOnMesh.Location, GoalOnMesh.Location);
    Query.SetAllowPartialPaths(false);
    const FPathFindingResult Path = Nav->FindPathSync(Query);
    if (!Path.IsSuccessful() || !Path.Path.IsValid()) return false;

    FAIMoveRequest Request(GoalOnMesh.Location);
    Request.SetAcceptanceRadius(AcceptanceRadius);
    Request.SetReachTestIncludesAgentRadius(false);
    Request.SetAllowPartialPath(false);
    return Controller.RequestMove(Request, Path.Path).IsValid();
}

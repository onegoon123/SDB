#pragma once

#include "CoreMinimal.h"

class AAIController;
class APawn;

namespace SDBPawnNavigation
{
void ConfigureMover(APawn& Pawn);
bool RequestMove(AAIController& Controller, const FVector& Goal, float AcceptanceRadius);
}

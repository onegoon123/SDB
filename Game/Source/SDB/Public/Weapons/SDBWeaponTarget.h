#pragma once
#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SDBWeaponTarget.generated.h"

class UStaticMeshComponent;

/** Reusable damage target for the project's small weapons validation range. */
UCLASS()
class SDB_API ASDBWeaponTarget : public AActor
{
    GENERATED_BODY()
public:
    ASDBWeaponTarget();
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly) TObjectPtr<UStaticMeshComponent> Mesh;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly) float Health = 100.f;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly) float TotalDamage = 0.f;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly) int32 DamageEvents = 0;
    virtual float TakeDamage(float Amount, const FDamageEvent& Event, AController* InstigatorController, AActor* Causer) override;
};

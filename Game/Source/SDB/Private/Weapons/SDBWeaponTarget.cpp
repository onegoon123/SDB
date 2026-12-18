#include "Weapons/SDBWeaponTarget.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "UObject/ConstructorHelpers.h"

ASDBWeaponTarget::ASDBWeaponTarget()
{
    Mesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("TargetMesh"));
    SetRootComponent(Mesh);
    static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
    Mesh->SetStaticMesh(Cube.Object);
    Mesh->SetCollisionProfileName(TEXT("BlockAll"));
    Mesh->SetRelativeScale3D(FVector(.25f, 1.2f, 2.4f));
    SetCanBeDamaged(true);
}

float ASDBWeaponTarget::TakeDamage(float Amount, const FDamageEvent& Event, AController* InstigatorController, AActor* Causer)
{
    const float Applied = FMath::Max(0.f, Super::TakeDamage(Amount, Event, InstigatorController, Causer));
    Health = FMath::Max(0.f, Health - Applied);
    TotalDamage += Applied;
    if (Applied > 0.f) ++DamageEvents;
    return Applied;
}

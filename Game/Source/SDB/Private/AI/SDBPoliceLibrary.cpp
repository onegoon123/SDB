#include "AI/SDBPoliceLibrary.h"

#include "AI/SDBWantedComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Player/SDBPlayerController.h"

namespace
{
USDBWantedComponent* FindLocalWanted(const UObject* Context)
{
    if (!IsValid(Context) || !Context->GetWorld()) return nullptr;
    const auto* PC = Cast<ASDBPlayerController>(UGameplayStatics::GetPlayerController(Context, 0));
    return PC ? PC->Wanted.Get() : nullptr;
}
}

void USDBPoliceLibrary::SetPoliceEnabled(AActor* Source, bool bEnabled)
{
    if (auto* Wanted = FindLocalWanted(Source))
        Wanted->SetPoliceEnabled(*Source, bEnabled);
    else
        UE_LOG(LogTemp, Warning, TEXT("SetPoliceEnabled needs a mission actor and local SDB player controller."));
}

bool USDBPoliceLibrary::IsPoliceEnabled(const UObject* WorldContextObject)
{
    const auto* Wanted = FindLocalWanted(WorldContextObject);
    return Wanted && Wanted->IsPoliceEnabled();
}

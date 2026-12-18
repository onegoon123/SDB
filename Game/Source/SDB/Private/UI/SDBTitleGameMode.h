#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "SDBTitleGameMode.generated.h"

class SWidget;

namespace SDBFrontEnd
{
    TSharedRef<SWidget> MakeLoadingScreen();
}

/** Runs only in the empty entry world. Gameplay maps keep their own game modes. */
UCLASS()
class ASDBTitleGameMode final : public AGameModeBase
{
    GENERATED_BODY()

public:
    ASDBTitleGameMode();
    void StartBenchmark();
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    void SelectAction(int32 Index);
    void CloseSettings();
    void TravelToHanbit();

    TSharedPtr<SWidget> Screen;
    TSharedPtr<SWidget> SettingsMenu;
    FTimerHandle TravelTimer;
};

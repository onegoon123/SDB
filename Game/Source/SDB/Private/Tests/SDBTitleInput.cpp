#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Framework/Application/SlateApplication.h"
#include "HAL/IConsoleManager.h"
#include "UI/SDBTitleGameMode.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "InputKeyEventArgs.h"

// PlayerController::InputKey bypasses Slate, so exercise focus and menu routing directly.
static FAutoConsoleCommandWithWorldAndArgs TestTitleInput(
    TEXT("sdb.TestTitleKey"), TEXT("Send one key to a front-end menu in an unattended test."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
    {
        if (!FApp::IsUnattended() || !World ||
            Args.Num() != 1 || !FSlateApplication::IsInitialized()) return;

        auto& Slate = FSlateApplication::Get();
        const auto Focus = Slate.GetKeyboardFocusedWidget();
        UE_LOG(LogTemp, Display, TEXT("SDB title test: %s focus=%s"), *Args[0],
            Focus ? *Focus->GetTypeAsString() : TEXT("none"));
        if (Args[0] == TEXT("F10") && World->GetFirstPlayerController() && !World->IsPaused())
        {
            World->GetFirstPlayerController()->InputKey(FInputKeyEventArgs::CreateSimulated(EKeys::F10, IE_Pressed, 1.f));
            return;
        }
        if (!Focus || (!Focus->GetTypeAsString().EndsWith(TEXT("SSDBFrontEnd")) &&
            !Focus->GetTypeAsString().EndsWith(TEXT("SSDBSettingsMenu")) &&
            !Focus->GetTypeAsString().EndsWith(TEXT("SSDBPause")) &&
            !Focus->GetTypeAsString().EndsWith(TEXT("SSDBBenchmarkOverlay")))) return;
        const FKeyEvent Event(FKey(FName(*Args[0])), FModifierKeysState(), 0, false, 0, 0);
        Slate.ProcessKeyDownEvent(Event);
        Slate.ProcessKeyUpEvent(Event);
    }));
#endif

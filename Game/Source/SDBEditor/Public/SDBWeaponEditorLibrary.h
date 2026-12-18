#pragma once

#include "Kismet/BlueprintFunctionLibrary.h"
#include "Misc/CoreMiscDefines.h"
#include "SDBWeaponEditorLibrary.generated.h"

class UAnimBlueprint;
class USkeleton;
class APlayerController;
class UAnimSequence;
class AStaticMeshActor;
class UCameraShakeBase;

/** Editor-only construction of the minimal post-process input adapter. */
UCLASS()
class SDBEDITOR_API USDBWeaponEditorLibrary : public UBlueprintFunctionLibrary
{
    GENERATED_BODY()
public:
    UFUNCTION(BlueprintCallable, Category="SDB|Editor")
    static UAnimBlueprint* CreateWeaponOverlayBlueprint(const FString& PackagePath, USkeleton* Skeleton);
    /** Feed the normal player input path from repeatable PIE smoke tests. */
    UFUNCTION(BlueprintCallable, Category="SDB|Editor")
    static void SendTestKey(APlayerController* Controller, FName KeyName, bool bPressed);

    UFUNCTION(BlueprintCallable, Category="SDB|Editor Tests")
    static void SendTestKeyToDevice(APlayerController* Controller, FInputDeviceId Device, FName KeyName, bool bPressed);

    UFUNCTION(BlueprintCallable, Category="SDB|Editor Tests")
    static void SendTestAxis(APlayerController* Controller, FName KeyName, FVector2D Value);

    UFUNCTION(BlueprintPure, Category="SDB|Editor Tests")
    static FVector2D GetTestRumble(const APlayerController* Controller);
    /** Read the running camera shake scale and force feedback motor amplitude in PIE. */
    UFUNCTION(BlueprintCallable, Category="SDB|Editor")
    static FVector2D ReadTestPlayerFeedback(APlayerController* Controller, TSubclassOf<UCameraShakeBase> ShakeClass);
    UFUNCTION(BlueprintCallable, Category="SDB|Editor")
    static void RemoveWeaponMotionEditorModifiers(UAnimSequence* Sequence);
    UFUNCTION(BlueprintCallable, Category="SDB|Editor")
    static UAnimSequence* LoadWeaponMotionSource(const FString& AssetPath);
    /** Commandlet-only cleanup, including imported assets whose native class is unavailable. */
    UFUNCTION(BlueprintCallable, Category="SDB|Editor")
    static bool DeleteUnusedContentPackage(const FString& PackagePath, const TArray<FString>& DeletionSet);
    /** Capture the actual PIE character from the front without changing player view. */
    UFUNCTION(BlueprintCallable, Category="SDB|Editor")
    static bool CaptureWeaponTestPose(APlayerController* Controller, const FString& FilePath);
    /** Transient PIE-only geometry for testing camera-ray depth transitions. */
    UFUNCTION(BlueprintCallable, Category="SDB|Editor")
    static AStaticMeshActor* SpawnWeaponTestObstacle(APlayerController* Controller, FVector Location);
};

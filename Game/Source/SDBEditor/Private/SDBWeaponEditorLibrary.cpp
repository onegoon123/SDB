#include "SDBWeaponEditorLibrary.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "ObjectTools.h"
#include "Misc/PackageName.h"

bool USDBWeaponEditorLibrary::DeleteUnusedContentPackage(const FString& PackagePath, const TArray<FString>& DeletionSet)
{
    if (!IsRunningCommandlet() || FPlatformMisc::GetEnvironmentVariable(TEXT("SDB_APPLY_CONTENT_CLEANUP")) != TEXT("1") ||
        !PackagePath.StartsWith(TEXT("/Game/")) || !DeletionSet.Contains(PackagePath)) return false;
    IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
    TArray<FName> Referencers;
    Registry.GetReferencers(FName(*PackagePath), Referencers, UE::AssetRegistry::EDependencyCategory::Package);
    for (const FName Referencer : Referencers)
        if (Referencer != FName(*PackagePath) && !DeletionSet.Contains(Referencer.ToString())) return false;
    // Do not load broken imported classes/RigVM graphs just to delete them.
    // This is the editor's own package cleanup path, also used by DeleteAssets
    // for packages whose exported asset class no longer exists. The complete
    // backed-up deletion set and incoming package references are checked first.
    UPackage* Package = FindPackage(nullptr, *PackagePath);
    if (!Package) Package = CreatePackage(*PackagePath);
    const TArray<UPackage*> Packages{Package};
    ObjectTools::CleanupAfterSuccessfulDelete(Packages, false);
    return !FPackageName::DoesPackageExist(PackagePath);
}
#include "Weapons/SDBWeaponOverlayAnimInstance.h"
#include "Animation/AnimBlueprint.h"
#include "Animation/AnimBlueprintGeneratedClass.h"
#include "Animation/Skeleton.h"
#include "AnimGraphNode_Root.h"
#include "AnimGraphNode_LinkedInputPose.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphSchema.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/PackageName.h"
#include "Modules/ModuleManager.h"
#include "GameFramework/PlayerController.h"
#include "Camera/CameraModifier_CameraShake.h"
#include "Camera/CameraShakeBase.h"
#include "Camera/PlayerCameraManager.h"
#include "InputKeyEventArgs.h"
#include "InputCoreTypes.h"
#include "Animation/AnimSequence.h"
#include "AnimationModifiersAssetUserData.h"
#include "Weapons/SDBWeaponActor.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Engine/SceneCapture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "GameFramework/Pawn.h"
#include "Engine/World.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "Engine/PointLight.h"
#include "Components/PointLightComponent.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/StaticMesh.h"
#include "Components/StaticMeshComponent.h"

FVector2D USDBWeaponEditorLibrary::ReadTestPlayerFeedback(APlayerController* Controller, TSubclassOf<UCameraShakeBase> ShakeClass)
{
    if (!Controller) return FVector2D::ZeroVector;

    float ShakeScale = 0.0f;
    if (APlayerCameraManager* Camera = Controller->PlayerCameraManager)
    {
        if (const auto* Modifier = Cast<UCameraModifier_CameraShake>(
                Camera->FindCameraModifierByClass(UCameraModifier_CameraShake::StaticClass())))
        {
            TArray<FActiveCameraShakeInfo> Shakes;
            Modifier->GetActiveCameraShakes(Shakes);
            for (const FActiveCameraShakeInfo& Shake : Shakes)
                if (Shake.ShakeInstance && ShakeClass && Shake.ShakeInstance->IsA(ShakeClass))
                    ShakeScale = FMath::Max(ShakeScale, Shake.ShakeInstance->ShakeScale);
        }
    }
    const auto& Feedback = Controller->ForceFeedbackValues;
    const float Rumble = FMath::Max(FMath::Max(Feedback.LeftLarge, Feedback.LeftSmall),
                                    FMath::Max(Feedback.RightLarge, Feedback.RightSmall));
    return FVector2D(ShakeScale, Rumble);
}
AStaticMeshActor* USDBWeaponEditorLibrary::SpawnWeaponTestObstacle(APlayerController* Controller, FVector Location)
{
    UWorld* World = Controller ? Controller->GetWorld() : nullptr;
    if (!World || World->WorldType != EWorldType::PIE) return nullptr;
    FActorSpawnParameters Spawn;
    Spawn.ObjectFlags |= RF_Transient;
    Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    AStaticMeshActor* Actor = World->SpawnActor<AStaticMeshActor>(Location, FRotator::ZeroRotator, Spawn);
    if (!Actor) return nullptr;
    UStaticMeshComponent* Mesh = Actor->GetStaticMeshComponent();
    Mesh->SetMobility(EComponentMobility::Movable);
    Mesh->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
    Mesh->SetCollisionResponseToAllChannels(ECR_Ignore);
    Mesh->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
    Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Actor->SetActorScale3D(FVector(.2f));
    return Actor;
}

bool USDBWeaponEditorLibrary::CaptureWeaponTestPose(APlayerController* Controller, const FString& FilePath)
{
    APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
    if (!Pawn || !Pawn->GetWorld()->IsGameWorld()) return false;
    USkeletalMeshComponent* Mesh = nullptr;
    for (USkeletalMeshComponent* Component : TInlineComponentArray<USkeletalMeshComponent*>(Pawn))
        if (Component->GetName().StartsWith(TEXT("SkeletalMesh"))) { Mesh = Component; break; }
    if (!Mesh) return false;
    const FVector Center = Mesh->GetSocketLocation(TEXT("spine_03")) + FVector(0, 0, 10);
    const FVector Location = Center + Pawn->GetActorForwardVector() * 200.f + Pawn->GetActorRightVector() * 100.f + FVector(0, 0, 25);
    ASceneCapture2D* Camera = Pawn->GetWorld()->SpawnActor<ASceneCapture2D>(Location, (Center - Location).Rotation());
    if (!Camera) return false;
    USceneCaptureComponent2D* Capture = Camera->GetCaptureComponent2D();
    Capture->bCaptureEveryFrame = false;
    Capture->bCaptureOnMovement = false;
    Capture->FOVAngle = 50.f;
    Capture->CaptureSource = SCS_FinalColorLDR;
    Capture->TextureTarget = UKismetRenderingLibrary::CreateRenderTarget2D(Pawn, 768, 768, RTF_RGBA8);
    APointLight* Fill = Pawn->GetWorld()->SpawnActor<APointLight>(Location, FRotator::ZeroRotator);
    if (Fill)
    {
        Fill->PointLightComponent->SetIntensity(80000.f);
        Fill->PointLightComponent->SetAttenuationRadius(1000.f);
        Fill->PointLightComponent->SetCastShadows(false);
    }
    Capture->CaptureScene();
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(FilePath), true);
    UKismetRenderingLibrary::ExportRenderTarget(Pawn, Capture->TextureTarget, FPaths::GetPath(FilePath), FPaths::GetCleanFilename(FilePath));
    Camera->Destroy();
    if (Fill) Fill->Destroy();
    return IFileManager::Get().FileExists(*FilePath);
}

IMPLEMENT_MODULE(FDefaultModuleImpl, SDBEditor)

UAnimSequence* USDBWeaponEditorLibrary::LoadWeaponMotionSource(const FString& AssetPath)
{
    // Imported Lyra editor modifiers depend on LyraGame. They are unused by
    // runtime weapon playback and are removed from the project-owned export.
    return Cast<UAnimSequence>(StaticLoadObject(UAnimSequence::StaticClass(), nullptr, *AssetPath, nullptr, LOAD_DisableCompileOnLoad));
}

void USDBWeaponEditorLibrary::RemoveWeaponMotionEditorModifiers(UAnimSequence* Sequence)
{
    if (Sequence)
    {
        Sequence->RemoveUserDataOfClass(UAnimationModifiersAssetUserData::StaticClass());
        Sequence->MarkPackageDirty();
    }
}

void USDBWeaponEditorLibrary::SendTestKey(APlayerController* Controller, FName KeyName, bool bPressed)
{
    SendTestKeyToDevice(Controller, INPUTDEVICEID_NONE, KeyName, bPressed);
}

void USDBWeaponEditorLibrary::SendTestKeyToDevice(APlayerController* Controller, FInputDeviceId Device, FName KeyName, bool bPressed)
{
    if (Controller)
        Controller->InputKey(FInputKeyEventArgs::CreateSimulated(FKey(KeyName), bPressed ? IE_Pressed : IE_Released,
            bPressed ? 1.f : 0.f, -1, Device));
}

void USDBWeaponEditorLibrary::SendTestAxis(APlayerController* Controller, FName KeyName, FVector2D Value)
{
    if (!Controller) return;
    FInputKeyEventArgs Args = FInputKeyEventArgs::CreateSimulated(FKey(KeyName), IE_Axis, Value.X, 1);
    Args.AmountDepressed2D = Value;
    Controller->InputKey(Args);
}

FVector2D USDBWeaponEditorLibrary::GetTestRumble(const APlayerController* Controller)
{
    if (!Controller) return FVector2D::ZeroVector;
    return FVector2D(Controller->ForceFeedbackValues.LeftLarge, Controller->ForceFeedbackValues.RightSmall);
}

UAnimBlueprint* USDBWeaponEditorLibrary::CreateWeaponOverlayBlueprint(const FString& PackagePath, USkeleton* Skeleton)
{
    if (!Skeleton || !FPackageName::IsValidLongPackageName(PackagePath)) return nullptr;
    if (UAnimBlueprint* Existing = LoadObject<UAnimBlueprint>(nullptr, *(PackagePath + TEXT(".") + FPackageName::GetLongPackageAssetName(PackagePath)))) return Existing;
    UAnimBlueprint* Blueprint = Cast<UAnimBlueprint>(FKismetEditorUtilities::CreateBlueprint(
        USDBWeaponOverlayAnimInstance::StaticClass(), CreatePackage(*PackagePath),
        *FPackageName::GetLongPackageAssetName(PackagePath), BPTYPE_Normal,
        UAnimBlueprint::StaticClass(), UAnimBlueprintGeneratedClass::StaticClass()));
    if (!Blueprint) return nullptr;
    Blueprint->TargetSkeleton = Skeleton;
    for (UEdGraph* Graph : Blueprint->FunctionGraphs)
    {
        if (Graph->GetFName() != TEXT("AnimGraph")) continue;
        UAnimGraphNode_Root* Root = nullptr;
        for (UEdGraphNode* Node : Graph->Nodes) if (auto* Candidate = Cast<UAnimGraphNode_Root>(Node)) Root = Candidate;
        if (!Root) return nullptr;
        FGraphNodeCreator<UAnimGraphNode_LinkedInputPose> Creator(*Graph);
        UAnimGraphNode_LinkedInputPose* Input = Creator.CreateNode();
        Input->Node.Name = FAnimNode_LinkedInputPose::DefaultInputPoseName;
        Input->NodePosX = -300;
        Creator.Finalize();
        UEdGraphPin* OutputPin = nullptr;
        UEdGraphPin* InputPin = nullptr;
        for (UEdGraphPin* Pin : Input->Pins) if (Pin->Direction == EGPD_Output) OutputPin = Pin;
        for (UEdGraphPin* Pin : Root->Pins) if (Pin->Direction == EGPD_Input) { InputPin = Pin; break; }
        if (!OutputPin || !InputPin || !Graph->GetSchema()->TryCreateConnection(OutputPin, InputPin)) return nullptr;
    }
    FKismetEditorUtilities::CompileBlueprint(Blueprint);
    return Blueprint->Status == BS_Error ? nullptr : Blueprint;
}

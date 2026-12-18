#include "AI/SDBNPCComponent.h"

#if WITH_EDITOR
#include "Animation/AnimSequence.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "MetaHumanInstance.h"
#include "World/SDBCitizenGesture.h"

// The preview never changes the saved roster, the random draw order or the player.
static FAutoConsoleCommandWithWorldAndArgs PreviewNPCBodies(TEXT("sdb.Test.NPCBodies"),
    TEXT("Create an eight-body lineup or change its pose in integration PIE."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&USDBNPCComponent::PreviewBodies));

void USDBNPCComponent::PreviewBodies(const TArray<FString>& Args, UWorld* World)
{
    if (!World || World->WorldType != EWorldType::PIE || Args.Num() != 1 ||
        UWorld::RemovePIEPrefix(World->GetPackage()->GetName()) != TEXT("/Game/Maps/L_SDB_Integration")) return;

    const FName Tag(TEXT("SDB.Test.Body"));
    const bool bManny = Args[0] == TEXT("manny");
    const bool bQuinn = Args[0] == TEXT("quinn");
    const bool bCreate = Args[0] == TEXT("create") || bManny || bQuinn;
    for (TActorIterator<APawn> It(World); It; ++It)
    {
        if (!It->ActorHasTag(Tag)) continue;
        if (bCreate) { It->Destroy(); continue; }
        const bool bDrive = Args[0] == TEXT("drive");
        if (Args[0] == TEXT("aim")) It->Tags.AddUnique(TEXT("SDB.Test.Grip"));
        else It->Tags.Remove(TEXT("SDB.Test.Grip"));
        It->FindComponentByClass<USDBNPCComponent>()->SetSeated(bDrive);
        if (Args[0] == TEXT("raise"))
        {
            auto* Driver=CastChecked<USkeletalMeshComponent>(It->GetRootComponent());
            auto* Base=Driver->GetSingleNodeInstance();
            auto* Idle=Base ? Base->GetCurrentAsset() : nullptr;
            if (!Idle) continue;
            Driver->SetAnimInstanceClass(USDBCitizenGesture::StaticClass());
            if (auto* Gesture=Cast<USDBCitizenGesture>(Driver->GetAnimInstance()))
                Gesture->Start(*Idle,false,false,60.f);
        }
        else if (bDrive)
        {
            auto* Driver = CastChecked<USkeletalMeshComponent>(It->GetRootComponent());
            auto* Clip = LoadObject<UAnimSequence>(nullptr,
                TEXT("/Game/Vehicles/SportSedan/Animations/SDB_AS_Driver_Idle_SportSedan.SDB_AS_Driver_Idle_SportSedan"));
            Driver->SetAnimInstanceClass(USDBCitizenGesture::StaticClass());
            if (Clip) CastChecked<USDBCitizenGesture>(Driver->GetAnimInstance())->Drive(*Clip);
        }
    }
    if (!bCreate) return;
    const auto* Profile = LoadObject<USDBNPCProfile>(nullptr,TEXT("/Game/Characters/MetaHumans/Crowd/DA_SDB_NPC.DA_SDB_NPC"));
    auto* Rig = LoadObject<USkeletalMesh>(nullptr, bManny ?
        TEXT("/Game/Vehicles/CarInteractAnimVol1/Demo/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple") : bQuinn ?
        TEXT("/Game/Vehicles/CarInteractAnimVol1/Demo/Characters/Mannequins/Meshes/SKM_Quinn_Simple.SKM_Quinn_Simple") :
        TEXT("/Game/Characters/UEFN_Mannequin/Meshes/SKM_UEFN_Mannequin.SKM_UEFN_Mannequin"));
    if (!Profile || Profile->Civilian.Num() != 24 || !Rig) return;
    for (int32 I = 0; I < 8; ++I)
    {
        auto* Pawn = World->SpawnActor<APawn>();
        Pawn->Tags.Add(Tag);
        auto* Driver = NewObject<USkeletalMeshComponent>(Pawn);
        Pawn->SetRootComponent(Driver);
        Driver->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Driver->SetSkeletalMeshAsset(Rig);
        Driver->SetForcedLOD(1);
        Driver->RegisterComponent();
        Pawn->SetActorLocation(FVector(-2250. + (I-3.5)*123., -870., 2.));
        auto* NPC = NewObject<USDBNPCComponent>(Pawn);
        NPC->SourceMesh = Driver;
        NPC->Look = Profile->Civilian[3*I];
        Pawn->AddInstanceComponent(NPC);
        NPC->RegisterComponent();
        NPC->Look.Instance.LoadSynchronous();
        NPC->LoadAppearance();
    }
}
#endif

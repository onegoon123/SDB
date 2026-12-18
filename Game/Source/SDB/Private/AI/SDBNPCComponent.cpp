#include "AI/SDBNPCComponent.h"
#include "AI/SDBCityAI.h"
#include "AI/SDBFittedPose.h"

#include "Components/SkeletalMeshComponent.h"
#include "Components/ChildActorComponent.h"
#include "Engine/AssetManager.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "MetaHumanInstance.h"
#include "MetaHumanCrowdPipeline.h"
#include "Misc/PackageName.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "TimerManager.h"

static TAutoConsoleVariable<int32> SDBNPCVisuals(TEXT("sdb.NPC.Appearance"), 1,
    TEXT("0: original meshes, 1: configured collection instances"));

static const USDBNPCProfile* NPCProfile()
{
    static const FSoftObjectPath Path(TEXT("/Game/Characters/MetaHumans/Crowd/DA_SDB_NPC.DA_SDB_NPC"));
    static TStrongObjectPtr<USDBNPCProfile> Settings(FPackageName::DoesPackageExist(Path.GetLongPackageName()) ?
        Cast<USDBNPCProfile>(Path.TryLoad()) : nullptr);
    return Settings.IsValid() ? Settings.Get() : GetDefault<USDBNPCProfile>();
}

TSharedPtr<FStreamableHandle> USDBNPCComponent::Preload()
{
    if (!SDBNPCVisuals.GetValueOnGameThread()) return {};
    const USDBNPCProfile* Profile=NPCProfile();
    TArray<FSoftObjectPath> Paths;
    // Keep the shared collections alive across traffic recycling. Loading just the
    // first choice leaves most pedestrians streaming after the player has control.
    for (const auto* List : {&Profile->Civilian,&Profile->Police,&Profile->Gang})
        for (const FSDBAppearance& Entry : *List)
        {
            if (!Entry.Instance.IsNull()) Paths.AddUnique(Entry.Instance.ToSoftObjectPath());
            if (!Entry.Uniform.IsNull()) Paths.AddUnique(Entry.Uniform.ToSoftObjectPath());
        }
    return Paths.IsEmpty() ? TSharedPtr<FStreamableHandle>() : UAssetManager::GetStreamableManager().RequestAsyncLoad(Paths);
}

USDBNPCComponent* USDBNPCComponent::Install(APawn& Pawn, ESDBNPCGroup Role, USkeletalMeshComponent* Source,
                                           bool bStagedRider)
{
    if (auto* Existing = Pawn.FindComponentByClass<USDBNPCComponent>()) return Existing;
    auto* NPC = NewObject<USDBNPCComponent>(&Pawn);
    NPC->Group = Role;
    NPC->bSeated = bStagedRider;
    NPC->SourceMesh = Source;
    Pawn.AddInstanceComponent(NPC);
    NPC->RegisterComponent();
    const USDBNPCProfile* Profile = NPCProfile();
    const FVector W = Profile->Weights.ComponentMax(FVector::ZeroVector);
    const double Roll = FMath::FRand()*(W.X+W.Y+W.Z);
    const int32 Index = Roll<W.X ? 0 : (Roll<W.X+W.Y || W.IsNearlyZero() ? 1 : 2);
    NPC->Disposition = ESDBDisposition(Index);
    NPC->SpeedScale = FMath::Clamp(Profile->CruiseSpeedScale[Index],.5,1.25);
    NPC->ReportChance = FMath::Clamp(Profile->ReportChance[Index],0.,1.);
    const auto& Choices = Role==ESDBNPCGroup::Police ? Profile->Police :
        Role==ESDBNPCGroup::Gang ? Profile->Gang : Profile->Civilian;
    if (!Choices.IsEmpty())
    {
        auto* City = Pawn.GetWorld()->GetSubsystem<USDBPursuitSubsystem>();
        NPC->Look = Choices[City ? City->DrawAppearance(Role, Choices.Num()) : FMath::RandHelper(Choices.Num())];
    }
    if (Source && !NPC->Look.Instance.IsNull() && SDBNPCVisuals.GetValueOnGameThread())
    {
        if (NPC->Look.Instance.IsValid() && (NPC->Look.Uniform.IsNull() || NPC->Look.Uniform.IsValid()))
        {
            // Hidden dispatch riders have a 100 ms preparation window. Registering
            // outfit meshes during pawn construction competes with GASP setup.
            if (bStagedRider)
            {
                // CaptureCharacter runs before the outfit timer. Restore the same
                // source-bone policy on dismount as for an immediately fitted NPC.
                Source->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
                Pawn.GetWorld()->GetTimerManager().SetTimer(NPC->OutfitTimer, NPC, &ThisClass::LoadAppearance, .05f, false);
            }
            else
                NPC->LoadAppearance();
            return NPC;
        }
        TArray<FSoftObjectPath> Paths{NPC->Look.Instance.ToSoftObjectPath()};
        if (!NPC->Look.Uniform.IsNull()) Paths.AddUnique(NPC->Look.Uniform.ToSoftObjectPath());
        UAssetManager::GetStreamableManager().RequestAsyncLoad(Paths,
            FStreamableDelegate::CreateUObject(NPC,&ThisClass::LoadAppearance));
    }
    return NPC;
}

void USDBNPCComponent::LoadAppearance()
{
    OutfitTimer.Invalidate();
    if (!IsRegistered() || !IsValid(GetOwner()) || GetOwner()->IsActorBeingDestroyed()) return;
    Loaded = Look.Instance.Get();
    LoadedUniform = Look.Uniform.Get();
    if (!Loaded || !SourceMesh.IsValid()) return;
    // GetAssemblyOutput reuses the already assembled instance, including cook-time output.
    ApplyAppearance();
}

void USDBNPCComponent::SetSeated(bool bValue)
{
    if (bSeated == bValue && !OutfitTimer.IsValid()) return;
    bSeated = bValue;
    // A long frame can advance dispatch before the timer manager runs.
    if (bSeated && OutfitTimer.IsValid())
    {
        GetWorld()->GetTimerManager().ClearTimer(OutfitTimer);
        LoadAppearance();
        return;
    }
    if (FittedPose)
    {
        FittedPose->bSeated = bSeated;
        FittedPose->OutfitOffset = Look.Offset + (bSeated ? Look.SeatOffset : FVector::ZeroVector);
    }
    for (auto& Part : Parts)
        if (Part.IsValid()) Part->SetRelativeLocation(Look.Offset + (bSeated ? Look.SeatOffset : FVector::ZeroVector));
}

static bool CanDress(const FSDBAppearance& Look, const FMetaHumanCrowdAssemblyOutput* Output,
                     const FMetaHumanCrowdAssemblyOutput* Outfit)
{
    if (!Output || !Output->ActorFaceMesh || !Outfit || (!Outfit->ActorBodyMesh && Outfit->bIsBodyMeshVisible)
        || Outfit->ActorClothing.IsEmpty()) return false;
    if (Look.Uniform.IsNull()) return true;
    return Look.ShirtMaterial && !Look.ShirtSlot.IsNone() && Outfit->ActorClothing.Num() == 3 &&
        !Outfit->ActorClothing.ContainsByPredicate([](const auto& P) { return !P.OutfitMesh; }) &&
        Outfit->ActorClothing.ContainsByPredicate([&Look](const auto& P)
        {
            return P.OutfitMesh->GetMaterials().ContainsByPredicate([&Look](const FSkeletalMaterial& Slot)
            {
                return Slot.MaterialSlotName == Look.ShirtSlot;
            });
        });
}

UClass* USDBNPCComponent::PolicePawnClass(const APawn& Player)
{
    // The project child adds KHAppearance to the GASP mover. Avoid constructing
    // its second body, face and grooms only when every possible draw is ready.
    UClass* Original = Player.GetClass();
    UClass* Mover = Original->GetSuperClass();
    if (!SDBNPCVisuals.GetValueOnGameThread() ||
        Original->GetPathName() != TEXT("/Game/Characters/Player/BP_SDBPlayerCharacter.BP_SDBPlayerCharacter_C") ||
        !Mover || Mover->GetPathName() != TEXT("/Game/Blueprints/SandboxCharacter_Mover.SandboxCharacter_Mover_C"))
        return Original;
    const auto& Choices = NPCProfile()->Police;
    if (Choices.IsEmpty()) return Original;
    for (const auto& Look : Choices)
    {
        auto* Face = Look.Instance.Get();
        auto* Kit = Look.Uniform.IsNull() ? Face : Look.Uniform.Get();
        if (!Face || !Kit || !CanDress(Look, Face->GetAssemblyOutput().GetPtr<FMetaHumanCrowdAssemblyOutput>(),
                                      Kit->GetAssemblyOutput().GetPtr<FMetaHumanCrowdAssemblyOutput>()))
            return Original;
    }
    return Mover;
}

void USDBNPCComponent::ApplyAppearance()
{
    auto* Source = SourceMesh.Get();
    if (!Source || !Loaded || !IsRegistered() || bAppearanceReady) return;
    const auto* Output = Loaded->GetAssemblyOutput().GetPtr<FMetaHumanCrowdAssemblyOutput>();
    const auto* Outfit = Look.Uniform.IsNull() ? Output :
        (LoadedUniform ? LoadedUniform->GetAssemblyOutput().GetPtr<FMetaHumanCrowdAssemblyOutput>() : nullptr);
    if (!CanDress(Look, Output, Outfit))
    {
        UE_LOG(LogTemp, Warning, TEXT("Incomplete NPC appearance %s, outfit %s"), *Loaded->GetName(), *GetNameSafe(LoadedUniform));
        return;
    }
    USkinnedMeshComponent* Leader = Source;
    if (Outfit->ActorBodyMesh && Source->GetSkeletalMeshAsset())
    {
        FittedPose = NewObject<USDBFittedPose>(GetOwner());
        FittedPose->bSeated = bSeated;
        FittedPose->bPatrol = Group == ESDBNPCGroup::Police;
        FittedPose->OutfitOffset = Look.Offset + (bSeated ? Look.SeatOffset : FVector::ZeroVector);
        FittedPose->Bind(*Source, *Outfit->ActorBodyMesh);
        Leader = FittedPose;
    }
    const auto Add = [&](USkeletalMesh* Asset, const TMap<FName,TObjectPtr<UMaterialInterface>>& Materials, bool bGroom = false)
    {
        if (!Asset) return;
        auto* Mesh = NewObject<USkeletalMeshComponent>(GetOwner());
        Mesh->SetupAttachment(Source);
        Mesh->SetRelativeLocation(Look.Offset + (bSeated ? Look.SeatOffset : FVector::ZeroVector));
        Mesh->SetSkeletalMeshAsset(Asset);
        Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Mesh->SetCollisionObjectType(ECC_Pawn);
        Mesh->SetGenerateOverlapEvents(false);
        Mesh->SetCanEverAffectNavigation(false);
        Mesh->SetCastShadow(Source->CastShadow);
        Mesh->SetVisibleInRayTracing(false);
        // The leader updates follower LOD and publishes each finalized pose.
        // Without a follower tick, render uploads must not depend on bRecentlyRendered.
        if (!Asset->HasActiveClothingAssets() &&
            !Asset->GetPostProcessAnimBlueprint())
        {
            Mesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
            Mesh->PrimaryComponentTick.bCanEverTick = false;
        }
        for (const auto& Pair : Materials)
        {
            const int32 Slot = Mesh->GetMaterialIndex(Pair.Key);
            if (Slot!=INDEX_NONE) Mesh->SetMaterial(Slot,Pair.Value);
        }
        const bool bCurlyBob = bGroom && FittedPose && Mesh->GetMaterials().ContainsByPredicate(
            [](const UMaterialInterface* Material)
            {
                return Material && Material->GetName().Contains(TEXT("_Hair_M_BobCurly_"));
            });
        if (!bCurlyBob || !FittedPose->BindRigidHair(*Mesh)) Mesh->SetLeaderPoseComponent(Leader);
        Mesh->RegisterComponent();
        Parts.Add(Mesh);
    };
    if (Outfit->bIsBodyMeshVisible) Add(Outfit->ActorBodyMesh,{});
    Add(Output->ActorFaceMesh,Output->ActorFaceMaterialOverrides);
    for (const auto& Piece : Outfit->ActorClothing)
    {
        if (!Piece.OutfitMesh) continue;
        Add(Piece.OutfitMesh,Piece.OverrideMaterials);
        if (LoadedUniform)
        {
            auto* Garment = Parts.Last().Get();
            const int32 Slot = Garment->GetMaterialIndex(Look.ShirtSlot);
            if (Slot != INDEX_NONE) Garment->SetMaterial(Slot, Look.ShirtMaterial);
            continue;
        }
        // Tint only the example wardrobe. Authored uniforms retain their own materials.
        if (Group==ESDBNPCGroup::Civilian || Loaded->GetFName()!=TEXT("MHI_SDB_SiaStreet")) continue;
        const FLinearColor Color = Group==ESDBNPCGroup::Police ?
            FLinearColor(.025f,.19f,.48f) : FLinearColor(.24f,.018f,.028f);
        auto* Mesh=Parts.Last().Get();
        for (int32 Slot=0; Slot<Mesh->GetNumMaterials(); ++Slot)
            if (auto* Fabric=Mesh->CreateDynamicMaterialInstance(Slot))
                for (const FName Param : {FName("diffuse_color_1"),FName("diffuse_color_2"),
                        FName("B_diffuse_color_1"),FName("C_color")})
                    Fabric->SetVectorParameterValue(Param,Color);
    }
    // The curly bob on the F4 street outfit exposes a detached strip behind
    // the ear. Reuse the close bob assembled for the very same head/body rig.
    const auto* Grooms = Output;
    if (Loaded->GetFName() == TEXT("MHI_NPC_Sujin"))
    {
        for (const auto& Entry : NPCProfile()->Civilian)
        {
            auto* Alternate = Entry.Instance.Get();
            if (!Alternate || Alternate->GetFName() != TEXT("MHI_NPC_Bora")) continue;
            const auto* ShortHair = Alternate->GetAssemblyOutput().GetPtr<FMetaHumanCrowdAssemblyOutput>();
            if (ShortHair && !ShortHair->ActorGrooms.IsEmpty()) Grooms = ShortHair;
            break;
        }
    }
    for (const auto& Hair : Grooms->ActorGrooms) Add(Hair.CardsMesh,Hair.OverrideMaterials,true);
    TInlineComponentArray<UChildActorComponent*> Visuals(GetOwner());
    for (auto* Child : Visuals)
        if (AActor* Actor = Child->GetChildActor(); Actor && Actor->FindComponentByClass<USkeletalMeshComponent>())
        {
            // A streaming fallback can still have the player visual. Hiding
            // alone leaves its animation, hair and physics ticks running.
            if (Group == ESDBNPCGroup::Police && Child->GetFName() == TEXT("KHAppearance"))
                Child->SetChildActorClass(nullptr);
            else
                Actor->SetActorHiddenInGame(true);
        }
    Source->SetVisibility(false,false);
    Source->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
    bAppearanceReady = true;
    UE_LOG(LogTemp,Verbose,TEXT("NPC appearance %s ready on %s, %d parts, outfit %s"),
        *Loaded->GetName(),*GetOwner()->GetName(),Parts.Num(),*GetNameSafe(LoadedUniform));
}

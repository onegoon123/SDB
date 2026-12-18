#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Engine/DataAsset.h"
#include "SDBNPCComponent.generated.h"

class UMetaHumanInstance;
class UMaterialInterface;
class USkeletalMeshComponent;

UENUM(BlueprintType)
enum class ESDBNPCGroup : uint8 { Civilian, Police, Gang };

UENUM(BlueprintType)
enum class ESDBDisposition : uint8 { Timid, Normal, Bold };

USTRUCT(BlueprintType)
struct FSDBAppearance
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere) TSoftObjectPtr<UMetaHumanInstance> Instance;
    // Optional body and clothing fitted to this identity. The face and grooms stay on Instance.
    UPROPERTY(EditAnywhere) TSoftObjectPtr<UMetaHumanInstance> Uniform;
    UPROPERTY(EditAnywhere) FName ShirtSlot;
    UPROPERTY(EditAnywhere) TObjectPtr<UMaterialInterface> ShirtMaterial;
    UPROPERTY(EditAnywhere) FVector Offset = FVector::ZeroVector;
    UPROPERTY(EditAnywhere) FVector SeatOffset = FVector::ZeroVector;
};

UCLASS(BlueprintType)
class SDB_API USDBNPCProfile : public UDataAsset
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere) TArray<FSDBAppearance> Civilian;
    UPROPERTY(EditAnywhere) TArray<FSDBAppearance> Police;
    UPROPERTY(EditAnywhere) TArray<FSDBAppearance> Gang;
    // XYZ = timid, normal, bold.
    UPROPERTY(EditAnywhere) FVector Weights = FVector(30,55,15);
    UPROPERTY(EditAnywhere) FVector ReportChance = FVector(.15,.35,.5);
    UPROPERTY(EditAnywhere) FVector CruiseSpeedScale = FVector(.82,1.,1.12);
};

UCLASS(ClassGroup=(SDB))
class SDB_API USDBNPCComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    static TSharedPtr<struct FStreamableHandle> Preload();
    static UClass* PolicePawnClass(const APawn& Player);
    static USDBNPCComponent* Install(APawn& Pawn, ESDBNPCGroup Role, USkeletalMeshComponent* Source,
                                     bool bStagedRider = false);
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="NPC") ESDBNPCGroup Group;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="NPC") ESDBDisposition Disposition;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="NPC") bool bAppearanceReady = false;
    float ReportChance = 0;
    float SpeedScale = 1;
    void SetSeated(bool bValue);
#if WITH_EDITOR
    static void PreviewBodies(const TArray<FString>& Args, UWorld* World);
#endif
private:
    UPROPERTY(Transient) FSDBAppearance Look;
    UPROPERTY(Transient) TObjectPtr<UMetaHumanInstance> Loaded;
    UPROPERTY(Transient) TObjectPtr<UMetaHumanInstance> LoadedUniform;
    TWeakObjectPtr<USkeletalMeshComponent> SourceMesh;
    UPROPERTY(Transient) TObjectPtr<class USDBFittedPose> FittedPose;
    TArray<TWeakObjectPtr<USkeletalMeshComponent>> Parts;
    bool bSeated = false;
    FTimerHandle OutfitTimer;
    void LoadAppearance();
    void ApplyAppearance();
};

#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "SDBPoliceLibrary.generated.h"

/** Mission controls for the local player's police response. */
UCLASS()
class SDB_API USDBPoliceLibrary : public UBlueprintFunctionLibrary
{
    GENERATED_BODY()

public:
    /** Disable to cancel pursuit and ignore crimes. Enable from the same actor to release its request.
     *  Ending play also releases the request. Other missions can still keep police disabled. */
    UFUNCTION(BlueprintCallable, Category="Police", meta=(DefaultToSelf="Source", Keywords="mission wanted 경찰 수배 미션"))
    static void SetPoliceEnabled(AActor* Source, bool bEnabled);

    /** True when no mission or cutscene is blocking police response. */
    UFUNCTION(BlueprintPure, Category="Police", meta=(WorldContext="WorldContextObject", Keywords="mission wanted 경찰 수배 미션"))
    static bool IsPoliceEnabled(const UObject* WorldContextObject);
};

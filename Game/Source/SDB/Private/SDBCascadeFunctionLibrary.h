#pragma once

#include "Misc/EngineVersionComparison.h"

#if UE_VERSION_OLDER_THAN(5, 9, 0)
#include "Kismet/GameplayStatics.h"
using FSDBCascadeFunctionLibrary = UGameplayStatics;
#else
#include "CascadeFunctionLibrary.h"
using FSDBCascadeFunctionLibrary = UCascadeFunctionLibrary;
#endif

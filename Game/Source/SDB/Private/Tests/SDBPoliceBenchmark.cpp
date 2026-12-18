// Packaged counterpart of Tools/Characters/Bench-Police.py. Explicit opt-in only.
#include "CoreMinimal.h"

#if UE_BUILD_DEVELOPMENT && !WITH_EDITOR
#include "AI/SDBWantedComponent.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Player/SDBPlayerController.h"

namespace SDBPoliceBenchmark
{
struct FRun
{
    enum class EPhase { Load, Settle, Before, Report, Dispatch, Dismount, Engagement };
    EPhase Phase = EPhase::Load;
    TWeakObjectPtr<UWorld> World;
    FDelegateHandle Handle;
    double Deadline = 0., Next = 0., Start = 0., Last = 0.;
    TArray<double> Frames;
    FString Results = TEXT("phase,frame_seconds\n");

    void Quit(bool bOK)
    {
        FCoreDelegates::OnEndFrame.Remove(Handle);
        UE_LOG(LogTemp, Display, TEXT("PoliceBench %s phase=%d"), bOK ? TEXT("PASS") : TEXT("FAIL"), int32(Phase));
        FPlatformMisc::RequestExit(false);
    }

    static bool CheckSettings(ASDBPlayerController& PC)
    {
        int32 X = 0, Y = 0;
        PC.GetViewportSize(X,Y);
        UE_LOG(LogTemp, Display, TEXT("PoliceBench viewport=%dx%d position=%s"), X,Y,*PC.GetPawn()->GetActorLocation().ToString());
        auto Check = [](const TCHAR* Key, float Expected)
        {
            auto* Value = IConsoleManager::Get().FindConsoleVariable(Key);
            UE_LOG(LogTemp, Display, TEXT("PoliceBench %s=%g"), Key, Value ? Value->GetFloat() : -1.f);
            return Value && Value->GetFloat() == Expected;
        };
        for (const TCHAR* Group : {TEXT("ViewDistance"), TEXT("AntiAliasing"), TEXT("Shadow"),
            TEXT("GlobalIllumination"), TEXT("Reflection"), TEXT("PostProcess"), TEXT("Texture"),
            TEXT("Effects"), TEXT("Foliage"), TEXT("Shading"), TEXT("Landscape")})
            if (!Check(*FString::Printf(TEXT("sg.%sQuality"), Group), 2)) return false;
        return X == 2560 && Y == 1440 && Check(TEXT("r.ScreenPercentage"),75) &&
            Check(TEXT("r.SecondaryScreenPercentage.GameViewport"),100) && Check(TEXT("r.AntiAliasingMethod"),4) &&
            Check(TEXT("r.DynamicRes.OperationMode"),0) && Check(TEXT("r.VSync"),0) && Check(TEXT("t.MaxFPS"),0);
    }

    void Begin(EPhase Sample)
    {
        Phase = Sample;
        Frames.Reset(2400);
        Start = Last = FPlatformTime::Seconds();
    }

    void Tick()
    {
        const double Now = FPlatformTime::Seconds();
        UWorld* W = World.Get();
        if (!W || Now > Deadline) return Quit(false);
        auto* PC = Cast<ASDBPlayerController>(W->GetFirstPlayerController());
        if (!PC || !PC->GetPawn() || !PC->Wanted) return;
        const double Time = W->GetTimeSeconds();
        auto Count = [W](FName Tag, bool bFoot = false)
        {
            TArray<AActor*> Actors;
            UGameplayStatics::GetAllActorsWithTag(W, Tag, Actors);
            if (bFoot) Actors.RemoveAll([](AActor* A) { return A->GetAttachParentActor() != nullptr; });
            return Actors.Num();
        };
        switch (Phase)
        {
        case EPhase::Load:
            if (Time < 10 || Time < Next) return;
            Next = Time + .25;
            if (Count(TEXT("SDB.Hanbit.TrafficCar")) < 3) return;
            PC->GetPawn()->SetCanBeDamaged(false);
            Phase = EPhase::Settle;
            Next = Time + 5.;
            return;
        case EPhase::Settle:
            if (Time < Next) return;
            if (!CheckSettings(*PC)) return Quit(false);
            return Begin(EPhase::Before);
        case EPhase::Report:
            if (!PC->Wanted->IsReportPending()) Begin(EPhase::Dispatch);
            return;
        case EPhase::Dismount:
            if (Count(TEXT("SDB.Police"),true) > 0 || Time >= Next) Begin(EPhase::Engagement);
            return;
        default:
            break;
        }
        Frames.Add(Now - Last);
        Last = Now;
        if (Now - Start < 15.) return;
        const TCHAR* Name = Phase == EPhase::Before ? TEXT("before") :
            Phase == EPhase::Dispatch ? TEXT("dispatch") : TEXT("engagement");
        const int32 Cars = Count(TEXT("SDB.Police.Patrol"));
        const int32 Crew = Count(TEXT("SDB.Police"));
        const int32 Foot = Count(TEXT("SDB.Police"),true);
        UE_LOG(LogTemp, Display, TEXT("PoliceBench %s cars=%d officers=%d foot=%d"), Name, Cars, Crew, Foot);
        for (double Frame : Frames) Results += FString::Printf(TEXT("%s,%.12f\n"),Name,Frame);
        if (Phase == EPhase::Before)
        {
            if (Cars || Crew) return Quit(false);
            PC->Wanted->ReportCrime(ESDBCrime::KillCitizen);
            if (!PC->Wanted->IsReportPending()) return Quit(false);
            Phase = EPhase::Report;
            return;
        }
        if (Cars != 3 || Crew != 6) return Quit(false);
        if (Phase == EPhase::Dispatch)
        {
            Phase = EPhase::Dismount;
            Next = Time + 30.;
            return;
        }
        Quit(Foot > 0 && FFileHelper::SaveStringToFile(Results, *(FPaths::ProjectSavedDir()/TEXT("PoliceBench.csv"))));
    }
};

static void Start(UWorld* W)
{
    if (!W || !W->IsGameWorld() || W->GetNetMode() != NM_Standalone ||
        W->GetPackage()->GetName() != TEXT("/Game/Maps/L_SDB_HanbitOpenWorld") ||
        !FParse::Param(FCommandLine::Get(), TEXT("PoliceBenchmark"))) return;
    static FRun Run;
    if (Run.Handle.IsValid()) return;
    Run.World = W;
    Run.Deadline = FPlatformTime::Seconds() + 240.;
    Run.Handle = FCoreDelegates::OnEndFrame.AddRaw(&Run, &FRun::Tick);
}
static FAutoConsoleCommandWithWorld Command(TEXT("sdb.Police.Benchmark"),
    TEXT("Measure dispatch in a standalone Development build launched with -PoliceBenchmark."),
    FConsoleCommandWithWorldDelegate::CreateStatic(Start));
}
#endif

#include "Benchmark/SDBBenchmark.h"

#include "AI/SDBWantedComponent.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "DynamicRHI.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/HUD.h"
#include "GameFramework/Pawn.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Player/SDBPlayerController.h"
#include "RenderTimer.h"
#include "UI/SDBHUDLayout.h"
#include "Widgets/SLeafWidget.h"
#include "World/SDBHanbitTimeSubsystem.h"
#include "World/SDBHanbitStreamingSubsystem.h"
#include "WorldPartition/WorldPartitionSubsystem.h"

namespace SDBBench
{
class SSDBBenchmarkOverlay final : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SSDBBenchmarkOverlay) {}
    SLATE_END_ARGS()
    void Construct(const FArguments&, USDBBenchmark* InRun)
    {
        Run = InRun;
        ForceVolatile(true);
    }
    virtual bool SupportsKeyboardFocus() const override { return true; }
    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(1920,1080); }
    virtual FReply OnKeyDown(const FGeometry&, const FKeyEvent& Event) override
    {
        const auto Key = Event.GetKey();
        if (Run.IsValid() && !Event.IsRepeat() && (Key == EKeys::Escape || Key == EKeys::Gamepad_FaceButton_Right))
            Run->Cancel();
        return FReply::Handled();
    }
    virtual int32 OnPaint(const FPaintArgs&, const FGeometry& G, const FSlateRect&, FSlateWindowElementList& List,
        int32 Layer, const FWidgetStyle&, bool) const override
    {
        if (!Run.IsValid()) return Layer;
        const float Zoom = FMath::Max(.01, FMath::Min(G.GetLocalSize().X/1920., G.GetLocalSize().Y/1080.));
        const float W = G.GetLocalSize().X / Zoom, H = G.GetLocalSize().Y / Zoom;
        using namespace SDBHUD;
        FHUDLayout UI{G, List, Layer, Zoom, W, H, CanBlur()};
        const float X=W*.5f-205, Y=H-120;
        UI.Panel(X,Y,410,78);
        UI.Icon(EGlyph::Layers,X+37,Y+32,27);
        UI.Text(FText::FromString(FString::Printf(TEXT("%d / 3"),Run->CurrentScene()+1)),X+65,Y+32,19,PrimaryColor,true);
        UI.Icon(EGlyph::Gauge,X+280,Y+32,30,Aqua);
        if (Run->LiveFPS() > 0)
            UI.Text(FText::AsNumber(FMath::RoundToInt(Run->LiveFPS())),X+383,Y+32,22,Aqua,true,75,HAlign_Right);
        UI.Capsule(RimColor,X+25,Y+58,360,4);
        UI.Capsule(Aqua,X+25,Y+58,360*Run->Progress(),4);
        return Layer+6;
    }
private:
    TWeakObjectPtr<USDBBenchmark> Run;
};
}

void USDBBenchmark::Request()
{
    bRequested = true;
    bReturning = bCancelled = false;
    Status.Reset();
    Total = {};
    for (auto& Scene : Scenes) Scene = {};
}

void USDBBenchmark::Attach(ASDBPlayerController& Player)
{
    UWorld* W = Player.GetWorld();
    if (!Player.IsLocalController() || W->GetNetMode() != NM_Standalone || FrameHandle.IsValid() ||
        UWorld::RemovePIEPrefix(W->GetPackage()->GetName()) != TEXT("/Game/Maps/L_SDB_HanbitOpenWorld")) return;
    // The distribution build can run the same built-in benchmark without editor commands.
    bBatch = FApp::IsUnattended() && FParse::Param(FCommandLine::Get(), TEXT("SDBBenchmark"));
    bSoak = bBatch && FParse::Param(FCommandLine::Get(), TEXT("SDBSoak"));
    if (bBatch) Request();
    if (!bRequested) return;
    bRequested = false;
    PC = &Player;
    Step = EStep::Loading;
    Deadline = FPlatformTime::Seconds()+180.;
    Index = 0;
    Next = Rate = 0.;
    if (auto* View = W->GetGameViewport())
    {
        if (auto* HUD = Player.GetHUD()) HUD->bShowHUD = false;
        Player.FlushPressedKeys();
        Player.SetShowMouseCursor(false);
        Overlay = SNew(SDBBench::SSDBBenchmarkOverlay, this);
        View->AddViewportWidgetContent(Overlay.ToSharedRef(),9999);
        Player.SetInputMode(FInputModeUIOnly().SetWidgetToFocus(Overlay));
    }
    for (auto& Scene : Scenes) Scene.Samples.Reserve(4096);
    FrameHandle = FCoreDelegates::OnEndFrame.AddUObject(this, &ThisClass::Tick);
    UE_LOG(LogTemp, Display, TEXT("SDBBench v%d loading"), SDBBench::Version);
}

void USDBBenchmark::Release()
{
    if (FrameHandle.IsValid())
    {
        FCoreDelegates::OnEndFrame.Remove(FrameHandle);
        FrameHandle.Reset();
    }
    if (Overlay && PC.IsValid())
        if (auto* View = PC->GetWorld()->GetGameViewport()) View->RemoveViewportWidgetContent(Overlay.ToSharedRef());
    Overlay.Reset();
    Camera.Reset();
    PC.Reset();
}

void USDBBenchmark::Detach(ASDBPlayerController& Player)
{
    if (PC.Get() == &Player) Release();
}

void USDBBenchmark::Deinitialize()
{
    Release();
    Super::Deinitialize();
}

float USDBBenchmark::Progress() const
{
    const double Part = Step == EStep::Sampling ? FMath::Clamp((Last-Start)/SampleDuration(),0.,1.) : 0.;
    return float((Index+Part)/UE_ARRAY_COUNT(Scenes));
}

const TCHAR* USDBBenchmark::StageLabel() const
{
    if (Step == EStep::Sampling) return TEXT("성능 측정 중");
    if (Step == EStep::Report) return TEXT("신고 접수 중");
    if (Step == EStep::Dismount) return TEXT("경찰 하차 대기 중");
    return TEXT("장면 준비 중");
}

void USDBBenchmark::MoveCamera(double Fraction)
{
    const double T = FMath::Clamp(Fraction,0.,1.);
    if (Index == 0)
    {
        // Descend along the median, then skim the wet road near the station lights.
        const double Height = FMath::Square(1.-T);
        const FVector Eye(-14500.+14300.*T, -105.+210.*T, 270.+1200.*Height);
        Camera->SetActorLocationAndRotation(Eye, FRotator(-1.-11.*Height, -4.+8.*T, 0));
        return;
    }
    // Keep the original gameplay view until all three offscreen approaches
    // have been assigned. The two tracking shots share a continuous path.
    const double U = Index == 1 ? (T-.6)*.625 : .25+.75*T;
    // Stay east of the stair canopy so the responding officers remain in frame.
    const FVector Eye(800.-2410.*U, 200.+215.*FMath::Sin(UE_DOUBLE_PI*U), 830.-540.*U*U);
    const FVector Target(-2510.,-370.,120.);
    Camera->SetActorLocationAndRotation(Eye,(Target-Eye).Rotation());
}

void USDBBenchmark::BeginSample(double Now)
{
    Step = EStep::Sampling;
    Start = Last = Now;
    if (bSoak) Deadline = Now + SampleDuration() + 90.;
    Rate = 0;
    UE_LOG(LogTemp, Display, TEXT("SDBBench sample %s"), SDBBench::Keys[Index]);
}

void USDBBenchmark::CountActors(SDBBench::FScene& Scene)
{
    TArray<AActor*> Actors;
    auto Count = [&](FName Tag)
    {
        UGameplayStatics::GetAllActorsWithTag(PC.Get(), Tag, Actors);
        return Actors.Num();
    };
    Scene.Traffic = Count(TEXT("SDB.Hanbit.TrafficCar"));
    Scene.Citizens = Count(TEXT("SDB.Hanbit.Citizen"));
    Scene.Cars = Count(TEXT("SDB.Police.Patrol"));
    Scene.Officers = Count(TEXT("SDB.Police"));
    Scene.Foot = 0;
    for (auto* Officer : Actors) if (!Officer->GetAttachParentActor()) ++Scene.Foot;
}

void USDBBenchmark::Tick()
{
    const double Now = FPlatformTime::Seconds();
    auto* Player = PC.Get();
    if (!Player) return Release();
    UWorld* W = Player->GetWorld();
    if (bCancelled) return Finish(TEXT("벤치마크를 중단했습니다."));
    if (Now > Deadline) return Finish(TEXT("장면 준비 시간이 초과되었습니다."));
    auto* Clock = W->GetSubsystem<USDBHanbitTimeSubsystem>();
    APawn* Pawn = Player->GetPawn();
    if (Step == EStep::Loading)
    {
        auto* Loading = W->GetSubsystem<USDBHanbitStreamingSubsystem>();
        if (!Pawn || !Overlay || (Loading && Loading->IsLoadingScreenVisible()) || W->GetTimeSeconds() < 2 || Now < Next) return;
        Next = Now+.25;
        if (!Clock || !Clock->IsTickable() || !Player->Wanted) return Finish(TEXT("도시 시스템을 시작할 수 없습니다."));
        CountActors(Scenes[0]);
        if (Scenes[0].Traffic < 3) return;
        Pawn->SetCanBeDamaged(false);
        // The map's loading cover can restore game input when it goes away.
        Player->SetInputMode(FInputModeUIOnly().SetWidgetToFocus(Overlay));
        Clock->SetClockRunning(false);
        Clock->SetStyle(0);
        Clock->SetHour(20.);
        Clock->SetWeather(ESDBWeather::Rain, true);
        Camera = W->SpawnActor<ACameraActor>();
        if (!Camera.IsValid()) return Finish(TEXT("벤치마크 카메라를 만들 수 없습니다."));
        Camera->GetCameraComponent()->SetConstraintAspectRatio(false);
        Camera->GetCameraComponent()->SetFieldOfView(82.f);
        MoveCamera(0);
        Player->SetViewTarget(Camera.Get());
        Next = Now + 8.;
        Step = EStep::Warmup;
        return;
    }
    if (!Pawn || !Clock || !Player->Wanted || Player->IsDefeated())
        return Finish(TEXT("측정 중 플레이어 상태가 바뀌었습니다."));
    if (Step == EStep::Warmup || Step == EStep::Daylight)
    {
        if (Now < Next) return;
        auto* Partition = W->GetSubsystem<UWorldPartitionSubsystem>();
        if (Partition && !Partition->IsAllStreamingCompleted()) return;
        if (Step == EStep::Warmup)
        {
            ReadSettings();
            return BeginSample(Now);
        }
        Player->Wanted->ReportCrime(ESDBCrime::KillCitizen);
        if (!Player->Wanted->IsReportPending()) return Finish(TEXT("신고를 접수할 수 없습니다."));
        Step = EStep::Report;
        Last = Now;
        return;
    }
    if (Step == EStep::Report)
    {
        if (Player->Wanted->IsReportPending())
        {
            Last = Now;
            return;
        }
        // Report resolution can already spawn the first officer this frame.
        BeginSample(Last);
    }
    if (Step == EStep::Dismount)
    {
        if (Now < Next) return;
        Next = Now+.2;
        CountActors(Scenes[2]);
        if (Scenes[2].Foot) BeginSample(FPlatformTime::Seconds());
        return;
    }
    FIntPoint Size;
    Player->GetViewportSize(Size.X,Size.Y);
    if (Size != Output) return Finish(TEXT("출력 해상도가 바뀌어 측정을 중단했습니다."));
    auto& Scene = Scenes[Index];
    const double Delta = Now-Last;
    Last = Now;
    if (Delta <= 0.) return;
    Scene.Samples.Add(SDBBench::FFrame{Delta*1000., FPlatformTime::ToMilliseconds(GGameThreadTime),
        FPlatformTime::ToMilliseconds(GRenderThreadTime), FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles())});
    Rate = Rate == 0. ? 1./Delta : FMath::Lerp(Rate,1./Delta,FMath::Min(1.,3.*Delta));
    const double Fraction = (Now-Start)/SampleDuration();
    if (Index == 0 || Index == 2 || Fraction >= .6)
    {
        if (!Camera.IsValid()) return Finish(TEXT("카메라 연결이 끊겼습니다."));
        // Repeat the ordinary tracking shot without cuts. Preserve the dispatch timing.
        const double Path = bSoak && Index != 1 ? 1.-FMath::Abs(FMath::Fmod(Fraction*20.,2.)-1.) : Fraction;
        MoveCamera(Path);
        if (Index == 1 && Player->GetViewTarget()!=Camera.Get()) Player->SetViewTarget(Camera.Get());
        if (Player->GetViewTarget()!=Camera.Get()) return Finish(TEXT("카메라 연결이 끊겼습니다."));
    }
    if (Fraction < 1.) return;
    CountActors(Scene);
    UE_LOG(LogTemp, Display, TEXT("SDBBench %s frames=%d traffic=%d citizens=%d patrols=%d officers=%d foot=%d"),
        SDBBench::Keys[Index], Scene.Samples.Num(), Scene.Traffic, Scene.Citizens, Scene.Cars, Scene.Officers, Scene.Foot);
    if (!Index)
    {
        Player->SetViewTarget(Pawn);
        Clock->SetHour(15.);
        Clock->SetWeather(ESDBWeather::Clear,true);
        Step = EStep::Daylight;
        Next = Now + 5.;
    }
    else
    {
        if (Scene.Cars != 3 || Scene.Officers != 6)
            return Finish(TEXT("순찰차 3대와 경찰 6명의 출동 조건을 충족하지 못했습니다."));
        if (Index == 2)
            return Finish(Scene.Foot > 0 ? nullptr : TEXT("도보 교전 조건을 충족하지 못했습니다."));
        Step = EStep::Dismount;
        Deadline = Now + 50.;
        Next = Now;
    }
    ++Index;
    Rate = 0;
}

void USDBBenchmark::Finish(const TCHAR* Error)
{
    if (Error) Status = Error;
    else Status = WriteReport() ? TEXT("결과를 Saved/Benchmarks에 저장했습니다.") :
        TEXT("측정이 끝났지만 결과 파일을 저장하지 못했습니다.");
    UE_LOG(LogTemp, Display, TEXT("SDBBench %s %s"), Error ? TEXT("STOP") : TEXT("COMPLETE"), *Status);
    UWorld* W = PC->GetWorld();
    Release();
    if (bBatch)
    {
        FPlatformMisc::RequestExit(false);
        return;
    }
    bReturning = true;
    UGameplayStatics::OpenLevel(W, TEXT("/Engine/Maps/Entry"));
}

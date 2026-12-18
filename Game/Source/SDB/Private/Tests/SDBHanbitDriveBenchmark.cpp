// Opt-in uncapped-time drive with real game input. No automation in Editor or Shipping.
#include "CoreMinimal.h"

#if UE_BUILD_DEVELOPMENT && !WITH_EDITOR
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Player/SDBPlayerController.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Vehicles/SDBVehicleDriverComponent.h"
#include "WorldPartition/WorldPartitionSubsystem.h"

namespace HanbitDriveBenchmark
{
    // Westbound centreline in metres, sampled from HanbitStreets.py ROUTES[1] as in Drive46.py.
    double Road(double Distance)
    {
        static const FVector2D Points[] = {
        {0, 0}, {126, 0}, {138.35612, 0}, {150.73957, 0},
        {163.12302, 0}, {175.47914, 0}, {187.78058, 0}, {200, 0},
        {212.6585, 1.78108}, {225.30132, 3.85345}, {237.92414, 6.18716}, {250.52266, 8.75225},
        {263.09257, 11.51877}, {275.62957, 14.45676}, {288.12934, 17.53627}, {300.58759, 20.72733},
        {313, 24}, {325.79048, 27.71563}, {338.48051, 31.90591}, {351.10022, 36.41655},
        {363.67973, 41.09325}, {376.24918, 45.78172}, {388.8387, 50.32764}, {401.47841, 54.57673},
        {414.19844, 58.37469}, {427.02893, 61.56721}, {440, 64}, {453.0938, 65.94937},
        {466.29313, 67.7835}, {479.57897, 69.4782}, {492.93234, 71.00927}, {506.33423, 72.35254},
        {519.76564, 73.48383}, {533.20758, 74.37893}, {546.64105, 75.01367}, {560.04705, 75.36385},
        {573.40657, 75.4053}, {586.70063, 75.11383}, {599.91022, 74.46525}, {613.01634, 73.43536},
        {626, 72}, {638.46136, 69.90335}, {650.81242, 66.88892}, {663.05611, 63.08394},
        {675.19533, 58.61564}, {687.23299, 53.61121}, {699.17202, 48.19789}, {711.01532, 42.50289},
        {722.76581, 36.65343}, {734.4264, 30.77673}, {746, 25}, {757.97173, 18.88995},
        {769.80493, 12.47627}, {781.52434, 5.81437}, {793.15469, -1.04033}, {804.7207, -8.03241},
        {816.2471, -15.10647}, {827.75863, -22.20708}, {839.28001, -29.27883}, {850.83597, -36.26631},
        {862.45124, -43.11409}, {874.15055, -49.76676}, {885.95862, -56.16892}, {897.9002, -62.26514},
        {910, -68}, {922.79606, -73.24665}, {935.93045, -77.68427}, {949.31574, -81.52601},
        {962.86449, -84.98503}, {976.48926, -88.2745}, {990.10263, -91.60758}, {1003.61717, -95.19741},
        {1016.94544, -99.25717}, {1030, -104}, {1042.56039, -109.18635}, {1055.02087, -114.62671},
        {1067.39719, -120.28181}, {1079.70512, -126.11235}, {1091.96043, -132.07905}, {1104.17887, -138.14263},
        {1116.37622, -144.26379}, {1128.56823, -150.40325}, {1140.77067, -156.52172}, {1152.9993, -162.57992},
        {1165.26989, -168.53855}, {1177.5982, -174.35834}, {1190, -180}, {1202.35131, -185.52104},
        {1214.70504, -191.06827}, {1227.06858, -196.61451}, {1239.44931, -202.13257}, {1251.85461, -207.59526},
        {1264.29187, -212.9754}, {1276.76847, -218.24579}, {1289.29179, -223.37924}, {1301.86922, -228.34858},
        {1314.50815, -233.12661}, {1327.21594, -237.68615}, {1340, -242}, {1352.97543, -246.0822},
        {1366.03242, -249.91699}, {1379.16034, -253.53663}, {1392.34856, -256.97341}, {1405.58642, -260.25959},
        {1418.86329, -263.42744}, {1432.16853, -266.50923}, {1445.49151, -269.53724}, {1458.82158, -272.54374},
        {1472.1481, -275.56099}, {1485.46044, -278.62127}, {1498.74795, -281.75685}, {1512, -285},
        };
        int32 I = 1;
        while (I + 1 < UE_ARRAY_COUNT(Points) && Points[I].X < Distance) ++I;
        const FVector2D& A = Points[I-1];
        const FVector2D& B = Points[I];
        return FMath::Lerp(A.Y, B.Y, (Distance-A.X)/(B.X-A.X));
    }

    struct FSample
    {
        double X, Y, Speed, ElapsedMS;
        bool bBusy;
    };

    enum class EStep { Spawn, Station, Door, Release, Enter, Settle, Drive, Stop, Finish };
    struct FDrive
    {
        TWeakObjectPtr<UWorld> World;
        TWeakObjectPtr<ASDBDrivableVehicle> Sedan;
        TArray<FSample> Samples;
        EStep Step = EStep::Spawn;
        double Deadline = 0, Next = 0, Last = 0, Moved = 0, Best = -50, Steer = 0;
        int32 Pedal = 0;
        FDelegateHandle Handle;

        void Quit(const TCHAR* Result)
        {
            FCoreDelegates::OnEndFrame.Remove(Handle);
            UE_LOG(LogTemp, Display, TEXT("P613 %s samples=%d"), Result, Samples.Num());
            FPlatformMisc::RequestExit(false);
        }

        void Tick()
        {
            UWorld* W = World.Get();
            const double Now = FPlatformTime::Seconds();
            if (!W || Now > Deadline)
            {
                UE_LOG(LogTemp, Error, TEXT("P613 timeout at stage %d"), int32(Step));
                Quit(TEXT("FAIL"));
                return;
            }
            ASDBPlayerController* PC = Cast<ASDBPlayerController>(W->GetFirstPlayerController());
            UWorldPartitionSubsystem* WP = W->GetSubsystem<UWorldPartitionSubsystem>();
            if (!PC || !PC->VehicleDriver || !WP || Now < Next) return;
            auto Cmd = [PC](const FString& Command) { PC->ConsoleCommand(Command, true); };
            ASDBDrivableVehicle* Car = Sedan.Get();
            if (Step >= EStep::Door && !Car) return Quit(TEXT("LOST_CAR"));
            switch (Step)
            {
            case EStep::Spawn:
                if (W->GetTimeSeconds() < 20 || !PC->GetPawn()) return;
                PC->GetPawn()->SetActorLocation(FVector(-2125,-1140,130),false,nullptr,ETeleportType::TeleportPhysics);
                Step = EStep::Station;
                Next = Now+3;
                break;
            case EStep::Station:
                if (!WP->IsAllStreamingCompleted() || !PC->GetPawn()) return;
                for (TActorIterator<ASDBDrivableVehicle> It(W); It; ++It)
                {
                    if (It->ActorHasTag(TEXT("SDB.Station.Sedan"))) { Car = *It; break; }
                }
                if (!Car) return Quit(TEXT("NO_SEDAN"));
                Sedan = Car;
                PC->GetPawn()->SetActorLocation(Car->GetActorTransform().TransformPosition(
                    Car->DriverDoor + FVector(0,-30,115)),false,nullptr,ETeleportType::TeleportPhysics);
                PC->SetControlRotation(FRotator(-5,Car->GetActorRotation().Yaw,0));
                Step = EStep::Door;
                Next = Now+1.2;
                break;
            case EStep::Door:
                Cmd(TEXT("Input.+key F"));
                Step = EStep::Release;
                break;
            case EStep::Release:
                Cmd(TEXT("Input.-key F"));
                Step = EStep::Enter;
                Deadline = Now+20;
                break;
            case EStep::Enter:
                if (PC->VehicleDriver->State != ESDBVehicleDriverState::Driving) return;
                if (PC->VehicleDriver->Vehicle.Get() != Car) return Quit(TEXT("WRONG_CAR"));
                Step = EStep::Settle;
                Next = Now+2;
                break;
            case EStep::Settle:
            {
                int32 Width = 0, Height = 0;
                PC->GetViewportSize(Width,Height);
                UE_LOG(LogTemp, Display, TEXT("P613 start viewport=%dx%d game=%.3f"), Width, Height, W->GetTimeSeconds());
                for (const TCHAR* Name : {TEXT("r.ScreenPercentage"), TEXT("r.AntiAliasingMethod"),
                    TEXT("r.DynamicRes.OperationMode"), TEXT("r.VSync"), TEXT("t.MaxFPS"), TEXT("sg.ViewDistanceQuality"),
                    TEXT("sg.AntiAliasingQuality"), TEXT("sg.ShadowQuality"), TEXT("sg.GlobalIlluminationQuality"),
                    TEXT("sg.ReflectionQuality"), TEXT("sg.PostProcessQuality"), TEXT("sg.TextureQuality"),
                    TEXT("sg.EffectsQuality"), TEXT("sg.FoliageQuality"), TEXT("sg.ShadingQuality"), TEXT("sg.LandscapeQuality"),
                    TEXT("p.Chaos.Solver.IslandGroups.ParallelMode"), TEXT("p.Chaos.AsyncPhysicsStateTask.TimeBudgetMS"),
                    TEXT("gc.TimeBetweenPurgingPendingKillObjects"), TEXT("r.Streaming.PoolSize")})
                {
                    if (IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(Name))
                        UE_LOG(LogTemp, Display, TEXT("P613 setting %s=%s"), Name, *V->GetString());
                }
                Samples.Reserve(8192);
                Cmd(TEXT("csvprofile start"));
                Step = EStep::Drive;
                Deadline = Now+120;
                Moved = Last = Now;
                break;
            }
            case EStep::Drive:
            {
                const FVector P = Car->GetActorLocation();
                const double S = -P.X*.01, Y = P.Y*.01, Speed = Car->GetVelocity().Size()*.036;
                Samples.Add(FSample{-S,Y,Speed,(Now-Last)*1000,!WP->IsAllStreamingCompleted()});
                Last = Now;
                if (Samples.Num()%600 == 1)
                    UE_LOG(LogTemp, Display, TEXT("P613 distance=%.2f speed=%.2f"), S, Speed);
                if (S > Best+1) { Best = S; Moved = Now; }
                if (Now-Moved > 5 || FMath::Abs(Y-Road(S))>6.2 || FMath::Abs(P.Z)>220)
                    return Quit(TEXT("OFF_ROUTE"));
                if (S >= 1250)
                {
                    Cmd(TEXT("csvprofile stop"));
                    Cmd(TEXT("Input.-key Gamepad_RightTriggerAxis"));
                    Cmd(TEXT("Input.-key Gamepad_LeftTriggerAxis"));
                    Cmd(TEXT("Input.-key Gamepad_LeftX"));
                    Cmd(TEXT("Input.+key SpaceBar"));
                    Step = EStep::Stop;
                    Deadline = Now+35;
                    Next = Now+1;
                    break;
                }
                const double Look = 9 + Speed*.26;
                const double Heading = FMath::RadiansToDegrees(FMath::Atan2(Road(S+Look)-Y,-Look));
                const double Delta = FRotator::NormalizeAxis(Heading-Car->GetActorRotation().Yaw);
                const double Gain = .045+.00055*FMath::Max(0.,Speed-80);
                const double Turn = FMath::Abs(Delta)>.65 ? FMath::Sign(Delta)*FMath::Min(1.,
                    FMath::RoundToDouble((.25+FMath::Abs(Delta)*Gain)*25)/25.) : 0.;
                if (Turn != Steer)
                {
                    Cmd(Turn ? FString::Printf(TEXT("Input.+key Gamepad_LeftX %.2f"),Turn) : FString(TEXT("Input.-key Gamepad_LeftX")));
                    Steer = Turn;
                }
                const int32 Wanted = Speed<100 ? 1 : (Speed>104 ? -1 : 0);
                if (Pedal != Wanted)
                {
                    if (Pedal==1) Cmd(TEXT("Input.-key Gamepad_RightTriggerAxis"));
                    if (Pedal==-1) Cmd(TEXT("Input.-key Gamepad_LeftTriggerAxis"));
                    if (Wanted==1) Cmd(TEXT("Input.+key Gamepad_RightTriggerAxis 1"));
                    if (Wanted==-1) Cmd(TEXT("Input.+key Gamepad_LeftTriggerAxis 1"));
                    Pedal = Wanted;
                }
                break;
            }
            case EStep::Stop:
            {
                if (Car->GetVelocity().Size()>40 || !WP->IsAllStreamingCompleted()) return;
                Cmd(TEXT("Input.-key SpaceBar"));
                int32 Vehicles=0, Citizens=0;
                for (TActorIterator<AActor> It(W); It; ++It)
                {
                    Vehicles += It->ActorHasTag(TEXT("SDB.Hanbit.TrafficCar"));
                    Citizens += It->ActorHasTag(TEXT("SDB.Hanbit.Citizen"));
                }
                UE_LOG(LogTemp, Display, TEXT("P613 traffic cars=%d citizens=%d"), Vehicles, Citizens);
                FString Route(TEXT("x,y,kmh,ms,busy\n"));
                for (const FSample& V : Samples)
                    Route += FString::Printf(TEXT("%.3f,%.3f,%.3f,%.5f,%d\n"),V.X,V.Y,V.Speed,V.ElapsedMS,int32(V.bBusy));
                if (!FFileHelper::SaveStringToFile(Route,*(FPaths::ProjectSavedDir()/TEXT("HanbitDrive.csv"))))
                    return Quit(TEXT("IO_FAIL"));
                Cmd(TEXT("Shot ShowUI"));
                Step = EStep::Finish;
                Next = Now+2;
                break;
            }
            case EStep::Finish:
                Quit(TEXT("PASS"));
                break;
            }
        }
    };

    static void Start(UWorld* World)
    {
        if (!World || !World->IsGameWorld() || World->GetNetMode()!=NM_Standalone ||
            World->GetPackage()->GetName()!=TEXT("/Game/Maps/L_SDB_HanbitOpenWorld") ||
            !FParse::Param(FCommandLine::Get(), TEXT("HanbitBenchmark"))) return;
        static FDrive Drive;
        if (Drive.Handle.IsValid()) return;
        Drive.World = World;
        Drive.Deadline = FPlatformTime::Seconds()+120;
        Drive.Handle = FCoreDelegates::OnEndFrame.AddRaw(&Drive, &FDrive::Tick);
        UE_LOG(LogTemp, Display, TEXT("P613 armed"));
    }

    static FAutoConsoleCommandWithWorld Command(TEXT("sdb.Hanbit.Benchmark"),
        TEXT("Run the packaged development drive when launched with -HanbitBenchmark."),
        FConsoleCommandWithWorldDelegate::CreateStatic(Start));
}
#endif

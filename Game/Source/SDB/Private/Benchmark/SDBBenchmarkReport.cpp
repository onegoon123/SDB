#include "Benchmark/SDBBenchmark.h"

#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/EngineVersion.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Player/SDBPlayerController.h"
#include "Serialization/JsonSerializer.h"
#include "UI/SDBSettings.h"

namespace SDBBench
{
FStats Summarize(TConstArrayView<FFrame> Frames)
{
    FStats Out;
    if (Frames.IsEmpty()) return Out;
    TArray<double> Times;
    Times.Reserve(Frames.Num());
    double TotalMS = 0;
    int32 GameCount = 0, RenderCount = 0, GPUCount = 0;
    for (const FFrame& Frame : Frames)
    {
        Times.Add(Frame.Ms);
        TotalMS += Frame.Ms;
        Out.Slow += Frame.Ms > 20.;
        if (Frame.Game > 0) { Out.Game += Frame.Game; ++GameCount; }
        if (Frame.Render > 0) { Out.Render += Frame.Render; ++RenderCount; }
        if (Frame.GPU > 0) { Out.GPU += Frame.GPU; ++GPUCount; }
    }
    Times.Sort(TGreater<double>());
    const int32 Count = FMath::DivideAndRoundUp(Times.Num(),100);
    double SlowMS = 0;
    for (int32 I = 0; I < Count; ++I) SlowMS += Times[I];
    Out.Frames = Frames.Num();
    Out.FPS = Out.Frames * 1000. / TotalMS;
    Out.Low = Count * 1000. / SlowMS;
    Out.Worst = Times[0];
    Out.Game /= FMath::Max(1,GameCount);
    Out.Render /= FMath::Max(1,RenderCount);
    Out.GPU /= FMath::Max(1,GPUCount);
    return Out;
}

static TSharedRef<FJsonObject> ToJson(const FStats& S)
{
    auto Obj = MakeShared<FJsonObject>();
    Obj->SetNumberField(TEXT("frames"),S.Frames);
    Obj->SetNumberField(TEXT("fps"),S.FPS);
    Obj->SetNumberField(TEXT("low1"),S.Low);
    Obj->SetNumberField(TEXT("worst_ms"),S.Worst);
    Obj->SetNumberField(TEXT("over_20ms"),S.Slow);
    if (S.Game > 0) Obj->SetNumberField(TEXT("game_ms"),S.Game);
    if (S.Render > 0) Obj->SetNumberField(TEXT("render_ms"),S.Render);
    if (S.GPU > 0) Obj->SetNumberField(TEXT("gpu_ms"),S.GPU);
    return Obj;
}
}

void USDBBenchmark::ReadSettings()
{
    PC->GetViewportSize(Output.X,Output.Y);
    Settings.Reset();
    auto Read = [this](const TCHAR* Key)
    {
        auto* Var = IConsoleManager::Get().FindConsoleVariable(Key);
        return Settings.Add(Key,Var ? Var->GetFloat() : -1.f);
    };
    SDBOptions::FValues Effective;
    for (int32 I = SDBOptions::Distance; I <= SDBOptions::Landscape; ++I)
        Effective.Data[I] = int32(Read(SDBOptions::Options[I].Key));
    for (auto* Key : {TEXT("r.AntiAliasingMethod"),TEXT("r.DynamicRes.OperationMode"),
            TEXT("r.SecondaryScreenPercentage.GameViewport"),TEXT("r.Streaming.PoolSize"),
            TEXT("r.Shadow.Virtual.ResolutionLodBiasDirectional"),TEXT("r.Shadow.Virtual.PCSS.SampleCountDirectional")})
        Read(Key);
    const double Scale = Read(TEXT("r.ScreenPercentage"));
    const double Limit = Read(TEXT("t.MaxFPS"));
    const double Sync = Read(TEXT("r.VSync"));
    GPUName = FPlatformMisc::GetPrimaryGPUBrand();
    const TCHAR* Presets[] = {TEXT("낮음"), TEXT("중간"), TEXT("높음"), TEXT("매우 높음")};
    const int32 Quality = Effective.Quality();
    Display = FString::Printf(TEXT("%s    /    %d × %d    /    %.0f%%    /    %s    /    VSync %s"),
        Quality >= 0 && Quality < UE_ARRAY_COUNT(Presets) ? Presets[Quality] : TEXT("사용자 설정"),
        Output.X, Output.Y, Scale, Limit > 0 ? *FString::Printf(TEXT("%.0f FPS"), Limit) : TEXT("제한 없음"),
        Sync > 0 ? TEXT("켜짐") : TEXT("꺼짐"));
}

bool USDBBenchmark::WriteReport()
{
    using namespace SDBBench;
    auto Report = MakeShared<FJsonObject>();
    Report->SetNumberField(TEXT("version"), Version);
    Report->SetStringField(TEXT("engine"), FEngineVersion::Current().ToString());
    Report->SetStringField(TEXT("utc"),FDateTime::UtcNow().ToIso8601());
    Report->SetStringField(TEXT("cpu"), FPlatformMisc::GetCPUBrand().TrimStartAndEnd());
    Report->SetStringField(TEXT("gpu"), GPUName);
    Report->SetBoolField(TEXT("editor"), WITH_EDITOR != 0);
    Report->SetBoolField(TEXT("batch"),bBatch);
    Report->SetBoolField(TEXT("soak"),bSoak);
    Report->SetBoolField(TEXT("offscreen"),FParse::Param(FCommandLine::Get(),TEXT("RenderOffscreen")));
    Report->SetBoolField(TEXT("audio"),PC->GetWorld()->GetAudioDeviceRaw() != nullptr);
    Report->SetStringField(TEXT("build"),LexToString(FApp::GetBuildConfiguration()));
    Report->SetNumberField(TEXT("width"), Output.X);
    Report->SetNumberField(TEXT("height"), Output.Y);
    auto Options = MakeShared<FJsonObject>();
    for (const auto& Entry : Settings) Options->SetNumberField(Entry.Key,Entry.Value);
    Report->SetObjectField(TEXT("settings"),Options);

    TArray<SDBBench::FFrame> All;
    FString CSV(TEXT("scene,frame_ms,game_ms,render_ms,gpu_ms\n"));
    for (int32 I = 0; I < UE_ARRAY_COUNT(Scenes); ++I)
    {
        SDBBench::FScene& Scene = Scenes[I];
        All.Append(Scene.Samples);
        Scene.Stats = Summarize(Scene.Samples);
        auto Row = ToJson(Scene.Stats);
        Row->SetNumberField(TEXT("traffic"),Scene.Traffic);
        Row->SetNumberField(TEXT("citizens"),Scene.Citizens);
        Row->SetNumberField(TEXT("patrols"),Scene.Cars);
        Row->SetNumberField(TEXT("officers"),Scene.Officers);
        Row->SetNumberField(TEXT("foot"),Scene.Foot);
        Report->SetObjectField(Keys[I], Row);
        for (const auto& Frame : Scene.Samples)
            CSV += FString::Printf(TEXT("%s,%.9f,%.6f,%.6f,%.6f\n"), Keys[I],Frame.Ms,Frame.Game,Frame.Render,Frame.GPU);
    }
    Total = Summarize(All);
    Report->SetObjectField(TEXT("total"), ToJson(Total));
    const FString Dir = FPaths::ProjectSavedDir()/TEXT("Benchmarks");
    const FString Base = Dir / (FDateTime::UtcNow().ToString(TEXT("%Y%m%d-%H%M%S-")) + FGuid::NewGuid().ToString().Left(8));
    FString Json;
    return IFileManager::Get().MakeDirectory(*Dir,true) &&
        FJsonSerializer::Serialize(Report,TJsonWriterFactory<>::Create(&Json)) &&
        FFileHelper::SaveStringToFile(CSV,*(Base+TEXT(".csv")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) &&
        FFileHelper::SaveStringToFile(Json,*(Base+TEXT(".json")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
}

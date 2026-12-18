#include "Missions/SDBMissionComponent.h"
#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Serialization/JsonSerializer.h"

namespace
{
using FObjectPtrJson = TSharedPtr<FJsonObject>;
using FValuesJson = TArray<TSharedPtr<FJsonValue>>;

FString ReadString(const FObjectPtrJson& Object, const TCHAR* Key)
{
    FString Result;
    Object->TryGetStringField(Key, Result);
    return Result;
}

bool Coordinates(const FValuesJson& Array, FVector& Result)
{
    return Array.Num() >= 3 && Array[0]->TryGetNumber(Result.X) && Array[1]->TryGetNumber(Result.Y)
        && Array[2]->TryGetNumber(Result.Z) && !Result.ContainsNaN();
}
}

bool FSDBMissionScript::Load(const FString& File)
{
    FString Raw;
    FObjectPtrJson Root;
    if (!FFileHelper::LoadFileToString(Raw, *File) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Raw), Root) || !Root) return false;
    int32 Version = 0;
    if (!Root->TryGetNumberField(TEXT("version"), Version) || Version != 1) return false;
    Title = ReadString(Root, TEXT("title"));
    Map = ReadString(Root, TEXT("map"));
    Vehicle = ReadString(Root, TEXT("vehicle"));
    Partner = ReadString(Root, TEXT("partner"));
    Walk = ReadString(Root, TEXT("walk"));
    Idle = ReadString(Root, TEXT("idle"));
    StartPartner = ReadString(Root, TEXT("startPartner"));
    const FObjectPtrJson *Club = nullptr, *Positions = nullptr;
    const FValuesJson *Origin = nullptr, *Absolute = nullptr, *Stages = nullptr;
    double Yaw = 0.;
    FVector Base;
    if (Title.IsEmpty() || Map.IsEmpty() || Partner.IsEmpty() || Vehicle.IsEmpty() ||
        !Root->TryGetObjectField(TEXT("club"), Club) || !(*Club)->TryGetNumberField(TEXT("yaw"), Yaw) ||
        !(*Club)->TryGetArrayField(TEXT("origin"), Origin) || !Coordinates(*Origin, Base) ||
        !Root->TryGetObjectField(TEXT("points"), Positions) || !Root->TryGetArrayField(TEXT("worldPoints"), Absolute) ||
        !Root->TryGetArrayField(TEXT("stages"), Stages) || Stages->IsEmpty()) return false;

    TSet<FString> WorldPoints;
    for (const auto& Name : *Absolute) WorldPoints.Add(Name->AsString());
    for (const auto& Pair : (*Positions)->Values)
    {
        const FValuesJson* Coords = nullptr;
        FVector Location;
        double Facing = 0.;
        if (!Pair.Value->TryGetArray(Coords) || Coords->Num() != 4 ||
            !Coordinates(*Coords, Location) || !(*Coords)[3]->TryGetNumber(Facing)) return false;
        const FString PointName(Pair.Key);
        if (!WorldPoints.Contains(PointName))
        {
            Location = Base + FRotator(0, Yaw, 0).RotateVector(Location * FVector(100, -100, 100));
            Facing += Yaw;
        }
        Points.Add(PointName, FTransform(FRotator(0, Facing, 0), Location));
    }
    if (!Points.Contains(StartPartner)) return false;

    using E = ESDBMissionAction;
    const TMap<FString, E> Kinds = {
        {TEXT("Scene"), E::Scene}, {TEXT("Board"), E::Board}, {TEXT("Drive"), E::Drive},
        {TEXT("Park"), E::Park}, {TEXT("Walk"), E::Walk}, {TEXT("Encounter"), E::Encounter}, {TEXT("Chase"), E::Chase},
        {TEXT("Ride"), E::Ride}
    };
    TSet<FName> Seen;
    FString ActiveCar;
    for (const auto& Entry : *Stages)
    {
        if (Entry->Type != EJson::Object) return false;
        auto Object = Entry->AsObject();
        auto& S = Steps.AddDefaulted_GetRef();
        S.Id = ReadString(Object, TEXT("id"));
        S.Point = ReadString(Object, TEXT("point"));
        S.Objective = ReadString(Object, TEXT("objective"));
        S.VehiclePoint = ReadString(Object, TEXT("vehiclePoint"));
        S.PartnerPoint = ReadString(Object, TEXT("partnerPoint"));
        S.Sequence = ReadString(Object, TEXT("sequence"));
        S.Checkpoint = ReadString(Object, TEXT("checkpoint"));
        Object->TryGetNumberField(TEXT("seconds"), S.Duration);
        Object->TryGetBoolField(TEXT("relativeCamera"), S.bRelativeCamera);
        Object->TryGetNumberField(TEXT("radius"), S.Radius);
        const E* Kind = Kinds.Find(ReadString(Object, TEXT("kind")));
        FName Name(*S.Id);
        if (!Kind || Name.IsNone() || Seen.Contains(Name) || S.Objective.IsEmpty() || !Points.Contains(S.Point) ||
            (!S.VehiclePoint.IsEmpty() && !Points.Contains(S.VehiclePoint)) ||
            (!S.PartnerPoint.IsEmpty() && !Points.Contains(S.PartnerPoint)) ||
            (!S.Checkpoint.IsEmpty() && !Points.Contains(S.Checkpoint))) return false;
        S.Action = *Kind;
        if (!S.Checkpoint.IsEmpty()) ActiveCar.Reset();
        if (!S.VehiclePoint.IsEmpty()) ActiveCar = S.VehiclePoint;
        if ((*Kind == E::Board && ActiveCar != S.Point) ||
            ((*Kind == E::Park || *Kind == E::Drive || *Kind == E::Chase) && ActiveCar.IsEmpty())) return false;
        // Ride begins on foot and reserves its own checkpoint-compatible vehicle.
        if (*Kind == E::Ride && (S.VehiclePoint.IsEmpty() || S.Radius < 300. ||
            (Steps.Num() > 1 && (Steps.Last(1).Action == E::Board || Steps.Last(1).Action == E::Drive ||
                                 Steps.Last(1).Action == E::Chase)))) return false;
        Seen.Add(Name);
        if (((*Kind == E::Walk || *Kind == E::Drive || *Kind == E::Park || *Kind == E::Chase) && S.Radius <= 0.) ||
            ((*Kind == E::Scene || *Kind == E::Chase) && S.Duration <= 0.)) return false;
        Object->TryGetStringArrayField(TEXT("spawns"), S.Spawns);
        if (*Kind == E::Encounter && S.Spawns.IsEmpty()) return false;
        for (const auto& Spawn : S.Spawns) if (!Points.Contains(Spawn)) return false;
        const FValuesJson* Lines = nullptr;
        if (!Object->HasField(TEXT("lines"))) continue;
        if (!Object->TryGetArrayField(TEXT("lines"), Lines)) return false;
        for (const auto& Line : *Lines)
        {
            if (Line->Type != EJson::Object) return false;
            auto Cue = Line->AsObject();
            auto& L = S.Lines.AddDefaulted_GetRef();
            L.Speaker = ReadString(Cue, TEXT("speaker"));
            L.Text = ReadString(Cue, TEXT("text"));
            L.Voice = ReadString(Cue, TEXT("voice"));
            if (L.Text.IsEmpty() || !Cue->TryGetNumberField(TEXT("at"), L.At) || L.At < 0. ||
                !Cue->TryGetNumberField(TEXT("seconds"), L.Duration) || L.Duration <= 0.) return false;
        }
        S.Lines.StableSort([](const FSDBMissionLine& A, const FSDBMissionLine& B){ return A.At < B.At; });
    }
    return Steps[0].Radius > 0. && !Steps[0].Checkpoint.IsEmpty();
}

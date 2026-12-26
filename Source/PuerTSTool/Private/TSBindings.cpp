#include "TSBindings.h"
#include <cstring>
#include "TSRuntime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/PackageName.h"

FString FTSBinding::Payload() const
{
    return Path + TEXT("\n") + Module + TEXT("\n") + Export + TEXT("\n") + FString::Join(Methods, TEXT("\n"));
}

//读取、解析和校验 build-bindings.cjs 生成的绑定清单
FString FTSBindings::File(bool Candidate) 
{
    if (Candidate)
        return FPaths::ProjectIntermediateDir() / TEXT("PuerTSTool/candidate.bin");
    return FPaths::ProjectContentDir() / TEXT("JavaScript/PuerTSTool/bindings.bin");
}

bool FTSBindings::Read(FString& Error, bool Candidate)
{
    const FString Path = File(Candidate);
    Error = FString::Printf(TEXT("Missing or malformed binding table: %s"), *Path);
    if (IFileManager::Get().FileSize(*Path) > 64 * 1024 * 1024)
        return false;
    TArray<uint8> Bytes;
    if (!FFileHelper::LoadFileToArray(Bytes, *Path) || Bytes.Num() > 64 * 1024 * 1024)
        return false;
    int32 Offset = 0;
    auto UInt = [&](uint32& V)
    {
        if (Bytes.Num() - Offset < 4)
            return false;
        const uint8* P = Bytes.GetData() + Offset;
        V = P[0] | (uint32(P[1]) << 8) | (uint32(P[2]) << 16) | (uint32(P[3]) << 24);
        Offset += 4;
        return true;
    };
    auto String = [&](FString& V)
    {
        uint32 Len = 0;
        if (!UInt(Len) || !Len || Len > 16384 || Len > uint32(Bytes.Num() - Offset))
            return false;
        const auto* Data = reinterpret_cast<const ANSICHAR*>(Bytes.GetData() + Offset);
        if (std::memchr(Data, 0, Len))
            return false;
        FUTF8ToTCHAR Converted(Data, Len);
        V = FString(Converted.Length(), Converted.Get());
        Offset += Len;
        return !V.Contains(TEXT("\n")) && !V.Contains(TEXT("\r")) && !V.Contains(TEXT("..")) &&
               !V.Contains(TEXT("\\")) && !V.Contains(TEXT(":"));
    };
    uint32 Magic = 0, Size = 0, Count = 0;
    if (!UInt(Magic) || Magic != 0x32535450 || !UInt(Size) || Size != uint32(Bytes.Num()) || !String(Version) ||
        !UInt(Count) || Count > 100000)
        return false;
    for (uint32 I = 0; I < Count; ++I)
    {
        FTSBinding Row;
        uint32 N = 0;
        if (!String(Row.Path) || !String(Row.Module) || !String(Row.Export) || !Row.Path.EndsWith(TEXT("_C")) ||
            Row.Path.Len() >= NAME_SIZE || !FPackageName::IsValidObjectPath(Row.Path) ||
            !Row.Module.StartsWith(TEXT("PuerTSTool/") + Version + TEXT("/")) || !Row.Module.EndsWith(TEXT(".js")) ||
            !UInt(N) || N > 4096)
            return false;
        for (uint32 J = 0; J < N; ++J)
        {
            FString Method;
            if (!String(Method) || Method.Len() >= NAME_SIZE || Row.Methods.Contains(Method))
                return false;
            uint32 Required = 0;
            FString Signature;
            if (!UInt(Required) || Required > 255 || !String(Signature))
                return false;
            Row.RequiredArgs.Add(int32(Required));
            Row.Signatures.Add(MoveTemp(Signature));
            Row.Methods.Add(MoveTemp(Method));
        }
        const FName Key(*Row.Path);
        if (Rows.Contains(Key))
            return false;
        Packages.Add(FName(*FPackageName::ObjectPathToPackageName(Row.Path)), Key);
        Rows.Add(Key, MoveTemp(Row));
    }
    if (Offset != Bytes.Num())
        return false;
    Error.Reset();
    return true;
}

bool FTSBinding::Validate(UClass* Class, FString& Error) const
{
    for (int32 I = 0; I < Methods.Num(); ++I)
    {
        const auto* Fn = Class->FindFunctionByName(FName(*Methods[I]));
        if (!Fn)
        {
            // Plain TS helpers are legal. A misspelled UE event is not.
            if (!Methods[I].StartsWith(TEXT("Receive")))
                continue;
        }
        else if (Fn->GetName().Equals(Methods[I], ESearchCase::CaseSensitive) &&
                 RequiredArgs[I] <= int32(Fn->NumParms) - (Fn->GetReturnProperty() ? 1 : 0))
            continue;
        Error = Path + TEXT(" invalid event name or required argument count: ") + Methods[I];
        return false;
    }
    return true;
}

bool TSRuntime::ValidateManifest(FString& Error, bool CheckAssets, bool Candidate)
{
    FTSBindings Table;
    if (!Table.Read(Error, Candidate))
        return false;
    for (const auto& Pair : Table.Rows)
    {
        const FTSBinding& Row = Pair.Value;
        if (auto* Class = FindObject<UClass>(nullptr, *Row.Path))
            if (!Row.Validate(Class, Error))
                return false;
        if (!FPaths::FileExists(FPaths::ProjectContentDir() / TEXT("JavaScript") / Row.Module) ||
            (CheckAssets && !FPackageName::DoesPackageExist(FPackageName::ObjectPathToPackageName(Row.Path))))
            Error += Row.Path + TEXT(" -> ") + Row.Module + TEXT("\n");
    }
    return Error.IsEmpty();
}

bool TSRuntime::HasBinding(const FString& ClassPath, const FString& Module)
{
    static FTSBindings Cache;
    static FDateTime Last;
    FDateTime Now = IFileManager::Get().GetTimeStamp(*FTSBindings::File());
    if (Last != Now)
    {
        Cache = {};
        FString Error;
        if (!Cache.Read(Error))
            return false;
        Last = Now;
    }
    const auto* Row = Cache.Rows.Find(FName(*ClassPath));
    return Row && Row->Module.EndsWith(TEXT("/") + Module + TEXT(".js"));
}

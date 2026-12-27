#include "TSRuntime.h"
#include "TSSubsystem.h"
#include "TSBindings.h"
#include "PuerTSToolLogChannels.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"

#include "JsEnvGroup.h"
#include "JSLogger.h"
#include "ScriptFileLoader.h"
#include "UObject/StrongObjectPtr.h"
#include "Misc/ConfigCacheIni.h"
#if WITH_EDITOR
#include "Editor.h"
#include "Settings/LevelEditorPlaySettings.h"
#else
#include "Engine/BlueprintGeneratedClass.h"
#include "UObject/UObjectHash.h"
#include "UObject/UObjectArray.h"
#endif

namespace
{
UGameInstance* ResolveInstance(UObject* Obj)
{
    if (!IsValid(Obj) || Obj->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
        return nullptr;
    if (UGameInstance* GI = Cast<UGameInstance>(Obj))
        return GI;
    if (UWorld* W = Obj->GetWorld())
        return W->GetGameInstance();
    return Obj->GetTypedOuter<UGameInstance>();
}

int32 SlotCount()
{
#if WITH_EDITOR
    if (GEditor && GEditor->IsPlayingSessionInEditor())
    {
        const auto Info = GEditor->GetPlayInEditorSessionInfo();
        const ULevelEditorPlaySettings* S = Info->OriginalRequestParams.EditorPlaySettings;
        if (!S)
            S = GetDefault<ULevelEditorPlaySettings>();
        bool Shared = false;
        S->GetRunUnderOneProcess(Shared);
        if (Shared)
        {
            EPlayNetMode Mode;
            int32 Num = 1, Reserve = 0;
            S->GetPlayNumberOfClients(Num);
            S->GetPlayNetMode(Mode);
            GConfig->GetInt(TEXT("PuerTSTool"), TEXT("ExtraPIESlots"), Reserve, GGameIni);
            return FMath::Max(1, Num) + (Mode == PIE_Client ? 1 : 0) + FMath::Clamp(Reserve, 0, 16);
        }
    }
#endif
    return 1;
}

struct FSlot
{
    TStrongObjectPtr<UTSRuntimeBridge> Bridge;
    bool Used = false;
};

int32 ClassDepth(const UClass* C)
{
    int32 Depth = 0;
    for (; C; C = C->GetSuperClass())
        ++Depth;
    return Depth;
}

class FTSSession
#if !WITH_EDITOR
    : public FUObjectArray::FUObjectCreateListener
#endif
{
    FTSBindings Table;
    TArray<FSlot> Slots;
    TUniquePtr<PUERTS_NAMESPACE::FJsEnv> Single;
    TUniquePtr<PUERTS_NAMESPACE::FJsEnvGroup> Group;
    TMap<TWeakObjectPtr<UWorld>, FDelegateHandle> SpawnHandles;
    TMap<TWeakObjectPtr<UClass>, FName> Installed;
    TSet<TWeakObjectPtr<UClass>> Unbound;
    TSet<FName> Compiling;
    FDelegateHandle WorldInit, WorldEnd, GC;
#if WITH_EDITOR
    FDelegateHandle EndLoad;
#else
    FDelegateHandle ClassLoaded;
    TArray<UClass*> MetaClasses;
    bool Listening = false;

    void OnUObjectArrayShutdown() override
    {
        if (Listening)
        {
            GUObjectArray.RemoveUObjectCreateListener(this);
            Listening = false;
        }
    }

    // AsyncLoading2 can invoke a package completion delegate before broadcasting
    // OnHotfixableAssetLoaded. A native factory may create its first widget or
    // component in that gap. Only inspect flags and the already loaded class:
    // the new UObject is not constructed or hashed yet. This listener runs
    // under the creation-listener lock. Never load assets or run business
    // modules here. Busy suppresses callbacks from Mixin's own UFunctions.
    void NotifyUObjectCreated(const UObjectBase* Object, int32) override
    {
        if (!IsInGameThread() || Busy || Faulted || IsGarbageCollecting() ||
            (Object->GetFlags() & (RF_ClassDefaultObject | RF_ArchetypeObject | RF_NeedLoad)) != 0)
            return;
        UClass* C = Object->GetClass();
        if (!C || C->HasAnyClassFlags(CLASS_Native) || Installed.Contains(C) || Unbound.Contains(C))
            return;
        if (Table.Packages.Contains(C->GetOutermost()->GetFName()))
            Ensure(C);
    }

#endif
    bool Busy = false;
    bool Faulted = false;
    uint64 Generation = 0;

    int32 Select(UObject* Object) const
    {
        auto* GI = ResolveInstance(Object);
        if (GI)
            for (int32 I = 0; I < Slots.Num(); ++I)
                if (Slots[I].Bridge->Owner.Get() == GI)
                    return I;
        // Puerts maps invalid indices to zero. The JS entry verifies ownership again.
        return 0;
    }

    bool All(const TCHAR* Cmd, UClass* Class = nullptr, const FString& Data = {})
    {
        bool Ok = true;
        for (FSlot& Slot : Slots)
            if (!Slot.Bridge->Send(Cmd, Class, Data))
                Ok = false;
        return Ok;
    }

    void Watch(UWorld* World)
    {
        if (!World || !World->IsGameWorld() || SpawnHandles.Contains(World))
            return;
        SpawnHandles.Add(World, World->AddOnActorPreSpawnInitialization(FOnActorSpawned::FDelegate::CreateLambda(
                                    [this](AActor* Actor) { Ensure(Actor->GetClass()); })));
    }

    void Forget(UWorld* World)
    {
        if (const auto* H = SpawnHandles.Find(World))
            World->RemoveOnActorPreSpawnInitialization(*H);
        SpawnHandles.Remove(World);
    }

    void Sweep()
    {
        if (Busy)
            return;
        TGuardValue<bool> Lock(Busy, true);
        for (auto It = Installed.CreateIterator(); It; ++It)
            if (!It.Key().IsValid())
            {
                All(TEXT("drop"), nullptr, It.Value().ToString());
                It.RemoveCurrent();
            }
        for (auto It = Unbound.CreateIterator(); It; ++It)
            if (!It->IsValid())
                It.RemoveCurrent();
    }

    bool Scan()
    {
        bool Ok = true;
        for (auto& Pair : Table.Rows)
            if (UClass* C = FindObject<UClass>(nullptr, *Pair.Value.Path))
                if (!Ensure(C))
                    Ok = false;
        return Ok;
    }

    bool ResetBindings()
    {
        TGuardValue<bool> Lock(Busy, true);
        bool Ok = true;
        TArray<TWeakObjectPtr<UClass>> Classes;
        Installed.GetKeys(Classes);
        Classes.Sort([](const auto& A, const auto& B) { return ClassDepth(A.Get()) > ClassDepth(B.Get()); });
        for (const auto& Weak : Classes)
        {
            FName Key = Installed.FindChecked(Weak);
            if (!All(Weak.IsValid() ? TEXT("remove") : TEXT("drop"), Weak.Get(), Key.ToString()))
                Ok = false;
        }
        Installed.Empty();
        Unbound.Empty();
        return Ok;
    }

  public:
    bool Start()
    {
        FString Error;
        if (!Table.Read(Error))
        {
            UE_LOG(LogPuerTSTool, Error, TEXT("%s"), *Error);
            return false;
        }
        const int32 Count = SlotCount();
        int32 Port = -Count - 1;
        bool Wait = false;
#if !UE_BUILD_SHIPPING
        FConfigFile Config;
        FConfigCacheIni::LoadLocalIniFile(Config, TEXT("Puerts"), true);
        const TCHAR* Section = TEXT("/Script/Puerts.PuertsSetting");
        bool Debug = false;
        Config.GetBool(Section, TEXT("DebugEnable"), Debug);
        if (Debug)
        {
            Port = 8080;
            Config.GetInt(Section, TEXT("DebugPort"), Port);
            Config.GetBool(Section, TEXT("WaitDebugger"), Wait);
        }
#endif
        auto Loader = std::make_shared<PUERTS_NAMESPACE::FDefaultScriptFileLoader>();
        auto Logger = std::make_shared<PUERTS_NAMESPACE::FDefaultLogger>();
        if (Count == 1)
            Single = MakeUnique<PUERTS_NAMESPACE::FJsEnv>(Loader, Logger, Port);
        else//多pie分发
        {
            Group = MakeUnique<PUERTS_NAMESPACE::FJsEnvGroup>(Count, Loader, Logger, Port);
            Group->SetJsEnvSelector([this](UObject* Obj, int) { return Select(Obj); });
        }
        for (int32 I = 0; I < Count; ++I)
        {
            FSlot& Slot = Slots.AddDefaulted_GetRef();
            Slot.Bridge.Reset(NewObject<UTSRuntimeBridge>(GetTransientPackage()));
            auto* Env = Group ? Group->Get(I).get() : Single->GetScriptEnv();
            if (Wait && I == 0)
                Env->WaitDebugger(0);
            Env->Start(TEXT("PuerTSTool/boot.js"), {{TEXT("Bridge"), Slot.Bridge.Get()}});
            if (!Slot.Bridge->Send(TEXT("init"), nullptr, FString::FromInt(I)))
                return false;
        }
        UE_LOG(LogPuerTSTool, Display, TEXT("Session slots=%d bindings=%d"), Count, Table.Rows.Num());
        WorldInit = FWorldDelegates::OnPostWorldInitialization.AddLambda(
            [this](UWorld* W, const UWorld::InitializationValues)
            {
                Watch(W);
#if !WITH_EDITOR
                // Placed actors bypass the spawn hook. Include maps loaded after GameInstance::Init.
                if (W && W->IsGameWorld() && !Busy)
                    Scan();
#endif
            });
        WorldEnd = FWorldDelegates::OnWorldCleanup.AddLambda([this](UWorld* W, bool, bool) { Forget(W); });
        GC = FCoreUObjectDelegates::GetPostGarbageCollect().AddRaw(this, &FTSSession::Sweep);
#if WITH_EDITOR
        EndLoad = FCoreUObjectDelegates::OnEndLoadPackage.AddLambda(
            [this](const FEndLoadPackageContext& C)
            {
                if (!IsInGameThread() || Busy)
                    return;
                for (auto* P : C.LoadedPackages)
                {
                    if (!P)
                        continue;
                    const FName Key = P->GetFName();
                    for (auto It = Table.Packages.CreateConstKeyIterator(Key); It; ++It)
                        if (auto* Cl = FindObject<UClass>(nullptr, *Table.Rows.FindChecked(It.Value()).Path))
                            Ensure(Cl);
                }
            });
#else
        // UE 5.9 matches exact metaclasses only. Never retain a game blueprint class here.
        GetDerivedClasses(UBlueprintGeneratedClass::StaticClass(), MetaClasses, true);
        MetaClasses.RemoveAll([](UClass* C) { return !C->HasAnyClassFlags(CLASS_Native); });
        MetaClasses.Add(UBlueprintGeneratedClass::StaticClass());
        for (UClass* C : MetaClasses)
            FCoreUObjectDelegates::RegisterHotfixableAssetClass(C);
        ClassLoaded = FCoreUObjectDelegates::OnHotfixableAssetLoaded.AddLambda([this](UObject* Asset)
        {
            if (!IsInGameThread() || Busy || !IsValid(Asset))
                return;
            auto* C = Cast<UBlueprintGeneratedClass>(Asset);
            if (C && Table.Packages.Contains(C->GetOutermost()->GetFName()))
                Ensure(C);
        });
        GUObjectArray.AddUObjectCreateListener(this);
        Listening = true;
#endif
        for (auto& C : GEngine->GetWorldContexts())
            Watch(C.World());
        return true;
    }

    ~FTSSession()
    {
#if WITH_EDITOR
        FCoreUObjectDelegates::OnEndLoadPackage.Remove(EndLoad);
#else
        OnUObjectArrayShutdown();
        FCoreUObjectDelegates::OnHotfixableAssetLoaded.Remove(ClassLoaded);
        for (UClass* C : MetaClasses)
            FCoreUObjectDelegates::UnregisterHotfixableAssetClass(C);
#endif
        FWorldDelegates::OnPostWorldInitialization.Remove(WorldInit);
        FWorldDelegates::OnWorldCleanup.Remove(WorldEnd);
        FCoreUObjectDelegates::GetPostGarbageCollect().Remove(GC);
        for (auto& Pair : SpawnHandles)
            if (Pair.Key.IsValid())
                Pair.Key->RemoveOnActorPreSpawnInitialization(Pair.Value);
        for (auto& Slot : Slots)
            Slot.Bridge->Control.Unbind();
        Group.Reset();
        Single.Reset();
    }

    void Attach(UGameInstance* GI)
    {
        for (int32 I = 0; I < Slots.Num(); ++I)
        {
            auto& S = Slots[I];
            if (S.Used)
                continue;
            S.Used = true;
            S.Bridge->Owner = GI;
            Watch(GI->GetWorld());
            Scan();
            UE_LOG(LogPuerTSTool, Display, TEXT("Attached %s slot %d"), *GI->GetName(), I);
            return;
        }
        UE_LOG(LogPuerTSTool, Error, TEXT("No free VM for %s. Configure ExtraPIESlots before starting PIE."),
               *GI->GetName());
    }

    bool Detach(UGameInstance* GI)
    {
        for (int32 I = 0; I < Slots.Num(); ++I)
        {
            auto& S = Slots[I];
            if (S.Bridge->Owner.Get() == GI)
            {
                S.Bridge->Owner.Reset();
                if (!S.Bridge->Send(TEXT("retire")))
                    UE_LOG(LogPuerTSTool, Error, TEXT("Failed to retire slot %d"), I);
                if (Group)
                    Group->Get(I)->LowMemoryNotification();
                UE_LOG(LogPuerTSTool, Display, TEXT("Retired slot %d"), I);
                break;
            }
        }
        return Slots.ContainsByPredicate([](const FSlot& S) { return S.Bridge->Owner.IsValid(); });
    }
    
    // 蓝图加载的操作
    bool Ensure(UClass* C)
    {
        if (!IsInGameThread() || !IsValid(C) || Faulted)
            return false;
        
        //是否已经绑定
        if (Installed.Contains(C) || Unbound.Contains(C) || C->HasAnyClassFlags(CLASS_Native))
            return true;
        
        if (Busy || C->HasAnyClassFlags(CLASS_NewerVersionExists) || C->HasAnyFlags(RF_NeedLoad | RF_NeedPostLoad) ||
            C->HasAnyInternalFlags(EInternalObjectFlags::Async | EInternalObjectFlags_AsyncLoading) ||
            !C->GetDefaultObject(false) || C->GetDefaultObject(false)->HasAnyFlags(RF_NeedInitialization))
            return false;
        
        //父类是否已经绑定
        if (C->GetSuperClass() && !Ensure(C->GetSuperClass()))
            return false;
        const FName Key(*C->GetPathName());
        
        if (Compiling.Contains(Key))
            return false;
        //查询 TSBindings
        const FTSBinding* Row = Table.Rows.Find(Key);
        
        if (!Row || Row->Methods.IsEmpty())
        {
            Unbound.Add(C);
            return true;
        }
        TGuardValue<bool> Lock(Busy, true);
        FString Error;
        //校验蓝图方法
        if (!Row->Validate(C, Error))
        {
            UE_LOG(LogPuerTSTool, Error, TEXT("%s"), *Error);
            return false;
        }
        
        ///通知所有 VM 执行 install
        if (!All(TEXT("install"), C, Row->Payload()))
        {
            if (!All(TEXT("remove"), C, Row->Path))
                Faulted = true;
            UE_LOG(LogPuerTSTool, Error, TEXT("Failed to bind %s"), *Row->Path);
            return false;
        }
        Installed.Add(C, Key);
        UE_LOG(LogPuerTSTool, Display, TEXT("Bound %s generation %llu"), *Row->Path, Generation);
        return true;
    }

    // A Blueprint compile can reuse both UClass and UFunction addresses.
    // Remove children before their parents and only reinstall after the batch.
    void Freeze(UClass* Base)
    {
        if (!Base || Busy)
            return;
        TGuardValue<bool> Lock(Busy, true);
        TArray<UClass*> Targets;
        for (auto& Pair : Installed)
            if (Pair.Key.IsValid() && Pair.Key->IsChildOf(Base))
                Targets.Add(Pair.Key.Get());
        Targets.Sort([](const UClass& A, const UClass& B) { return ClassDepth(&A) > ClassDepth(&B); });
        for (UClass* C : Targets)
        {
            auto Key = Installed.FindChecked(C);
            Compiling.Add(Key);
            if (!All(TEXT("remove"), C, Key.ToString()))
                Faulted = true;
            Installed.Remove(C);
        }
    }

    void Thaw()
    {
        if (!Compiling.Num())
            return;
        ++Generation;
        Compiling.Empty();
        Unbound.Empty();
        Scan();
    }

    bool Reload(bool FromCandidate = false);
};

TUniquePtr<FTSSession> Session;
bool BuildReady = true;
} // namespace

bool UTSRuntimeBridge::Owns(UObject* Object) const
{
    return Owner.IsValid() && Owner.Get() == ResolveInstance(Object);
}

bool UTSRuntimeBridge::Send(const FString& Op, UClass* Target, const FString& Data)
{
    if (!Control.IsBound() || bSending)
        return false;
    TGuardValue<bool> Lock(bSending, true);
    bAccepted = false;
    Control.Execute(Op, Target, Data);
    return bAccepted;
}

void TSRuntime::Attach(UGameInstance* GI)
{
    if (!Session)
    {
        if (!BuildReady || !FPaths::FileExists(FTSBindings::File()))
        {
            UE_LOG(LogPuerTSTool, Warning,
                   TEXT("No valid TS bindings. Run Scripts/build-bindings.cjs before launching."));
            return;
        }
        Session = MakeUnique<FTSSession>();
        if (!Session->Start())
        {
            BuildReady = false;
            UE_LOG(LogPuerTSTool, Error, TEXT("Script session initialization failed"));
            Session.Reset();
            return;
        }
    }
    Session->Attach(GI);
}

void TSRuntime::Detach(UGameInstance* GI)
{
    if (Session && !Session->Detach(GI))
        Session.Reset();
}

bool TSRuntime::Ensure(UClass* C)
{
    return IsValid(C) && Session && Session->Ensure(C);
}
bool TSRuntime::Reload()
{
    return Session && Session->Reload();
}
bool TSRuntime::ApplyCandidate(FString& Error)
{
    if (!Session || !ValidateManifest(Error, true, true) || !Session->Reload(true))
        return false;
    if (IFileManager::Get().Move(*FTSBindings::File(), *FTSBindings::File(true), true))
        return true;
    Error = TEXT("Failed to publish bindings.bin after VM update");
    if (!Session->Reload())
        Error += TEXT(" and could not restore previous version");
    return false;
}
void TSRuntime::SetBuildReady(bool Ready)
{
    BuildReady = Ready;
}
void TSRuntime::BeforeCompile(UClass* Base)
{
    if (Session)
        Session->Freeze(Base);
}
void TSRuntime::AfterCompile()
{
    if (Session)
        Session->Thaw();
}
void TSRuntime::Shutdown()
{
    Session.Reset();
}

bool FTSSession::Reload(bool FromCandidate)
{
    if (Busy || Faulted || Compiling.Num())
        return false;
    FTSBindings Candidate;
    FString Error;
    if (!Candidate.Read(Error, FromCandidate))
    {
        UE_LOG(LogPuerTSTool, Error, TEXT("%s"), *Error);
        return false;
    }
    if (Candidate.Version == Table.Version)
        return true;
    Sweep();
    bool Structural = Table.Rows.Num() != Candidate.Rows.Num();
    for (const auto& Pair : Table.Rows)
    {
        auto* New = Candidate.Rows.Find(Pair.Key);
        if (!New || New->Methods != Pair.Value.Methods || New->Signatures != Pair.Value.Signatures ||
            New->Export != Pair.Value.Export)
            Structural = true;
    }
    {
        TGuardValue<bool> Lock(Busy, true);
        for (const auto& Pair : Installed)
        {
            const auto* New = Candidate.Rows.Find(Pair.Value);
            if (New && !All(TEXT("stage"), Pair.Key.Get(), New->Payload()))
            {
                All(TEXT("abort"));
                return false;
            }
        }
        if (!Structural)
        {
            if (!All(TEXT("commit")))
            {
                All(TEXT("abort"));
                return false;
            }
            All(TEXT("finish"));
            Table = MoveTemp(Candidate);
            ++Generation;
            return true;
        }
        All(TEXT("abort"));
    }
    if (!ResetBindings())
    {
        Faulted = true;
        return false;
    }
    Swap(Table, Candidate);
    ++Generation;
    if (Scan())
        return true;
    if (!ResetBindings())
    {
        Faulted = true;
        return false;
    }
    Swap(Table, Candidate);
    if (!Scan())
        Faulted = true;
    return false;
}

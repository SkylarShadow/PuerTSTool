#include "AutoMixinUtils.h"
#include "PuerTSToolSettings.h"
#include "PuerTSToolLogChannels.h"
#include "TSRuntime.h"
#include "TSSubsystem.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "DirectoryWatcherModule.h"
#include "IDirectoryWatcher.h"
#include "Interfaces/IPluginManager.h"
#include "Containers/Ticker.h"
#include "HAL/PlatformProcess.h"
#include "Misc/Paths.h"

namespace AutoMixinUtils
{
FString GetTypeScriptRootPath()
{
    return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / UPuerTSToolSettings::Get()->TypeScriptDir);
}

bool TryBuildTsPathInfo(const UBlueprint* Blueprint, FTsPathInfo& Out)
{
    if (!Blueprint)
        return false;
    FString Package = Blueprint->GetOutermost()->GetName();
    if (Package.StartsWith(TEXT("/Engine/")) || Package.StartsWith(TEXT("/Temp/")))
        return false;
    if (!Package.RemoveFromStart(TEXT("/Game/")))
        Package.RemoveFromStart(TEXT("/"));
    Out.ImportPath = Package;
    Out.TsFilePath = GetTypeScriptRootPath() / (Package + TEXT(".ts"));
    return !Package.IsEmpty();
}

static FDelegateHandle Changes, PrePIE, PreCompile, PostCompile;
static FTSTicker::FDelegateHandle Tick;
static FString Watched;
static double Due = 0;
static FProcHandle Worker;

static FString Args()
{
    const auto Script =
        IPluginManager::Get().FindPlugin(TEXT("PuerTSTool"))->GetBaseDir() / TEXT("Scripts/build-bindings.cjs");
    return FString::Printf(TEXT("\"%s\" \"%s\" \"%s\""), *FPaths::ConvertRelativePathToFull(Script),
                           *FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT(".")),
                           *GetTypeScriptRootPath());
}

static void Drain()
{
    if (!Worker.IsValid())
        return;
    FPlatformProcess::WaitForProc(Worker);
    FPlatformProcess::CloseProc(Worker);
}

bool Build(FString& Error)
{
    Drain();
    Due = 0;
    FString StdOut, StdErr;
    int32 Code = -1;
    if (!FPlatformProcess::ExecProcess(TEXT("node"), *Args(), &Code, &StdOut, &StdErr) || Code != 0)
    {
        Error = TEXT("TypeScript build failed. Check Node.js and project typescript.\n") + StdErr + StdOut;
        UE_LOG(LogPuerTSToolEditor, Error, TEXT("%s"), *Error);
        return false;
    }
    if (!TSRuntime::ValidateManifest(Error, true))
    {
        UE_LOG(LogPuerTSToolEditor, Error, TEXT("%s"), *Error);
        return false;
    }
    UE_LOG(LogPuerTSToolEditor, Display, TEXT("%s"), *StdOut);
    return true;
}

void StartWatching()
{
    Watched = GetTypeScriptRootPath();
    PrePIE = FEditorDelegates::PreBeginPIE.AddLambda(
        [](bool)
        {
            FString Error;
            TSRuntime::SetBuildReady(Build(Error));
        });
    PreCompile = GEditor->OnBlueprintPreCompile().AddLambda(
        [](UBlueprint* BP)
        {
            if (BP)
                TSRuntime::BeforeCompile(BP->GeneratedClass);
        });
    PostCompile = GEditor->OnBlueprintCompiled().AddLambda([]() { TSRuntime::AfterCompile(); });
    auto* Watcher = FModuleManager::LoadModuleChecked<FDirectoryWatcherModule>("DirectoryWatcher").Get();
    Watcher->RegisterDirectoryChangedCallback_Handle(
        Watched,
        IDirectoryWatcher::FDirectoryChanged::CreateLambda(
            [](const TArray<FFileChangeData>& Files)
            {
                if (GEditor && GEditor->PlayWorld &&
                    Files.ContainsByPredicate(
                        [](const FFileChangeData& F)
                        { return F.Filename.EndsWith(TEXT(".ts")) && !F.Filename.EndsWith(TEXT(".d.ts")); }))
                    Due = FPlatformTime::Seconds() + 0.35;
            }),
        Changes);
    Tick = FTSTicker::GetCoreTicker().AddTicker(
        FTickerDelegate::CreateLambda(
            [](float)
            {
                if (Worker.IsValid() && !FPlatformProcess::IsProcRunning(Worker))
                {
                    int32 Code = -1;
                    FPlatformProcess::GetProcReturnCode(Worker, &Code);
                    Drain();
                    if (GEditor && GEditor->PlayWorld && !Due)
                    {
                        FString Error;
                        if (Code || !TSRuntime::ApplyCandidate(Error))
                        {
                            UE_LOG(LogPuerTSToolEditor, Error, TEXT("TS reload rejected (%d) %s"), Code, *Error);
                        }
                        else
                            UE_LOG(LogPuerTSToolEditor, Display, TEXT("TS reload complete"));
                    }
                }
                if (!Worker.IsValid() && Due && FPlatformTime::Seconds() >= Due)
                {
                    Due = 0;
                    if (GEditor && GEditor->PlayWorld)
                    {
                        uint32 PID = 0;
                        Worker = FPlatformProcess::CreateProc(TEXT("node"), *(Args() + TEXT(" --candidate")), false,
                                                              true, true, &PID, 0, nullptr, nullptr);
                        if (!Worker.IsValid())
                            UE_LOG(LogPuerTSToolEditor, Error, TEXT("Unable to start Node.js"));
                    }
                }
                return true;
            }),
        0.15f);
}

void StopWatching()
{
    FTSTicker::GetCoreTicker().RemoveTicker(Tick);
    FEditorDelegates::PreBeginPIE.Remove(PrePIE);
    if (GEditor)
    {
        GEditor->OnBlueprintPreCompile().Remove(PreCompile);
        GEditor->OnBlueprintCompiled().Remove(PostCompile);
    }
    if (auto* Mod = FModuleManager::GetModulePtr<FDirectoryWatcherModule>("DirectoryWatcher"))
        if (Changes.IsValid())
            Mod->Get()->UnregisterDirectoryChangedCallback_Handle(Watched, Changes);
    Drain();
    Due = 0;
}
} // namespace AutoMixinUtils

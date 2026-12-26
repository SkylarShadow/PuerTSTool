#pragma once
#include "CoreMinimal.h"
class UBlueprint;
namespace AutoMixinUtils
{
struct FTsPathInfo
{
    FString TsFilePath;
    FString ImportPath;
};
bool TryBuildTsPathInfo(const UBlueprint* Blueprint, FTsPathInfo& OutInfo);
FString GetTypeScriptRootPath();
bool Build(FString& Error);
void StartWatching();
void StopWatching();
} // namespace AutoMixinUtils

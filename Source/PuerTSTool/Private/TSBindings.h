#pragma once
#include "CoreMinimal.h"

///单个蓝图的绑定信息
struct FTSBinding
{
    FString Path, Module, Export;
    TArray<FString> Methods, Signatures;
    TArray<int32> RequiredArgs;
    bool Validate(UClass* Class, FString& Error) const;
    FString Payload() const;
};

//整个工程的绑定清单
struct FTSBindings
{
    TMap<FName, FTSBinding> Rows;//根据蓝图类路径快速查找绑定信息
    TMultiMap<FName, FName> Packages;
    FString Version;
    bool Read(FString& Error, bool Candidate = false);
    static FString File(bool Candidate = false);
};

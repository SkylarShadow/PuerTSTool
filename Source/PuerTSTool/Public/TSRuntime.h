#pragma once
#include "CoreMinimal.h"
class UGameInstance;

namespace TSRuntime
{
void Attach(UGameInstance* GI);// GameInstance 初始化
void Detach(UGameInstance* GI);//GameInstance 退出
bool Ensure(UClass* C);//确保bp已mixin
bool Reload(); //重新加载绑定清单
PUERTSTOOL_API void SetBuildReady(bool Ready); //编辑器通知构建结果
PUERTSTOOL_API void BeforeCompile(UClass* Base); //蓝图重新编译前
PUERTSTOOL_API void AfterCompile(); //蓝图重新编译后
PUERTSTOOL_API void Shutdown();
PUERTSTOOL_API bool ValidateManifest(FString& Error, bool CheckAssets, bool Candidate = false);
PUERTSTOOL_API bool ApplyCandidate(FString& Error);
PUERTSTOOL_API bool HasBinding(const FString& ClassPath, const FString& Module);
} // namespace TSRuntime

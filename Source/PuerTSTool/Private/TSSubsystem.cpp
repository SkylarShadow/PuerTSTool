#include "TSSubsystem.h"
#include "TSRuntime.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/GameInstance.h"

void UTSSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    TSRuntime::Attach(GetGameInstance());
}

void UTSSubsystem::Deinitialize()
{
    TSRuntime::Detach(GetGameInstance());
    Super::Deinitialize();
}

UTSSubsystem* UTSSubsystem::Get(const UObject* Context)
{
    auto* GI = UGameplayStatics::GetGameInstance(Context);
    return GI ? GI->GetSubsystem<UTSSubsystem>() : nullptr;
}

bool UTSSubsystem::EnsureBound(UClass* C)
{
    return TSRuntime::Ensure(C);
}
bool UTSSubsystem::ReloadBindings()
{
    return TSRuntime::Reload();
}
bool UTSSubsystem::IsDS() const
{
    return GetGameInstance()->IsDedicatedServerInstance();
}
FText UTSSubsystem::FormatText(const FText& Format, const TArray<FText>& Arguments)
{
    FFormatOrderedArguments Args;
    for (const FText& A : Arguments)
        Args.Add(A);
    return FText::Format(Format, Args);
}

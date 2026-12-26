#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "TSSubsystem.generated.h"

DECLARE_DYNAMIC_DELEGATE_ThreeParams(FTSControl, FString, Operation, UClass*, Target, FString, Payload);

// Only this transient bridge is passed to argv. It never owns a PIE world.
UCLASS(Transient)
class PUERTSTOOL_API UTSRuntimeBridge final : public UObject
{
    GENERATED_BODY()
public:
    UPROPERTY(BlueprintReadOnly, Category="PuerTSTool")
    FTSControl Control;

    UFUNCTION(BlueprintPure, Category="PuerTSTool")
    bool Owns(UObject* Object) const;

    UFUNCTION(BlueprintCallable, Category="PuerTSTool")
    void Acknowledge(bool Success) { bAccepted = Success; }

    bool Send(const FString& Operation, UClass* Target = nullptr, const FString& Payload = FString());
    TWeakObjectPtr<UGameInstance> Owner;
    bool bAccepted = false;
    bool bSending = false;
};

UCLASS()
class PUERTSTOOL_API UTSSubsystem final : public UGameInstanceSubsystem
{
    GENERATED_BODY()
public:
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;

    UFUNCTION(BlueprintPure, Category="PuerTSTool", meta=(WorldContext="Context"))
    static UTSSubsystem* Get(const UObject* Context);

    // Call before CreateWidget / NewObject when consuming a freshly loaded class.
    UFUNCTION(BlueprintCallable, Category="PuerTSTool")
    static bool EnsureBound(UClass* Target);

    UFUNCTION(BlueprintCallable, Category="PuerTSTool")
    static bool ReloadBindings();

    UFUNCTION(BlueprintPure, Category="PuerTSTool")
    bool IsDS() const;

    UFUNCTION(BlueprintPure, Category="PuerTSTool")
    static FText FormatText(const FText& Format, const TArray<FText>& Arguments);
};

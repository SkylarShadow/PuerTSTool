#include "PuerTSTool.h"
#include "TSRuntime.h"

#define LOCTEXT_NAMESPACE "FPuerTSToolModule"

void FPuerTSToolModule::StartupModule()
{
}

void FPuerTSToolModule::ShutdownModule()
{
    TSRuntime::Shutdown();
}

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FPuerTSToolModule, PuerTSTool)

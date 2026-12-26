// Copyright Epic Games, Inc. All Rights Reserved.

#include "PuerTSToolEditor.h"
#include "AutoMixin/AutoMixinUtils.h"

#include "ISettingsModule.h"
#include "PuerTSToolSettings.h"
#include "AutoMixin/AutoMixinBPToolBar.h"
#include "AutoMixin/AutoMixinCMToolBar.h"
#include "Bridge/PuerTSBridgeServer.h"
#include "PuerTSToolStyle.h"
#include "PuerTSToolCommands.h"
#include "Interfaces/IPluginManager.h"
#include "PuerTSToolLogChannels.h"


#define LOCTEXT_NAMESPACE "FPuerTSToolEditorModule"



TSharedPtr<FSlateStyleSet> FPuerTSToolEditorModule::StyleSet = nullptr;


FPuerTSToolEditorModule::~FPuerTSToolEditorModule() = default;


void FPuerTSToolEditorModule::StartupModule()
{

    if (IsRunningCommandlet())
    {
        if (IsRunningCookCommandlet())
        {
            FString Error;
            AutoMixinUtils::Build(Error);
        }
        return;
    }
    FPuerTSToolStyle::Initialize();
	FPuerTSToolStyle::ReloadTextures();
	FPuerTSToolCommands::Register();

	RegisterSettings();
	
	DeployPuerTSFramework();

	
	FCoreDelegates::GetOnPostEngineInit().AddRaw(this,&FPuerTSToolEditorModule::OnPostEngineInit);
	
	AutoMixinBPToolBar = MakeShared<FAutoMixinBPToolBar>();
	AutoMixinCMToolBar = MakeShared<FAutoMixinCMToolBar>();
}




void FPuerTSToolEditorModule::DeployPuerTSFramework() const
{
	const UPuerTSToolSettings* Settings = GetDefault<UPuerTSToolSettings>();
	
    const FString SourceDir = IPluginManager::Get().FindPlugin("PuerTSTool")->GetBaseDir() / TEXT("TypeScript");
    const FString TargetDir = AutoMixinUtils::GetTypeScriptRootPath();

    IPlatformFile& PlatformFile = FPlatformFileManager::Get().GetPlatformFile();

	// 1️ 确保目标目录存在
	if (!PlatformFile.DirectoryExists(*TargetDir))
	{
		PlatformFile.CreateDirectoryTree(*TargetDir);
	}

	TArray<FString> DoNotOverwriteList = Settings->DoNotOverwritePaths;

	// 遍历源目录
	TArray<FString> Files;
	IFileManager::Get().FindFilesRecursive(Files, *SourceDir, TEXT("*.*"), true, false);

	for (const FString& SrcFile : Files)
	{
		// 转换为相对路径
		FString RelativePath = SrcFile;
		FPaths::MakePathRelativeTo(RelativePath, *(SourceDir / TEXT("")));

		const FString DestFile = FPaths::Combine(TargetDir, RelativePath);
		
		FString NormalizedPath = RelativePath;
		FPaths::NormalizeFilename(NormalizedPath);
		
		// 不覆盖列表，目标文件已存在时跳过，缺失时复制。
		bool bDoNotOverwrite = false;
		for (FString DoNotOverwritePath : DoNotOverwriteList)
		{
			DoNotOverwritePath.TrimStartAndEndInline();
			if (DoNotOverwritePath.IsEmpty())
			{
				continue;
			}

			FPaths::NormalizeFilename(DoNotOverwritePath);

			// 目录匹配（以 / 结尾 或 不含 .）
			bool bIsDir = DoNotOverwritePath.EndsWith("/") || !DoNotOverwritePath.Contains(".");

			if (bIsDir)
			{
				// 确保是完整目录匹配
				DoNotOverwritePath.RemoveFromEnd(TEXT("/"));
				if (NormalizedPath.Equals(DoNotOverwritePath) || NormalizedPath.StartsWith(DoNotOverwritePath + TEXT("/")))
				{
					bDoNotOverwrite = true;
					break;
				}
			}
			else
			{
				// 文件名匹配
				FString FileName = FPaths::GetCleanFilename(NormalizedPath);

				if (FileName.Equals(DoNotOverwritePath))
				{
					bDoNotOverwrite = true;
					break;
				}
			}
		}

		if (PlatformFile.FileExists(*DestFile) && (bDoNotOverwrite || !NormalizedPath.StartsWith(TEXT("Framework/"))))
		{
			continue;
		}

		// 创建目录
		FString DestDir = FPaths::GetPath(DestFile);
		if (!PlatformFile.DirectoryExists(*DestDir))
		{
			PlatformFile.CreateDirectoryTree(*DestDir);
		}

		// 覆盖复制
		PlatformFile.CopyFile(*DestFile, *SrcFile);
	}

	UE_LOG(LogPuerTSToolEditor, Log, TEXT("Deploy PuerTS Framework Done (with do-not-overwrite rules)"));
}



void FPuerTSToolEditorModule::ShutdownModule()
{
	if (IsRunningCommandlet()) return;
    AutoMixinUtils::StopWatching();
    if (BridgeServer)
	{
		BridgeServer->Stop();
		BridgeServer.Reset();
	}
	
	UnregisterSettings();
	
	FCoreDelegates::GetOnPostEngineInit().RemoveAll(this);
	
	AutoMixinBPToolBar->Uninitialize();
	AutoMixinCMToolBar->Uninitialize();
	
	FPuerTSToolStyle::Shutdown();
	FPuerTSToolCommands::Unregister();
}

void FPuerTSToolEditorModule::RegisterSettings()
{
	if (ISettingsModule* SettingsModule = FModuleManager::GetModulePtr<ISettingsModule>("Settings"))
	{
		SettingsModule->RegisterSettings(
			"Project", "Plugins", "PuerTSTool",
			LOCTEXT("PuerTSToolSettingsName", "PuerTSTool"),
			LOCTEXT("PuerTSToolSettingsDescription", "Configure PuerTSTool Plugin Settings"),
			GetMutableDefault<UPuerTSToolSettings>()
		);
	}
}

void FPuerTSToolEditorModule::UnregisterSettings()
{
	if (ISettingsModule* SettingsModule = FModuleManager::GetModulePtr<ISettingsModule>("Settings"))
	{
		SettingsModule->UnregisterSettings("Project", "Plugins", "PuerTSTool");
	}
}

void FPuerTSToolEditorModule::OnPostEngineInit()
{
	if (!GEditor)
	{
		return;
	}

	// 引擎初始化完成后再初始化工具栏，此时可以安全加载 Kismet 模块
	if (AutoMixinBPToolBar.IsValid())
	{
		AutoMixinBPToolBar->Initialize();
	}
	
	if (AutoMixinCMToolBar.IsValid())
	{
		AutoMixinCMToolBar->Initialize();
	}

	const UPuerTSToolSettings* Settings = GetDefault<UPuerTSToolSettings>();
	AutoMixinUtils::StartWatching();
    if (Settings->bEnableVSCodeBridge)
	{
		BridgeServer = MakeUnique<FPuerTSBridgeServer>();
		BridgeServer->Start(Settings->VSCodeBridgePort);
	}
}

#undef LOCTEXT_NAMESPACE
	
IMPLEMENT_MODULE(FPuerTSToolEditorModule, PuerTSToolEditor)

#include "AutoMixin/AutoMixinBPToolBar.h"

#include "AutoMixinUtils.h"
#include "TSRuntime.h"
#include "TSSubsystem.h"
#include "BlueprintEditorModule.h"
#include "Editor.h"
#include "HAL/FileManager.h"
#include "Misc/MessageDialog.h"
#include "Misc/PackageName.h"
#include "PuerTSToolStyle.h"
#include "Styling/AppStyle.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "FPuerTSToolEditorModule"

namespace
{
	// 当前蓝图对应 TS 的绑定状态，用于一级菜单按钮文案。
	enum class EAutoMixinBindStatus
	{
		NoBlueprint,
		NoTsFile,
		Bound,
		BindingError
	};

	// 一级菜单展示需要的状态和路径信息。
	struct FAutoMixinStatusInfo
	{
		EAutoMixinBindStatus Status = EAutoMixinBindStatus::NoBlueprint;
		FString TsFilePath;
		FString ImportPath;
	};

	// 计算当前蓝图的一级菜单状态：无 TS、已绑定、或 绑定异常。
	FAutoMixinStatusInfo GetAutoMixinStatus(const UBlueprint* Blueprint)
	{
		FAutoMixinStatusInfo StatusInfo;
		AutoMixinUtils::FTsPathInfo PathInfo;
		if (!AutoMixinUtils::TryBuildTsPathInfo(Blueprint, PathInfo))
		{
			StatusInfo.Status = EAutoMixinBindStatus::NoBlueprint;
			return StatusInfo;
		}

		StatusInfo.TsFilePath = PathInfo.TsFilePath;
		StatusInfo.ImportPath = PathInfo.ImportPath;
		if (!FPaths::FileExists(PathInfo.TsFilePath))
		{
			StatusInfo.Status = EAutoMixinBindStatus::NoTsFile;
			return StatusInfo;
		}

		StatusInfo.Status = TSRuntime::HasBinding(Blueprint->GetPathName()+TEXT("_C"),PathInfo.ImportPath)
            ? EAutoMixinBindStatus::Bound : EAutoMixinBindStatus::BindingError;
        return StatusInfo;
    }

    FText GetAutoMixinStatusText(const UBlueprint* Blueprint)
	{
		switch (GetAutoMixinStatus(Blueprint).Status)
		{
		case EAutoMixinBindStatus::NoTsFile:
			return LOCTEXT("AutoMixinStatusNoTs", "未绑定TS");
		case EAutoMixinBindStatus::Bound:
			return LOCTEXT("AutoMixinStatusBound", "已绑定TS");
		case EAutoMixinBindStatus::BindingError:
			return LOCTEXT("AutoMixinStatusBindingError", "绑定异常");
		default:
			return LOCTEXT("AutoMixinStatusNoBlueprint", "AutoMixin");
		}
	}

	// 一级菜单 tooltip 显示具体路径，方便直接定位是 TS 文件缺失还是 绑定异常。
	FText GetAutoMixinStatusTooltip(const UBlueprint* Blueprint)
	{
		const FAutoMixinStatusInfo StatusInfo = GetAutoMixinStatus(Blueprint);
		switch (StatusInfo.Status)
		{
		case EAutoMixinBindStatus::NoTsFile:
			return FText::Format(LOCTEXT("AutoMixinNoTsTooltip", "未在TypeScript目录找到对应TS文件:\n{0}"), FText::FromString(StatusInfo.TsFilePath));
		case EAutoMixinBindStatus::Bound:
			return FText::Format(LOCTEXT("AutoMixinBoundTooltip", "TS文件已存在，且已写入绑定清单:\n{0}"), FText::FromString(StatusInfo.ImportPath));
		case EAutoMixinBindStatus::BindingError:
			return FText::Format(LOCTEXT("AutoMixinBindingErrorTooltip", "TS文件已存在，但绑定清单缺失或过期:\n{0}"), FText::FromString(StatusInfo.ImportPath));
		default:
			return LOCTEXT("AutoMixinNoBlueprintTooltip", "打开蓝图编辑器后使用AutoMixin工具");
		}
	}

	// 一级菜单图标跟随状态变化
	FName GetAutoMixinStatusIconName(const UBlueprint* Blueprint)
	{
		switch (GetAutoMixinStatus(Blueprint).Status)
		{
		case EAutoMixinBindStatus::NoTsFile:
			return TEXT("PuerTSAutoMixinTool.NoTs");
		case EAutoMixinBindStatus::Bound:
			return TEXT("PuerTSAutoMixinTool.Bound");
		case EAutoMixinBindStatus::BindingError:
			return TEXT("PuerTSAutoMixinTool.BindingError");
		default:
			return TEXT("PuerTSAutoMixinTool.NoBlueprint");
		}
	}

	const FSlateBrush* GetAutoMixinStatusIconBrush(const UBlueprint* Blueprint)
	{
		const ISlateStyle& ToolStyle = FPuerTSToolStyle::Get();
		const FSlateBrush* FallbackBrush = ToolStyle.GetBrush(TEXT("PuerTSAutoMixinTool.PluginAction"));
		return ToolStyle.GetOptionalBrush(GetAutoMixinStatusIconName(Blueprint), nullptr, FallbackBrush);
	}
}

// 存储最后一个标签页
static TWeakPtr<SDockTab> LastForegroundTab = nullptr;

// 标签切换事件句柄
static FDelegateHandle TabForegroundedHandle;

// 获取AssetEditorSubsystem
static UAssetEditorSubsystem* AssetEditorSubsystem = nullptr;

// 编辑器窗口
static IAssetEditorInstance* AssetEditorInstance = nullptr;

// 最后激活的蓝图指针
static TWeakObjectPtr<UBlueprint> LastBlueprint;


void FAutoMixinBPToolBar::Initialize()
{
	FAutoMixinEditorTool::Initialize();
	AssetEditorSubsystem = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>();
	RegisterButton();
	
	TabForegroundedHandle = FGlobalTabmanager::Get()->OnTabForegrounded_Subscribe(
		FOnActiveTabChanged::FDelegate::CreateLambda([](const TSharedPtr<SDockTab>& NewlyActiveTab, const TSharedPtr<SDockTab>& PreviouslyActiveTab)
		{
			if (!NewlyActiveTab.IsValid() || NewlyActiveTab == LastForegroundTab.Pin())
			{
				return;
			}
			// 不是主要的Tab（比如EventGraph，等图标）也返回
			if (NewlyActiveTab.Get()->GetTabRole() != MajorTab) return;
			LastForegroundTab = NewlyActiveTab;
			if (LastForegroundTab.IsValid())
			{
				// UE_LOG(LogTemp, Log, TEXT("标签页已切换: %s"), *LastForegroundTab.Pin().Get()->GetTabLabel().ToString());
			}
		})
	);
}

void FAutoMixinBPToolBar::Uninitialize()
{
	FAutoMixinEditorTool::Uninitialize();
	// 取消订阅标签切换事件
	FGlobalTabmanager::Get()->OnTabForegrounded_Unsubscribe(TabForegroundedHandle);
}

void FAutoMixinBPToolBar::RegisterButton()
{
	// 获取蓝图编辑器模块
	FBlueprintEditorModule& BlueprintEditorModule = FModuleManager::LoadModuleChecked<FBlueprintEditorModule>("Kismet");

	// 创建一个菜单扩展器
	const TSharedPtr<FExtender> MenuExtender = MakeShareable(new FExtender());

	// 向工具栏添加扩展，在"Debugging" 工具按钮前面添加
	MenuExtender->AddToolBarExtension(
		"Debugging", // 扩展点名称（在调试工具栏区域）
		EExtensionHook::First, // 插入位置（最前面）
		nullptr, // 不使用命令列表
		FToolBarExtensionDelegate::CreateLambda([this](FToolBarBuilder& ToolbarBuilder)
		{
			// 使用自定义 SComboButton，为了让图标根据当前蓝图状态动态刷新。
			ToolbarBuilder.AddWidget(
				SNew(SComboButton)
				.ButtonStyle(&FAppStyle::Get().GetWidgetStyle<FButtonStyle>("SimpleButton"))
				.ContentPadding(FMargin(4.f, 2.f))
				.ToolTipText(TAttribute<FText>::Create(TAttribute<FText>::FGetter::CreateLambda([this]()
				{
					return GetAutoMixinStatusTooltip(GetActiveBlueprint());
				})))
				.OnGetMenuContent(FOnGetContent::CreateLambda([this]()
				{
					FMenuBuilder MenuBuilder(true, nullptr);

					// 没有 TS 时创建，有 TS 时直接打开。
					MenuBuilder.AddMenuEntry(
						LOCTEXT("CreateOrOpenTSFile", "创建/打开TS"),
						LOCTEXT("CreateOrOpenTSFileTooltip", "创建或打开当前蓝图对应的TypeScript文件,会执行增量生成类型声明"),
						FSlateIcon(FPuerTSToolStyle::GetStyleSetName(), "PuerTSAutoMixinTool.PluginAction"),
						FUIAction(FExecuteAction::CreateLambda([this]()
						{
							GenTsButtonPressed();
						}))
					);

					// 手动执行完整类型生成，避免只创建 TS 时才触发生成。
					MenuBuilder.AddMenuEntry(
						LOCTEXT("PuertsGenFull", "dts全量生成"),
						LOCTEXT("PuertsGenFullTooltip", "执行Puerts.Gen Full生成完整类型声明"),
						FSlateIcon(),
						FUIAction(FExecuteAction::CreateLambda([this]()
						{
							ExecutePuertsGenFull();
						}))
					);

					// 全量检查绑定清单，发现问题后统一弹窗。
					MenuBuilder.AddMenuEntry(
						LOCTEXT("CheckAllTsMixin", "检查 Mixin"),
						LOCTEXT("CheckAllTsMixinTooltip", "重新生成绑定清单并检查蓝图资源"),
						FSlateIcon(),
						FUIAction(FExecuteAction::CreateLambda([this]()
						{
							CheckAllTsMixin();
						}))
					);

					return MenuBuilder.MakeWidget();
				}))
				.ButtonContent()
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					.Padding(0.f, 0.f, 4.f, 0.f)
					[
						SNew(SImage)
						.Image(TAttribute<const FSlateBrush*>::Create(TAttribute<const FSlateBrush*>::FGetter::CreateLambda([this]()
						{
							return GetAutoMixinStatusIconBrush(GetActiveBlueprint());
						})))
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					[
						SNew(STextBlock)
						.Text(TAttribute<FText>::Create(TAttribute<FText>::FGetter::CreateLambda([this]()
						{
							return GetAutoMixinStatusText(GetActiveBlueprint());
						})))
					]
				],
				NAME_None,
				false
			);
		})
	);

	// 将扩展器添加到蓝图编辑器的菜单扩展管理器
	BlueprintEditorModule.GetMenuExtensibilityManager()->AddExtender(MenuExtender);
}

void FAutoMixinBPToolBar::GenTsButtonPressed()
{
	if (UBlueprint* Blueprint = GetActiveBlueprint())
	{
		GenerateTS(Blueprint);
	}
}

// 菜单动作：执行 Puerts 的完整声明生成命令。
void FAutoMixinBPToolBar::ExecutePuertsGenFull() const
{
	if (GEditor)
	{
		GEditor->Exec(nullptr, TEXT("Puerts.Gen Full"), *GLog);
	}
}

void FAutoMixinBPToolBar::CheckAllTsMixin() const
{
    FString Error;
    bool Ok = AutoMixinUtils::Build(Error);
    if (Ok && GEditor && GEditor->PlayWorld) Ok = UTSSubsystem::ReloadBindings();
    FMessageDialog::Open(EAppMsgType::Ok, FText::FromString(Ok ? FString(TEXT("绑定清单已重建并通过资源检查")) : TEXT("绑定检查失败，请查看日志\n")+Error));
}

UBlueprint* FAutoMixinBPToolBar::GetActiveBlueprint()
{
	// 遍历所有被编辑的资产 并找到活动蓝图
	if (!AssetEditorSubsystem) return nullptr;

	for (const TArray<UObject*> EditedAssets = AssetEditorSubsystem->GetAllEditedAssets(); UObject* EditedAsset : EditedAssets)
	{
		AssetEditorInstance = AssetEditorSubsystem->FindEditorForAsset(EditedAsset, false);

		if (!AssetEditorInstance || !IsValid(EditedAsset) || !EditedAsset->IsA<UBlueprint>()) continue;

		TSharedPtr<SDockTab> Tab = LastForegroundTab.Pin();
		if (!Tab.IsValid()) return nullptr;

		if (
			Tab->GetTabLabel().ToString() ==
			AssetEditorInstance->GetAssociatedTabManager().Get()->GetOwnerTab().Get()->GetTabLabel().ToString()
		)
		{
			LastBlueprint = CastChecked<UBlueprint>(EditedAsset);
			break;
		}
	}

	// 返回最后激活的蓝图
	return LastBlueprint.Get();
}


#undef LOCTEXT_NAMESPACE

#include "PuerTSToolSettings.h"

#include "Blueprint/UserWidget.h"

UPuerTSToolSettings::UPuerTSToolSettings()
{
	// TypeScript defaults
	DefaultTemplateName = TEXT("BpTemplate.ts");
	TemplateDir = TEXT("Template");
	TypeScriptDir = TEXT("TypeScript"); 
	DoNotOverwritePaths.Add(TEXT("Framework/"));
    if (TemplateMappings.IsEmpty())
	{
		TemplateMappings = {
			{
				UUserWidget::StaticClass(),
				TEXT("UITemplate.ts")
			},
		};
	}
	
	
	PuertsCodeEditorType = EPuertsCodeEditorType::VSCode;
	bOpenCodeEditor = true;
	bEnableVSCodeBridge = true;
	VSCodeBridgePort = 18777;
}

FString UPuerTSToolSettings::GetCodeEditorCommand() const
{
	switch (PuertsCodeEditorType)
	{
		case EPuertsCodeEditorType::VSCode:
			return TEXT("code.cmd");

		case EPuertsCodeEditorType::Custom:
			return CustomEditorExecutable.IsEmpty() ? TEXT("code.cmd") : CustomEditorExecutable;

		default:
			return TEXT("code.cmd");
	}
}

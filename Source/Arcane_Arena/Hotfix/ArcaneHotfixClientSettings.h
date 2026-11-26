// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "ArcaneHotfixClientSettings.generated.h"

class UArcaneHotfixStatusWidget;
/**
 * 热更客户端配置。
 * 对应 Project Settings -> Game -> Arcane Hotfix Client。
 */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "Arcane Hotfix Client"))
class ARCANE_ARENA_API UArcaneHotfixClientSettings : public UDeveloperSettings
{
	GENERATED_BODY()
	
public:
	// CDN manifest 地址；打包后也生效，命令行 -hotfixurl= 可覆盖
	UPROPERTY(Config, EditAnywhere, Category = "Update")
	FString ManifestUrl;
	
	// 是否在游戏启动后自动检查
	UPROPERTY(Config, EditAnywhere, Category = "Update")
	bool bAutoCheckOnStartup = true;
	
	// PlayerController BeginPlay 后延迟多久做第一次检查
	UPROPERTY(Config, EditAnywhere, Category = "Update",
		meta = (ClampMin = "0.0"))
	float InitialCheckDelaySeconds = 3.0f;
	
	// 周期性检查间隔；0 表示只检查一次。
	// 演示用 15 秒，正式项目通常设 0 或更长，并在大厅手动触发。
	UPROPERTY(Config, EditAnywhere, Category = "Update",
		meta = (ClampMin = "0.0"))
	float CheckIntervalSeconds = 15.0f;
 
	// 是否显示内容版本/更新状态 Widget。
	// 这是产品配置，不是演示开关；Spinning 包可以关掉。
	UPROPERTY(Config, EditAnywhere, Category = "Presentation")
	bool bShowStatusWidget = true;
 
	// 状态 Widget 的 WBP 类；软类引用，C++ 不写死资产路径
	UPROPERTY(Config, EditAnywhere, Category = "Presentation", meta = (AllowAbstract = "false"))
	TSoftClassPtr<UArcaneHotfixStatusWidget> StatusWidgetClass;
};

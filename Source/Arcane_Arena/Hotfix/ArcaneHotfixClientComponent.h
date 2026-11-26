// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "ArcaneHotfixClientComponent.generated.h"

class UArcaneHotfixStatusWidget;
class UArcaneHotfixSubsystem;
struct FArcaneHotfixStatus;
/**
 * 客户端热更协调器。
 *
 * 为什么放在 PlayerController 上：
 * - 自动检查需要知道“本地玩家”和“当前对局阶段”
 * - 状态 Widget 需要 PlayerController 作为 Owner
 * - UI 生命周期跟随 PC/World，不会在 ServerTravel 后留下悬垂对象
 *
 * 为什么不做成 Subsystem：
 * - 领域安装器不应该依赖 UMG/PlayerController
 * - DedicatedServer 上没有本地 PC，也不应该创建 UI
 */
UCLASS(ClassGroup=(Arcane), meta=(BlueprintSpawnableComponent))
class ARCANE_ARENA_API UArcaneHotfixClientComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	// Sets default values for this component's properties
	UArcaneHotfixClientComponent();

protected:
	// Called when the game starts
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

public:
	// 给 UI 按钮/调试入口使用；会绕过“只在 Warmup 自动检查”的策略
	UFUNCTION(BlueprintCallable, Category = "Arcane|Hotfix")
	void CheckNow();
	
protected:
	// 动态委托必须标记 UFUNCTION
	UFUNCTION()
	void HandleStatusChanged(const FArcaneHotfixStatus& Status);
	
private:
	bool IsLocalClient() const;
	bool IsSafeToAutoCheck() const;
	
	UArcaneHotfixSubsystem* GetHotfixSubsystem() const;
	
	// 命令行 -hotfixurl= 优先，其次读 UArcaneHotfixClientSettings
	FString ResolveManifestUrl() const;
	
	void ScheduleChecks();
	void RunScheduledCheck();
	
	void CreateStatusWidget();
	void DestroyStatusWidget();

	// 自动绑定没生效时，使用 UnLua 正常绑定管线手动补一次
	void BindStatusWidgetLua(UArcaneHotfixStatusWidget* Widget);
	
	TWeakObjectPtr<UArcaneHotfixStatusWidget> StatusWidget;
	
	// 自动检查由这里负责，领域层没有任何周期定时器
	FTimerHandle InitialCheckTimer;
	FTimerHandle RepeatCheckTimer;
};

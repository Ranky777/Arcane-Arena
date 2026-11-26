// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "ArcaneHotfixTypes.h"
#include "UnLuaInterface.h"
#include "Blueprint/UserWidget.h"
#include "ArcaneHotfixStatusWidget.generated.h"

class UTextBlock;
struct FArcaneHotfixStatus;
/**
 * 内容版本 / 更新状态指示器。
 *
 * C++ 只提供稳定的数据入口：
 *   - SetStatus：客户端组件把领域状态推进来
 *   - GetStateLabel / GetInstalledVersionLabel：给 Lua 拼字符串用
 *
 * 具体显示什么文字、什么颜色由 Lua 覆盖：
 *   GetStatusText / GetStatusColor 是 BlueprintImplementableEvent。
 *
 * 这样 UI 文案本身也可以被 Lua 热修，而不需要改 C++。
 */
UCLASS()
class ARCANE_ARENA_API UArcaneHotfixStatusWidget : public UUserWidget, public IUnLuaInterface
{
	GENERATED_BODY()
	
public:
	// UnLua 绑定路径：Content/Script/Game/UI/HotfixStatus.lua
	virtual FString GetModuleName_Implementation() const override
	{
		return TEXT("Game.UI.HotfixStatus");
	}
	
	// 客户端组件在状态变化时调用它；更新当前快照并刷新一次
	UFUNCTION(BlueprintCallable, Category = "Hotfix")
	void SetStatus(const FArcaneHotfixStatus& InStatus);
 
	// Lua 用它拼状态文字，不需要直接读 USTRUCT 字段
	UFUNCTION(BlueprintPure, Category = "Hotfix")
	FString GetInstalledVersionLabel() const;
	
	// 把枚举映射成可读文字；这是表现层职责，领域层不关心
	UFUNCTION(BlueprintPure, Category = "Hotfix")
	FString GetStateLabel() const;
	
	// Lua 可覆盖：主文案
	UFUNCTION(BlueprintImplementableEvent, Category = "Hotfix")
	FString GetStatusText();
	
	// Lua 可覆盖：文字颜色
	UFUNCTION(BlueprintImplementableEvent, Category = "Hotfix")
	FLinearColor GetStatusColor();
	
protected:
	virtual void NativeConstruct() override;
	virtual void NativeDestruct() override;
	
private:
	// 定时刷新，保证 Lua 热重载后现有 Widget 也能在一个周期内看到新函数
	void RefreshStatus();
 
	// 领域状态快照，只读暴露给蓝图/Lua
	UPROPERTY(BlueprintReadOnly, Category = "Hotfix",
		meta = (AllowPrivateAccess = "true"))
	FArcaneHotfixStatus CurrentStatus;
 
	// WBP 里必须存在同名 TextBlock，否则编译期 BindWidget 会报错
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> Text_Status;
 
	FTimerHandle RefreshTimer;
};

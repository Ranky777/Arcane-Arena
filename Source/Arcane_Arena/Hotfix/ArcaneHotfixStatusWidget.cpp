// Fill out your copyright notice in the Description page of Project Settings.


#include "ArcaneHotfixStatusWidget.h"

#include "Components/TextBlock.h"

void UArcaneHotfixStatusWidget::SetStatus(const FArcaneHotfixStatus& InStatus)
{
	// 保存快照，供 Lua getter 和 fallback 文案使用
	CurrentStatus = InStatus;
	
	// 立即刷新一次，不必等 0.5s 定时器
	RefreshStatus();
}

FString UArcaneHotfixStatusWidget::GetInstalledVersionLabel() const
{
	// 正常情况下领域层已经填好；兜底值用于极端情况
	return CurrentStatus.InstalledVersion.IsEmpty() ? TEXT("0.1.0") : CurrentStatus.InstalledVersion;
}

FString UArcaneHotfixStatusWidget::GetStateLabel() const
{
	switch (CurrentStatus.State)
	{
	case EArcaneHotfixState::Idle:            return TEXT("Idle");
	case EArcaneHotfixState::Checking:        return TEXT("Checking");
	case EArcaneHotfixState::Downloading:     return TEXT("Downloading");
	case EArcaneHotfixState::Applying:        return TEXT("Applying");
	case EArcaneHotfixState::UpToDate:        return TEXT("Up to date");
	case EArcaneHotfixState::Applied:         return TEXT("Applied");
	case EArcaneHotfixState::RestartRequired: return TEXT("Restart required");
	case EArcaneHotfixState::Failed:          return TEXT("Failed");
	default:                                  return TEXT("Unknown");
	}
}

void UArcaneHotfixStatusWidget::NativeConstruct()
{
	Super::NativeConstruct();
	
	RefreshStatus();
	
	// 0.5 秒刷新：
	// - Lua 热重载替换了函数，但现有 Widget 不会重建
	// - 下一次刷新会调用到新的 GetStatusText，实现“无重建更新”
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().SetTimer(
			RefreshTimer,
			this,
			&ThisClass::RefreshStatus,
			0.5f,
			true);
	}
}

void UArcaneHotfixStatusWidget::NativeDestruct()
{
	// Widget 可能随 World/PlayerController 销毁，定时器必须清掉
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(RefreshTimer);
	}
	
	Super::NativeDestruct();
}

void UArcaneHotfixStatusWidget::RefreshStatus()
{
	if (!Text_Status)
	{
		return;
	}
 
	// 优先用 Lua 返回的文案
	FString Text = GetStatusText();
 
	// Lua 尚未绑定或返回空时，用 C++ 兜底文案
	if (Text.IsEmpty())
	{
		Text = FString::Printf(
			TEXT("%s | %s"),
			*GetStateLabel(),
			*GetInstalledVersionLabel());
	}
 
	Text_Status->SetText(FText::FromString(Text));
 
	FLinearColor Color = GetStatusColor();
 
	// BIE 未被 Lua 实现时，FLinearColor 默认 A=0，这里给白色兜底
	if (Color.A <= 0.0f)
	{
		Color = FLinearColor::White;
	}
 
	Text_Status->SetColorAndOpacity(FSlateColor(Color));
}

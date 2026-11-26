#pragma once

#include "CoreMinimal.h"

#include "ArcaneHotfixTypes.generated.h"

/**
 * manifest 里的一个文件条目。
 * Path 是相对 CDN 根的路径，例如：
 *   Script/Game/UI/HotfixStatus.lua
 *   Paks/pakchunk0-Windows_P.pak
 */
struct FArcaneHotfixEntry
{
	// 包内相对路径：Script/... 或 Paks/...
	FString Path;
	
	// Lua / Pak
	FString Kind;
	
	// 40 位十六进制 SHA1；Shipping 下必填
	FString Sha1;
};

/**
 * 服务端下发的 manifest。
 * 这个结构不参与蓝图，所以保持普通 C++ struct 即可。
 */
struct FArcaneHotfixManifest
{
	FString Version;
	FString MinAppVersion;
	TArray<FArcaneHotfixEntry> Entries;
	
	bool ParseFromJson(const FString& JsonText, FString& OutError);
};

/**
 * 热更状态。领域层只更新状态并广播，不关心谁显示它。
 */
UENUM(BlueprintType)
enum class EArcaneHotfixState : uint8
{
	Idle,
	Checking,
	Downloading,
	Applying,
	UpToDate,
	Applied,
	RestartRequired,
	Failed
};

USTRUCT(BlueprintType)
struct FArcaneHotfixStatus
{
	GENERATED_BODY()
	
	UPROPERTY(BlueprintReadOnly, Category = "Hotfix")
	EArcaneHotfixState State = EArcaneHotfixState::Idle;
	
	UPROPERTY(BlueprintReadOnly, Category = "Hotfix")
	FString InstalledVersion;
	
	UPROPERTY(BlueprintReadOnly, Category = "Hotfix")
	FString AvailableVersion;
	
	UPROPERTY(BlueprintReadOnly, Category = "Hotfix")
	FString Message;
	
	UPROPERTY(BlueprintReadOnly, Category = "Hotfix")
	float Progress = 0.0f;
	
	UPROPERTY(BlueprintReadOnly, Category = "Hotfix")
	bool bRestartRequired = false;
};

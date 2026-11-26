// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "ArcaneHotfixTypes.h"
#include "Interfaces/IHttpRequest.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "ArcaneHotfixSubsystem.generated.h"

class IArcaneHotfixSource;
struct FArcaneHotfixStatus;

// 领域层状态广播：
// - 客户端组件订阅它来更新 Widget
// - 控制台/测试也可以订阅
// 注意：这里只广播数据，不负责创建任何界面
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnArcaneHotfixStatusChanged, const FArcaneHotfixStatus&, Status);

/**
 * 
 */
UCLASS()
class ARCANE_ARENA_API UArcaneHotfixSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()
	
public:
	// 启动时只读取本地已安装版本，不做网络请求，不启动任何自动检查。
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;

	/**
	* 唯一的生产入口。
	* 由客户端组件、控制台或其他上层策略调用。
	* 返回 false 表示本次没有启动（URL 为空 / 正在忙）。
	*/
	UFUNCTION(BlueprintCallable, Category = "Arcane|Hotfix")
	bool CheckForUpdate(const FString& ManifestUrl, bool bForce);
	
	/**
	 * 调试/离线入口：安装一个已经下载到本地的包目录。
	 * HTTP 下载完成后内部也会走这个函数。
	 */
	UFUNCTION(BlueprintCallable, Category = "Arcane|Hotfix")
	bool ApplyFromLocalPackage(const FString& PackageDir, bool bForce, FString& OutMessage);
	
	// 按 installed.json 回滚。
	UFUNCTION(BlueprintCallable, Category = "Arcane|Hotfix")
	bool ClearInstalled(FString& OutMessage);
	
	// UI/调试读取当前状态；不会触发网络或文件操作。
	UFUNCTION(BlueprintPure, Category = "Arcane|Hotfix")
	FArcaneHotfixStatus GetStatus() const { return Status; }
	
	// 是否正在检查/下载/应用，给上层做节流。
	UFUNCTION(BlueprintPure, Category = "Arcane|Hotfix")
	bool IsBusy() const { return bDownloadInFlight; }
	
	UFUNCTION(BlueprintPure, Category = "Arcane|Hotfix")
	FString GetInstalledVersion() const;
 
	UPROPERTY(BlueprintAssignable, Category = "Arcane|Hotfix")
	FOnArcaneHotfixStatusChanged OnStatusChanged;
	
private:
	// HTTP 请求类型，用来区分当前响应属于 manifest 还是某个文件。
	enum class EHotfixRequest : uint8
	{
		None,
		Manifest,
		File
	};
	
	void StartHttpGet(const FString& Url, EHotfixRequest RequestKind);
	void OnHttpResponse(FHttpRequestPtr Request, FHttpResponsePtr Response, bool bConnected);
	
	void HandleManifestResponse(const TArray<uint8>& Data);
	void HandleFileResponse(const TArray<uint8>& Data);
	void DownloadNextFile();
	void ApplyDownloadedPackage();
	void ResetDownloadState();
	void FailPending(const FString& Message);
	
	void SetStatus(EArcaneHotfixState NewState, const FString& InMessage = FString());
	void PublishStatus();
	
	bool ApplyFromSource(IArcaneHotfixSource& Source, bool bForce, FString& OutMessage);
	void ReloadLuaModules(const TArray<FString>& Modules);
	bool ReadInstalled(FString& OutVersion, TArray<FString>& OutFiles) const;
	bool WriteInstalled(const FString& Version, const TArray<FString>& Files) const;
	FString GetInstalledMarkerPath() const;
	
	// 当前状态。领域层是状态的唯一权威来源。
	FArcaneHotfixStatus Status;
	
	// 一次下载流程的临时状态，完成后 Reset。
	TSharedPtr<FArcaneHotfixManifest> PendingManifest;
	FString PendingManifestUrl;
	FString PendingBaseUrl;
	FString PendingStagingDir;
	FString PendingManifestJson;
	int32 PendingFileIndex = INDEX_NONE;
	bool bPendingForce = false;
	bool bDownloadInFlight = false;
	EHotfixRequest PendingRequest = EHotfixRequest::None;
};

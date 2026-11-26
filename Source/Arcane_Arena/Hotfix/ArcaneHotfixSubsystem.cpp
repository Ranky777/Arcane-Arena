// Fill out your copyright notice in the Description page of Project Settings.


#include "ArcaneHotfixSubsystem.h"

#include "ArcaneHotfixSource.h"
#include "GeneralProjectSettings.h"
#include "HttpModule.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "UnLuaModule.h"
#include "Interfaces/IHttpResponse.h"

DEFINE_LOG_CATEGORY_STATIC(LogArcaneHotfix, Log, All);

namespace
{	
	/**
     * 没有热更时，本地“内容版本”等于 exe 的 ProjectVersion。
     * 这样状态 Widget 在首次启动时也能显示一个有意义的值。
     */
	FString GetBaseAppVersion()
	{
		const FString Version = GetDefault<UGeneralProjectSettings>()->ProjectVersion;
		
		return Version.IsEmpty() ? TEXT("0.0.0") : Version;
	}
	
	/**
	* 简单的点分版本比较。
	* 只处理数字段，足够用于 minAppVersion 和内容版本门禁。
	*/
	int32 CompareVersions(const FString& A, const FString& B)
	{
		TArray<FString> PartsA;
		TArray<FString> PartsB;
		A.ParseIntoArray(PartsA, TEXT("."), true);
		B.ParseIntoArray(PartsB, TEXT("."), true);
		
		const int32 Count = FMath::Max(PartsA.Num(), PartsB.Num());
		for (int32 i = 0; i < Count; i++)
		{
			const int32 VA = PartsA.IsValidIndex(i) ? FCString::Atoi(*PartsA[i]) : 0;
			const int32 VB = PartsB.IsValidIndex(i) ? FCString::Atoi(*PartsB[i]) : 0;
			
			if (VA != VB)
			{
				return VA < VB ? -1 : 1;
			}
		}
		
		return 0;
	}
	
	/**
	* 计算 SHA1 并转成小写十六进制。
	* Python 的 hashlib.sha1(...).hexdigest() 也是小写，方便对比。
	*/
	FString HashToHex(const TArray<uint8>& Data)
	{
		uint8 Hash[20];
		FSHA1::HashBuffer(Data.GetData(), Data.Num(), Hash);
		
		FString Hex;
		Hex.Reserve(40);
		for (int32 i = 0; i < 20; i++)
		{
			Hex += FString::Printf(TEXT("%02X"), Hash[i]);
		}
		
		return Hex;
	}
	
	/**
	* Script/Game/UI/HotfixStatus.lua -> Game.UI.HotfixStatus
	* 这是 UnLua 的模块名，用于显式触发 HotReload。
	*/
	FString ModuleNameFromEntry(const FString& Path)
	{
		FString Rel = Path;
		Rel.RemoveFromStart(TEXT("Script/"));
		Rel.RemoveFromEnd(TEXT(".lua"));
		Rel.ReplaceInline(TEXT("/"), TEXT("."));
		return Rel;
	}
	
	/**
	* 拒绝绝对路径、盘符和上跳。
	* 这里是安全边界：manifest 来自网络，不能直接拼路径。
	*/
	bool IsSafeRelPath(const FString& Rel)
	{
		return FPaths::IsRelative(Rel)
		   && !Rel.Contains(TEXT(".."))
		   && !Rel.Contains(TEXT(":"));
	}
	
	/**
	* 把包内相对路径映射到本机安装路径：
	*
	* Script/xxx.lua
	*   -> Saved/PersistentDownloadDir/Content/Script/xxx.lua
	*      UnLua 的 searcher 会优先读这个目录
	*
	* Paks/xxx_P.pak
	*   -> Saved/Paks/xxx_P.pak
	*      引擎下次启动时 MountAllPakFiles 会扫描 Saved/Paks
	*/
	bool ResolveTargetPath(const FString& Rel, FString& OutAbs, bool& bOutIsPak)
	{
		if (!IsSafeRelPath(Rel))
		{
			return false;
		}
		
		if (Rel.StartsWith(TEXT("Script/")))
		{
			OutAbs = FPaths::Combine(
				FPaths::ProjectPersistentDownloadDir(),
				TEXT("Content"),
				Rel);
			bOutIsPak = false;
			return true;
		}
		
		if (Rel.StartsWith(TEXT("Paks/")))
		{
			OutAbs = FPaths::Combine(FPaths::ProjectSavedDir(), Rel);
			bOutIsPak = true;
			return true;
		}
		
		return false;
	}
}

void UArcaneHotfixSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	
	FString Version;
	TArray<FString> Files;
	
	// 有 installed.json 就用它；没有就用 exe 版本作为基线
	Status.InstalledVersion = ReadInstalled(Version, Files) ? Version : GetBaseAppVersion();
	
	Status.State = EArcaneHotfixState::Idle;
	Status.Message = FString::Printf(TEXT("Content %s"), *Status.InstalledVersion);
	
	// 此时客户端组件还没有绑定，广播没有意义；
	// 客户端组件 BeginPlay 时会主动 GetStatus() 拉一次快照。
	UE_LOG(LogArcaneHotfix, Log,
		TEXT("内容版本: %s"),
		*Status.InstalledVersion);
}

bool UArcaneHotfixSubsystem::CheckForUpdate(const FString& ManifestUrl, bool bForce)
{
	if (ManifestUrl.IsEmpty())
	{
		SetStatus(EArcaneHotfixState::Failed, TEXT("Manifest URL 为空"));
		
		return false;
	}
	
	// 同一时间只允许一个更新流程，避免两个响应互相覆盖 staging
	if (bDownloadInFlight)
	{
		UE_LOG(LogArcaneHotfix, Warning,
		   TEXT("已有热更检查/下载在进行，忽略本次请求"));
		return false;
	}
	
	bDownloadInFlight = true;
	bPendingForce = bForce;
	PendingManifestUrl = ManifestUrl;
	PendingManifest.Reset();
	PendingStagingDir.Empty();
	PendingManifestJson.Empty();
	PendingFileIndex = INDEX_NONE;
	
	// 用 manifest URL 的目录作为所有相对路径的基地址
	PendingBaseUrl = ManifestUrl;
	int32 SlashIndex = INDEX_NONE;
	if (PendingBaseUrl.FindLastChar(TEXT('/'), SlashIndex))
	{
		PendingBaseUrl = PendingBaseUrl.Left(SlashIndex + 1);
	}
	
	Status.AvailableVersion.Empty();
	Status.Progress = 0.0f;
	
	// 注意：这里不要重置 bRestartRequired。
	// Pak 补丁安装后、用户还没重启时，保持“需重启”提示。
	SetStatus(
	   EArcaneHotfixState::Checking,
	   TEXT("正在检查内容更新"));
	
	StartHttpGet(ManifestUrl, EHotfixRequest::Manifest);
	
	return true;
}

bool UArcaneHotfixSubsystem::ApplyFromLocalPackage(const FString& PackageDir, bool bForce, FString& OutMessage)
{
	if (PackageDir.IsEmpty())
	{
		OutMessage = TEXT("PackageDir 为空");
		SetStatus(EArcaneHotfixState::Failed, OutMessage);
		return false;
	}
	
	SetStatus(
		EArcaneHotfixState::Applying,
		TEXT("正在安装内容"));
	
	FArcaneLocalHotfixSource Source(PackageDir);
	const bool bOk = ApplyFromSource(Source, bForce, OutMessage);
	
	if (bOk)
	{
		Status.Progress = 1.0f;
		
		// Pak 需要重启；纯 Lua 安装完就可以立即生效
		SetStatus(
		   Status.bRestartRequired
			   ? EArcaneHotfixState::RestartRequired
			   : EArcaneHotfixState::Applied,
		   OutMessage);
	}
	else
	{
		Status.Progress = 0.0f;
		SetStatus(EArcaneHotfixState::Failed, OutMessage);
	}
	
	return bOk;
}

bool UArcaneHotfixSubsystem::ClearInstalled(FString& OutMessage)
{
	FString Version;
	TArray<FString> Files;
	
	if (!ReadInstalled(Version, Files))
	{
		OutMessage = TEXT("没有已安装的热更内容");
		SetStatus(EArcaneHotfixState::Idle, OutMessage);
		return false;
	}
	
	TArray<FString> LuaModules;
	TArray<FString> Remaining;
	
	for (const FString& Rel : Files)
	{
		FString TargetPath;
		bool bIsPak = false;
		
		if (!ResolveTargetPath(Rel, TargetPath, bIsPak))
		{
			continue;
		}
		
		const bool bDeleted = IFileManager::Get().Delete(
			*TargetPath, false, true, true);
		
		if (!bDeleted)
		{
			// Pak 被引擎映射时 Windows 不允许删除
			Remaining.Add(Rel);
			continue;
		}
		
		if (Rel.StartsWith(TEXT("Script/")))
		{
			LuaModules.Add(ModuleNameFromEntry(Rel));
		}
	}
	
	if (LuaModules.Num() > 0)
	{
		ReloadLuaModules(LuaModules);
	}
	
	if (Remaining.Num() == 0)
	{
		IFileManager::Get().Delete(
			*GetInstalledMarkerPath(), false, true, true);
 
		// 回到 exe 自带的内容基线
		Status.InstalledVersion = GetBaseAppVersion();
		Status.bRestartRequired = false;
		OutMessage = FString::Printf(
			TEXT("已回滚内容版本 %s"), *Version);
		SetStatus(EArcaneHotfixState::Idle, OutMessage);
		return true;
	}
	
	// 还有 Pak 没删掉：记录剩余文件，等进程退出后处理
	WriteInstalled(Version, Remaining);
	Status.InstalledVersion = Version;
	Status.bRestartRequired = true;
	OutMessage = FString::Printf(
		TEXT("Lua 已回滚；%d 个 Pak 被占用，请退出游戏后删除 Saved/Paks 对应文件"),
		Remaining.Num());
	SetStatus(
		EArcaneHotfixState::RestartRequired,
		OutMessage);
	return false;
}

FString UArcaneHotfixSubsystem::GetInstalledVersion() const
{
	return Status.InstalledVersion.IsEmpty() ? TEXT("none") : Status.InstalledVersion;
}

void UArcaneHotfixSubsystem::StartHttpGet(const FString& Url, EHotfixRequest RequestKind)
{
	PendingRequest = RequestKind;
	
	TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
	
	Request->SetURL(Url);
	Request->SetVerb(TEXT("GET"));
	
	// Pak 文件可能比较大，给足超时；生产环境应该换成流式下载
	Request->SetTimeout(120.0f);
	
	// BindUObject 会跟随 Subsystem 生命周期；
	// Subsystem 被销毁后回调不会落到悬垂对象上。
	Request->OnProcessRequestComplete().BindUObject(
		this,
		&ThisClass::OnHttpResponse);
	
	Request->ProcessRequest();
}

void UArcaneHotfixSubsystem::OnHttpResponse(FHttpRequestPtr Request, FHttpResponsePtr Response, bool bConnected)
{
	if (!bDownloadInFlight || PendingRequest == EHotfixRequest::None)
	{
		return;
	}
	
	const FString Url = Request.IsValid() ? Request->GetURL() : TEXT("<unknown>");
	
	if (!bConnected || !Response.IsValid())
	{
		FailPending(FString::Printf(
		   TEXT("网络连接失败: %s"), *Url));
		return;
	}
	
	const int32 Code = Response->GetResponseCode();
	if (Code < 200 || Code >= 300)
	{
		FailPending(FString::Printf(
			TEXT("HTTP %d: %s"), Code, *Url));
		return;
	}
	
	// 先清空“当前请求类型”，再分发；
	// 下载下一文件时 StartHttpGet 会重新设置。
	const EHotfixRequest Kind = PendingRequest;
	PendingRequest = EHotfixRequest::None;
	
	const TArray<uint8>& Content = Response->GetContent();
	
	if (Kind == EHotfixRequest::Manifest)
	{
		HandleManifestResponse(Content);
	}
	else if (Kind == EHotfixRequest::File)
	{
		HandleFileResponse(Content);
	}
}

void UArcaneHotfixSubsystem::HandleManifestResponse(const TArray<uint8>& Data)
{
	FString Json;
	FFileHelper::BufferToString(Json, Data.GetData(), Data.Num());
	PendingManifestJson = Json;
	
	PendingManifest = MakeShared<FArcaneHotfixManifest>();
	
	FString Error;
	if (!PendingManifest->ParseFromJson(Json, Error))
	{
		FailPending(Error);
		
		return;
	}
	
	Status.AvailableVersion = PendingManifest->Version;
	
	// 客户端版本必须满足补丁的最低要求
	const FString AppVersion = GetBaseAppVersion();
	if (!PendingManifest->MinAppVersion.IsEmpty() && CompareVersions(AppVersion, PendingManifest->MinAppVersion) < 0)
	{
		FailPending(FString::Printf(
			TEXT("客户端版本 %s 低于补丁要求 %s"),
			*AppVersion,
			*PendingManifest->MinAppVersion));
		return;
	}
	
	// 版本门禁：
	// - 本地已安装 >= 服务器版本，且不是 force，就不重复下载
	// - 但如果本地有“待重启”的 Pak，仍然保持 RestartRequired 状态
	if (!bPendingForce && CompareVersions(PendingManifest->Version, Status.InstalledVersion) <= 0)
	{
		SetStatus(
		Status.bRestartRequired
			? EArcaneHotfixState::RestartRequired
			: EArcaneHotfixState::UpToDate,
		Status.bRestartRequired
			? TEXT("补丁已安装，需重启生效")
			: FString::Printf(
				TEXT("内容已是最新：本地 %s，服务器 %s"),
				*Status.InstalledVersion,
				*PendingManifest->Version));
		
		ResetDownloadState();
		
		return;
	}
	
	// 下载前先校验所有路径，避免下载到一半才发现非法路径
	for (const FArcaneHotfixEntry& Entry : PendingManifest->Entries)
	{
		FString TargetPath;
		bool bIsPak = false;
		
		if (!ResolveTargetPath(Entry.Path, TargetPath, bIsPak))
		{
			FailPending(FString::Printf(
			   TEXT("manifest 路径不合法: %s"),
			   *Entry.Path));
			return;
		}
	}
	
	// staging 目录名使用版本号，方便调试；
	// 先做一次字符替换，避免版本号里带路径分隔符。
	FString SafeVersion = PendingManifest->Version;
	SafeVersion.ReplaceInline(TEXT("/"), TEXT("_"));
	SafeVersion.ReplaceInline(TEXT("\\"), TEXT("_"));
	SafeVersion.ReplaceInline(TEXT(".."), TEXT("_"));
	
	PendingStagingDir = FPaths::Combine(
		FPaths::ProjectSavedDir(),
		TEXT("HotfixStaging"),
		SafeVersion);
	
	IFileManager& FileManager = IFileManager::Get();
	FileManager.DeleteDirectory(*PendingStagingDir, false, true);
	FileManager.MakeDirectory(*PendingStagingDir, true);
	
	// 把 manifest 也放进 staging：
	// 安装器只认 staging 目录，保证“下载”和“安装”两个阶段解耦。
	const FString StagingManifest = FPaths::Combine(PendingStagingDir, TEXT("manifest.json"));
	
	if (!FFileHelper::SaveStringToFile(Json, *StagingManifest))
	{
		FailPending(TEXT("写入 staging manifest 失败"));
		return;
	}
	
	PendingFileIndex = 0;
	Status.Progress = 0.0f;
	
	SetStatus(
	   EArcaneHotfixState::Downloading,
	   FString::Printf(
		   TEXT("开始下载内容版本 %s，共 %d 个文件"),
		   *PendingManifest->Version,
		   PendingManifest->Entries.Num()));
	
	DownloadNextFile();
}

void UArcaneHotfixSubsystem::HandleFileResponse(const TArray<uint8>& Data)
{
	if (!PendingManifest.IsValid() || !PendingManifest->Entries.IsValidIndex(PendingFileIndex))
	{
		FailPending(TEXT("下载索引越界"));
		return;
	}
	
	const FArcaneHotfixEntry& Entry = PendingManifest->Entries[PendingFileIndex];
	
	// 开发包允许空 hash；Shipping 必须强制校验
	if (Entry.Sha1.IsEmpty())
	{
#if UE_BUILD_SHIPPING
		FailPending(FString::Printf(
			TEXT("Shipping 包禁止无 hash 项: %s"),
			*Entry.Path));
		return;
#else
		UE_LOG(LogArcaneHotfix, Warning,
			TEXT("开发模式未校验 hash: %s"),
			*Entry.Path);
#endif
	}
	else if (!HashToHex(Data).Equals(Entry.Sha1, ESearchCase::IgnoreCase))
	{
		FailPending(FString::Printf(
			TEXT("SHA1 校验失败: %s"),
			*Entry.Path));
		return;
	}
	
	// 写入 staging，保持和 manifest 一致的相对目录
	const FString TargetPath = FPaths::Combine(PendingStagingDir, Entry.Path);
	
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(TargetPath), true);
	
	if (!FFileHelper::SaveArrayToFile(MakeConstArrayView64(Data.GetData(), Data.Num()), *TargetPath))
	{
		FailPending(FString::Printf(
		   TEXT("写入失败: %s"), *TargetPath));
		return;
	}
	
	PendingFileIndex++;
	
	const int32 Total = PendingManifest->Entries.Num();
	Status.Progress = Total > 0
		? static_cast<float>(PendingFileIndex)
			/ static_cast<float>(Total)
		: 1.0f;
	PublishStatus();
	
	UE_LOG(LogArcaneHotfix, Log,
		TEXT("下载完成 (%d/%d): %s"),
		PendingFileIndex,
		Total,
		*Entry.Path);
 
	DownloadNextFile();
}

void UArcaneHotfixSubsystem::DownloadNextFile()
{
	if (!PendingManifest.IsValid() || PendingFileIndex < 0)
	{
		FailPending(TEXT("下载状态丢失"));
		return;
	}
	
	const int32 Total = PendingManifest->Entries.Num();
	if (PendingFileIndex >= Total)
	{
		// 所有文件都进入 staging，进入安装阶段
		ApplyDownloadedPackage();
		return;
	}
	
	// 进度按“已完成文件数 / 总文件数”估算
	Status.Progress = Total > 0 ? static_cast<float>(PendingFileIndex) / static_cast<float>(Total) : 0.0f;
	PublishStatus();
	
	const FArcaneHotfixEntry& Entry = PendingManifest->Entries[PendingFileIndex];
	
	// manifest 里的路径都是相对路径，拼到 manifest URL 的目录下
	const FString Url = PendingBaseUrl + Entry.Path;
	
	UE_LOG(LogArcaneHotfix, Log,
		TEXT("下载 (%d/%d): %s"),
		PendingFileIndex + 1,
		Total,
		*Url);
	
	StartHttpGet(Url, EHotfixRequest::File);
}

void UArcaneHotfixSubsystem::ApplyDownloadedPackage()
{
	if (!PendingManifest.IsValid() || PendingStagingDir.IsEmpty())
	{
		FailPending(TEXT("没有可安装的下载包"));
		return;
	}
	
	FString Message;
	
	// 安装器只认本地目录；下载层已经把文件全部放进 staging
	const bool bOk = ApplyFromLocalPackage(PendingStagingDir, bPendingForce, Message);
	
	const FString StagingDir = PendingStagingDir;
	
	if (bOk)
	{
		UE_LOG(LogArcaneHotfix, Display,
			TEXT("热更安装成功: %s"), *Message);
 
		// 安装成功，staging 已经复制到最终目录，可以删除
		IFileManager::Get().DeleteDirectory(
			*StagingDir, false, true);
	}
	else
	{
		// 安装失败时保留 staging，方便排查/重试
		UE_LOG(LogArcaneHotfix, Error,
			TEXT("热更安装失败: %s；缓存保留在 %s"),
			*Message,
			*StagingDir);
	}
	
	ResetDownloadState();
}

void UArcaneHotfixSubsystem::ResetDownloadState()
{
	PendingManifest.Reset();
	PendingManifestUrl.Empty();
	PendingBaseUrl.Empty();
	PendingStagingDir.Empty();
	PendingManifestJson.Empty();
	PendingFileIndex = INDEX_NONE;
	bPendingForce = false;
	bDownloadInFlight = false;
	PendingRequest = EHotfixRequest::None;
}

void UArcaneHotfixSubsystem::FailPending(const FString& Message)
{
	UE_LOG(LogArcaneHotfix, Error,
		TEXT("热更失败: %s"), *Message);
 
	if (!PendingStagingDir.IsEmpty())
	{
		UE_LOG(LogArcaneHotfix, Warning,
			TEXT("未完成缓存保留在: %s"),
			*PendingStagingDir);
	}
 
	Status.Progress = 0.0f;
	SetStatus(EArcaneHotfixState::Failed, Message);
	ResetDownloadState();
}

void UArcaneHotfixSubsystem::SetStatus(EArcaneHotfixState NewState, const FString& InMessage)
{
	Status.State = NewState;
	Status.Message = InMessage;
	
	PublishStatus();
}

void UArcaneHotfixSubsystem::PublishStatus()
{
	// 领域层只发数据，不关心订阅者是谁
	OnStatusChanged.Broadcast(Status);
}

bool UArcaneHotfixSubsystem::ApplyFromSource(IArcaneHotfixSource& Source, bool bForce, FString& OutMessage)
{
	FString Error;
	FString Json;
	
	if (!Source.LoadManifestText(Json, Error))
	{
		OutMessage = Error;
		
		return false;
	}
	
	FArcaneHotfixManifest Manifest;
	if (!Manifest.ParseFromJson(Json, Error))
	{
		OutMessage = Error;
		
		return false;
	}
	
	const FString AppVersion = GetBaseAppVersion();
	if (!Manifest.MinAppVersion.IsEmpty() && CompareVersions(AppVersion, Manifest.MinAppVersion) < 0)
	{
		OutMessage = FString::Printf(
			TEXT("客户端版本 %s 低于补丁要求 %s"),
			*AppVersion,
			*Manifest.MinAppVersion);
		return false;
	}
	
	FString InstalledVersion;
	TArray<FString> IgnoredFiles;
	ReadInstalled(InstalledVersion, IgnoredFiles);
	
	if (!bForce && !IgnoredFiles.IsEmpty() && CompareVersions(Manifest.Version, InstalledVersion) <= 0)
	{
		OutMessage = FString::Printf(
		   TEXT("已安装 %s，补丁 %s 不更新（force 可强制）"),
		   *InstalledVersion,
		   *Manifest.Version);
		return false;
	}
	
	// 先把所有文件读入内存并完成校验，再统一落盘。
	// Demo 体量足够；生产环境的大 Pak 应该流式校验+写入。
	struct FPendingFile
	{
		FString RelativePath;
		FString TargetPath;
		TArray<uint8> Data;
	};
	
	TArray<FPendingFile> Pending;
	TArray<FString> LuaModules;
	bool bHasPak = false;
	
	for (const FArcaneHotfixEntry& Entry : Manifest.Entries)
	{
		FString TargetPath;
		bool bIsPak = false;
		
		if (!ResolveTargetPath(Entry.Path, TargetPath, bIsPak))
		{
			OutMessage = FString::Printf(
			   TEXT("路径不合法: %s"), *Entry.Path);
			return false;
		}
		
		if (Entry.Sha1.IsEmpty())
		{
#if UE_BUILD_SHIPPING
			OutMessage = FString::Printf(
				TEXT("Shipping 包禁止无 hash 项: %s"),
				*Entry.Path);
			return false;
#else
			UE_LOG(LogArcaneHotfix, Warning,
				TEXT("开发模式未校验 hash: %s"),
				*Entry.Path);
#endif
		}
		
		TArray<uint8> Data;
		if (!Source.LoadFile(Entry.Path, Data, Error))
		{
			OutMessage = Error;
			return false;
		}
		
		if (!Entry.Sha1.IsEmpty() && !HashToHex(Data).Equals(Entry.Sha1, ESearchCase::IgnoreCase))
		{
			OutMessage = FString::Printf(
				TEXT("SHA1 校验失败: %s"),
				*Entry.Path);
			return false;
		}
		
		FPendingFile File;
		File.RelativePath = Entry.Path;
		File.TargetPath = TargetPath;
		File.Data = MoveTemp(Data);
		Pending.Add(MoveTemp(File));
		
		bHasPak |= bIsPak;
		
		if (Entry.Kind == TEXT("Lua"))
		{
			LuaModules.Add(ModuleNameFromEntry(Entry.Path));
		}
	}
	
	// 原子写：先写 .tmp，再 Move 到目标位置。
	// 这样中途失败不会把旧文件覆盖成半个新文件。
	for (FPendingFile& File : Pending)
	{
		IFileManager& FileManager = IFileManager::Get();
		
		FileManager.MakeDirectory(*FPaths::GetPath(File.TargetPath), true);
		
		const FString TempPath = File.TargetPath + TEXT(".tmp");
		
		const bool bSaved = FFileHelper::SaveArrayToFile(MakeConstArrayView64(File.Data.GetData(), File.Data.Num()), *TempPath);
		
		if (!bSaved || !FileManager.Move(*File.TargetPath, *TempPath, true, true))
		{
			FileManager.Delete(*TempPath, false, true, true);
			
			OutMessage = FString::Printf(
			   TEXT("写入失败: %s"),
			   *File.TargetPath);
			return false;
		}
	}
	
	TArray<FString> InstalledPaths;
	InstalledPaths.Reserve(Pending.Num());
	
	for (const FPendingFile& File : Pending)
	{
		InstalledPaths.Add(File.RelativePath);
	}
	
	if (!WriteInstalled(
		Manifest.Version,
		InstalledPaths))
	{
		OutMessage = TEXT("写入 installed.json 失败");
		return false;
	}
	
	// 只有安装成功才更新领域状态
	Status.InstalledVersion = Manifest.Version;
	Status.AvailableVersion = Manifest.Version;
	Status.bRestartRequired = bHasPak;
	
	if (LuaModules.Num() > 0)
	{
		ReloadLuaModules(LuaModules);
	}
	
	OutMessage = FString::Printf(
		TEXT("已安装 %s，共 %d 个文件%s"),
		*Manifest.Version,
		Pending.Num(),
		bHasPak
			? TEXT("；Pak 补丁需重启生效")
			: TEXT(""));
 
	return true;
}

void UArcaneHotfixSubsystem::ReloadLuaModules(const TArray<FString>& Modules)
{
	if (Modules.Num() == 0)
	{
		return;
	}
	
	if (!FModuleManager::Get().IsModuleLoaded(TEXT("UnLua")))
	{
		UE_LOG(LogArcaneHotfix, Warning,
			TEXT("UnLua 未加载，跳过 Lua 重载"));
		return;
	}
	
	UnLua::FLuaEnv* Env = IUnLuaModule::Get().GetEnv(GetGameInstance());
	
	if (!Env)
	{
		UE_LOG(LogArcaneHotfix, Warning,
			TEXT("UnLua Env 为空，跳过 Lua 重载"));
		return;
	}
	
	FString LuaRoot = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectPersistentDownloadDir(), TEXT("Content/Script")));
	LuaRoot.ReplaceInline(TEXT("\\"), TEXT("/"));
	
	// UnLua 的 LoadFromFileSystem 会优先读 PersistentDownloadDir，
	// 但 Lua 标准 searcher 在它之前，编辑器里原文件可能抢先命中。
	// 这里把补丁目录前置到 package.path，保证 PIE 和打包包一致。
	Env->DoString(
		FString::Printf(
			TEXT("package.path = [[%s/?.lua;]] .. package.path"),
			*LuaRoot),
		"ArcaneHotfixPath");
	
	FString ModuleList;
	for (const FString& Module : Modules)
	{
		if (!Module.IsEmpty())
		{
			ModuleList += FString::Printf(
			   TEXT("[[%s]],"), *Module);
		}
	}
	
	// 显式传模块名：
	// HotReload.reload() 无参时只比对原文件时间戳，
	// 补丁文件在另一个目录，时间戳比对会漏掉。
	const FString ReloadCode = FString::Printf(
		TEXT("require('UnLua.HotReload').reload({%s})"),
		*ModuleList);
	
	if (!Env->DoString(ReloadCode, "ArcaneHotfixReload"))
	{
		UE_LOG(LogArcaneHotfix, Error,
			TEXT("Lua 热重载失败，请查看 LogUnLua"));
	}
	else
	{
		UE_LOG(LogArcaneHotfix, Log,
			TEXT("Lua 已热重载: %s"), *ModuleList);
	}
}

bool UArcaneHotfixSubsystem::ReadInstalled(FString& OutVersion, TArray<FString>& OutFiles) const
{
	const FString Path = GetInstalledMarkerPath();
	if (!FPaths::FileExists(Path))
	{
		return false;
	}
	
	FString Json;
	if (!FFileHelper::LoadFileToString(Json, *Path))
	{
		return false;
	}
	
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		return false;
	}
	
	OutVersion = Root->GetStringField(TEXT("version"));
	
	const TArray<TSharedPtr<FJsonValue>>* FilesJson = nullptr;
	if (Root->TryGetArrayField(
		TEXT("files"), FilesJson) && FilesJson)
	{
		for (const TSharedPtr<FJsonValue>& Value : *FilesJson)
		{
			OutFiles.Add(Value->AsString());
		}
	}
 
	return true;
}

bool UArcaneHotfixSubsystem::WriteInstalled(const FString& Version, const TArray<FString>& Files) const
{
	FString Json;
 
	const TSharedRef<TJsonWriter<>> Writer =
		TJsonWriterFactory<>::Create(&Json);
 
	Writer->WriteObjectStart();
	Writer->WriteValue(TEXT("version"), Version);
	Writer->WriteArrayStart(TEXT("files"));
 
	for (const FString& File : Files)
	{
		Writer->WriteValue(File);
	}
 
	Writer->WriteArrayEnd();
	Writer->WriteObjectEnd();
	Writer->Close();
 
	const FString Path = GetInstalledMarkerPath();
	IFileManager::Get().MakeDirectory(
		*FPaths::GetPath(Path),
		true);
 
	return FFileHelper::SaveStringToFile(Json, *Path);
}

FString UArcaneHotfixSubsystem::GetInstalledMarkerPath() const
{
	return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Hotfix/installed.json"));
}

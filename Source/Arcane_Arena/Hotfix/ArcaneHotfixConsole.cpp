#include "ArcaneHotfixClientSettings.h"
#include "ArcaneHotfixSubsystem.h"

namespace
{
	UArcaneHotfixSubsystem* ResolveHotfixSubsystem(UWorld* World)
	{
		UGameInstance* GameInstance = World ? World->GetGameInstance() : nullptr;
		
		return GameInstance ? GameInstance->GetSubsystem<UArcaneHotfixSubsystem>() : nullptr;
	}
	
	void HotfixConsoleCheck(const TArray<FString>& Args, UWorld* World)
	{
		UArcaneHotfixSubsystem* Subsystem = ResolveHotfixSubsystem(World);
		
		if (!Subsystem)
		{
			UE_LOG(LogTemp, Error,
				TEXT("Hotfix: 没有 GameInstance"));
			return;
		}
		
		FString Url;
		bool bForce = false;
		
		// 参数：arcane.hotfix.check <url> [force]
		for (const FString& Arg : Args)
		{
			if (Arg.Equals(TEXT("force"), ESearchCase::IgnoreCase))
			{
				bForce = true;
			}
			else if (!Arg.IsEmpty())
			{
				Url = Arg;
			}
		}
		
		// 没传 URL 时依次回退到命令行覆盖和配置
		if (Url.IsEmpty())
		{
			FParse::Value(
			   FCommandLine::Get(),
			   TEXT("hotfixurl="),
			   Url);
		}
		
		if (Url.IsEmpty())
		{
			Url = GetDefault<
				UArcaneHotfixClientSettings>()->ManifestUrl;
		}
		
		if (Url.IsEmpty())
		{
			UE_LOG(LogTemp, Error,
				TEXT("用法: arcane.hotfix.check <manifestUrl> [force]"));
			return;
		}
		
		Subsystem->CheckForUpdate(Url, bForce);
	}
	
	void HotfixConsoleApply(const TArray<FString>& Args, UWorld* World)
	{
		UArcaneHotfixSubsystem* Subsystem = ResolveHotfixSubsystem(World);
		
		if (!Subsystem)
		{
			return;
		}
		
		FString Dir = FPaths::Combine(
			FPaths::ProjectSavedDir(),
			TEXT("HotfixInbox"));
 
		bool bForce = false;
		
		for (const FString& Arg : Args)
		{
			if (Arg.Equals(
				TEXT("force"),
				ESearchCase::IgnoreCase))
			{
				bForce = true;
			}
			else if (!Arg.IsEmpty())
			{
				Dir = Arg;
			}
		}
		
		if (FPaths::IsRelative(Dir))
		{
			Dir = FPaths::Combine(FPaths::ProjectDir(), Dir);
		}
 
		FString Message;
		const bool bOk = Subsystem->ApplyFromLocalPackage(
			Dir, bForce, Message);
 
		UE_LOG(LogTemp, Display,
			TEXT("[apply] %s: %s"),
			bOk ? TEXT("OK") : TEXT("FAIL"),
			*Message);
	}
	
	void HotfixConsoleClear(const TArray<FString>& Args, UWorld* World)
	{
		if (UArcaneHotfixSubsystem* Subsystem = ResolveHotfixSubsystem(World))
		{
			FString Message;
			Subsystem->ClearInstalled(Message);
			
			UE_LOG(LogTemp, Display,
			   TEXT("[clear] %s"), *Message);
		}
	}
	
	void HotfixConsoleVersion(
		const TArray<FString>& Args,
		UWorld* World)
	{
		if (const UArcaneHotfixSubsystem* Subsystem =
			ResolveHotfixSubsystem(World))
		{
			UE_LOG(LogTemp, Display,
				TEXT("Content version: %s"),
				*Subsystem->GetInstalledVersion());
		}
	}
}

// 这些命令在 Development 包可用；Shipping 控制台默认不可用
static FAutoConsoleCommandWithWorldAndArgs GArcaneHotfixCheckCommand(
	TEXT("arcane.hotfix.check"),
	TEXT("arcane.hotfix.check <manifestUrl> [force]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		&HotfixConsoleCheck));
 
static FAutoConsoleCommandWithWorldAndArgs GArcaneHotfixApplyCommand(
	TEXT("arcane.hotfix.apply"),
	TEXT("arcane.hotfix.apply [dir] [force]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		&HotfixConsoleApply));
 
static FAutoConsoleCommandWithWorldAndArgs GArcaneHotfixClearCommand(
	TEXT("arcane.hotfix.clear"),
	TEXT("arcane.hotfix.clear"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		&HotfixConsoleClear));
 
static FAutoConsoleCommandWithWorldAndArgs GArcaneHotfixVersionCommand(
	TEXT("arcane.hotfix.version"),
	TEXT("arcane.hotfix.version"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		&HotfixConsoleVersion));

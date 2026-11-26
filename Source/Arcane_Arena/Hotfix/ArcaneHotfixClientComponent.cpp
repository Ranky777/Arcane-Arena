// Fill out your copyright notice in the Description page of Project Settings.


#include "ArcaneHotfixClientComponent.h"

#include "ArcaneHotfixClientSettings.h"
#include "ArcaneHotfixStatusWidget.h"
#include "ArcaneHotfixSubsystem.h"
#include "Framework/ArcaneGameState.h"
#include "LuaEnv.h"
#include "Misc/Paths.h"
#include "UnLuaManager.h"
#include "UnLuaModule.h"


// Sets default values for this component's properties
UArcaneHotfixClientComponent::UArcaneHotfixClientComponent()
{
	// Set this component to be initialized when the game starts, and to be ticked every frame.  You can turn these features
	// off to improve performance if you don't need them.
	PrimaryComponentTick.bCanEverTick = false;
}


// Called when the game starts
void UArcaneHotfixClientComponent::BeginPlay()
{
	Super::BeginPlay();

	// 服务器端的 PC 也会执行 BeginPlay；
	// 只有本地 Controller 才需要 UI 和自动检查。
	if (!IsLocalClient())
	{
		return;
	}
	
	UArcaneHotfixSubsystem* Subsystem = GetHotfixSubsystem();
	if (Subsystem == nullptr)
	{
		return;
	}
	
	// 订阅领域状态：领域层只广播数据，不关心 UI
	Subsystem->OnStatusChanged.AddDynamic(this, &ThisClass::HandleStatusChanged);
	
	const UArcaneHotfixClientSettings* Settings = GetDefault<UArcaneHotfixClientSettings>();
	
	// 创建状态 Widget 是产品配置；bShowStatusWidget=false 时完全静默
	if (Settings != nullptr && Settings->bShowStatusWidget)
	{
		CreateStatusWidget();
		
		// 绑定晚于领域初始化时，主动拉一次快照
		if (StatusWidget.IsValid())
		{
			StatusWidget->SetStatus(Subsystem->GetStatus());
		}
	}
	
	// 自动检查节奏由客户端策略决定
	ScheduleChecks();
}

void UArcaneHotfixClientComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	// PC 被销毁/切关卡时清理资源
	if (UWorld* World = GetWorld())
	{
		FTimerManager& TimerManager = World->GetTimerManager();
		TimerManager.ClearTimer(InitialCheckTimer);
		TimerManager.ClearTimer(RepeatCheckTimer);
	}
	
	// 解绑动态委托，避免领域层持有已销毁组件
	if (UArcaneHotfixSubsystem* Subsystem = GetHotfixSubsystem())
	{
		Subsystem->OnStatusChanged.RemoveDynamic(this, &ThisClass::HandleStatusChanged);
	}
	
	DestroyStatusWidget();
	
	Super::EndPlay(EndPlayReason);
}

void UArcaneHotfixClientComponent::CheckNow()
{
	UArcaneHotfixSubsystem* Subsystem = GetHotfixSubsystem();
	if (Subsystem == nullptr)
	{
		return;
	}
	
	const FString Url = ResolveManifestUrl();
	if (Url.IsEmpty())
	{
		UE_LOG(LogTemp, Warning,
		   TEXT("Hotfix: ManifestUrl 未配置"));
		return;
	}
	
	// 手动检查不受 Warmup 限制；这是明确的调试/按钮行为
	Subsystem->CheckForUpdate(Url, false);
}

void UArcaneHotfixClientComponent::HandleStatusChanged(const FArcaneHotfixStatus& Status)
{
	if (!StatusWidget.IsValid())
	{
		CreateStatusWidget();
	}
 
	if (StatusWidget.IsValid())
	{
		StatusWidget->SetStatus(Status);
	}
}

bool UArcaneHotfixClientComponent::IsLocalClient() const
{
	const APlayerController* PC = Cast<APlayerController>(GetOwner());
	
	return PC && PC->IsLocalController();
}

bool UArcaneHotfixClientComponent::IsSafeToAutoCheck() const
{
	const UWorld* World = GetWorld();
	
	const AArcaneGameState* GameState = World ? World->GetGameState<AArcaneGameState>() : nullptr;
	
	// GameState 尚未复制到位时，按“可以检查”处理；
	// 真正的战斗阶段会被下一轮检查拦住。
	if (!GameState)
	{
		return true;
	}
	
	// 只在 Warmup/大厅阶段自动检查。
	// Playing / RoundEnd / MatchEnd 期间跳过，避免局内热更换逻辑。
	return GameState->MatchPhase == EArcaneMatchPhase::Warmup;
}

UArcaneHotfixSubsystem* UArcaneHotfixClientComponent::GetHotfixSubsystem() const
{
	UGameInstance* GameInstance = GetOwner() ? GetOwner()->GetGameInstance() : nullptr;
	
	return GameInstance ? GameInstance->GetSubsystem<UArcaneHotfixSubsystem>() : nullptr;
}

FString UArcaneHotfixClientComponent::ResolveManifestUrl() const
{
	FString Url;
	
	// QA/演示覆盖：
	// Arcane_Arena.exe -hotfixurl=http://host:8000/manifest.json
	if (FParse::Value(FCommandLine::Get(), TEXT("hotfixurl="), Url) && !Url.IsEmpty())
	{
		return Url;
	}
	
	const UArcaneHotfixClientSettings* Settings = GetDefault<UArcaneHotfixClientSettings>();
	
	return Settings ? Settings->ManifestUrl : FString();
}

void UArcaneHotfixClientComponent::ScheduleChecks()
{
	const UArcaneHotfixClientSettings* Settings = GetDefault<UArcaneHotfixClientSettings>();
	
	if (Settings == nullptr || !Settings->bAutoCheckOnStartup)
	{
		return;
	}
	
	if (ResolveManifestUrl().IsEmpty())
	{
		UE_LOG(LogTemp, Warning,
			TEXT("Hotfix: 自动检查已开启，但 ManifestUrl 为空"));
		return;
	}
	
	UWorld* World = GetWorld();
	if (World == nullptr)
	{
		return;
	}
	
	FTimerManager& TimerManager = World->GetTimerManager();
	
	// 第一次检查延迟执行，让主菜单/GameState 先完成初始化
	TimerManager.SetTimer(InitialCheckTimer, this, &ThisClass::RunScheduledCheck, FMath::Max(0.1f, Settings->InitialCheckDelaySeconds), false);
	
	// 周期检查由配置决定；0 表示只在启动时检查一次
	if (Settings->CheckIntervalSeconds > 0.0f)
	{
		TimerManager.SetTimer(
			RepeatCheckTimer,
			this,
			&ThisClass::RunScheduledCheck,
			Settings->CheckIntervalSeconds,
			true);
	}
}

void UArcaneHotfixClientComponent::RunScheduledCheck()
{
	// 自动检查的“安全窗口”判断在这里，不在领域层
	if (!IsSafeToAutoCheck())
	{
		return;
	}
	
	UArcaneHotfixSubsystem* Subsystem = GetHotfixSubsystem();
	if (Subsystem == nullptr || Subsystem->IsBusy())
	{
		return;
	}
	
	const FString Url = ResolveManifestUrl();
	if (!Url.IsEmpty())
	{
		Subsystem->CheckForUpdate(Url, false);
	}
}

void UArcaneHotfixClientComponent::CreateStatusWidget()
{
	if (StatusWidget.IsValid())
	{
		return;
	}
	
	const UArcaneHotfixClientSettings* Settings = GetDefault<UArcaneHotfixClientSettings>();
	
	if (Settings == nullptr || !Settings->bShowStatusWidget)
	{
		return;
	}
	
	APlayerController* PC = Cast<APlayerController>(GetOwner());
	
	if (PC == nullptr)
	{
		return;
	}
	
	// 软类引用：配置里指定 WBP，C++ 不写死资产路径
	UClass* WidgetClass = Settings->StatusWidgetClass.LoadSynchronous();
	
	if (WidgetClass == nullptr)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("Hotfix: StatusWidgetClass 未配置或加载失败"));
		return;
	}
	
	UArcaneHotfixStatusWidget* Widget =
		CreateWidget<UArcaneHotfixStatusWidget>(
			PC,
			TSubclassOf<UUserWidget>(WidgetClass));
	
	if (Widget == nullptr)
	{
		return;
	}
	
	// 状态指示器不应该挡住菜单/战斗输入
	Widget->SetVisibility(ESlateVisibility::HitTestInvisible);
	Widget->AddToViewport(1000);
	StatusWidget = Widget;

	// 不依赖创建瞬间的自动绑定：如果没绑上，走 UnLua 正常 Bind 管线补一次
	BindStatusWidgetLua(Widget);
}

void UArcaneHotfixClientComponent::BindStatusWidgetLua(UArcaneHotfixStatusWidget* Widget)
{
	if (!Widget)
	{
		return;
	}

	UGameInstance* GameInstance =
		GetOwner() ? GetOwner()->GetGameInstance() : nullptr;

	if (!GameInstance)
	{
		return;
	}

	IUnLuaModule& UnLuaModule = IUnLuaModule::Get();

	if (!UnLuaModule.IsActive())
	{
		UnLuaModule.SetActive(true);
	}

	UnLua::FLuaEnv* Env = UnLuaModule.GetEnv(GameInstance);
	if (!Env)
	{
		UE_LOG(LogTemp, Warning, TEXT("Hotfix: UnLua Env 为空，状态 Widget 未绑定 Lua"));
		return;
	}

	// 先让 require 能命中补丁目录；没有补丁时会自然回退到 Pak 里的基础 Lua
	FString LuaRoot = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(
			FPaths::ProjectPersistentDownloadDir(),
			TEXT("Content/Script")));
	LuaRoot.ReplaceInline(TEXT("\\"), TEXT("/"));

	Env->DoString(
		FString::Printf(
			TEXT("package.path = [[%s/?.lua;]] .. package.path"),
			*LuaRoot),
		"ArcaneHotfixStatusWidgetPath");

	// BlueprintImplementableEvent 在 Lua 未绑定时会返回空字符串 / A=0。
	// 用它判断自动绑定是否真的生效，避免直接调用 UnLua 私有注册表接口。
	const bool bAutoBound =
		!Widget->GetStatusText().IsEmpty()
		|| Widget->GetStatusColor().A > 0.0f;

	if (bAutoBound)
	{
		return;
	}

	if (!Env->GetManager()->Bind(Widget, TEXT("Game.UI.HotfixStatus")))
	{
		UE_LOG(LogTemp, Warning,
			TEXT("Hotfix: 状态 Widget 手动绑定 Game.UI.HotfixStatus 失败"));
	}
}

void UArcaneHotfixClientComponent::DestroyStatusWidget()
{
	if (StatusWidget.IsValid())
	{
		StatusWidget->RemoveFromParent();
		StatusWidget.Reset();
	}
}

// M3.1 PIE 자동화 테스트: AgentWingman.PIE.* (M3.2: HoldPosition·방어 BT·적 대상, M3.3: 수류탄, M3.4: CastAbility, M3.7: 상태 표시, M3.6: 출처·자동 방어·복합 명령 재생, M3.8: 따라다니기, M3.10: 동료 색, M3.11: 이동 중 반격·탄약, M3.13: 음성 입력, M3.14: 음성 대답·잡담 추가)
// 전용 경험으로 맵을 PIE에 띄우고, 사용자와 같은 콘솔 명령을 넣은 뒤 로그와 엔진 상태로 판정한다. 화면 없이(-nullrhi) 돈다.
// 경험·봇 수는 메모리의 설정값만 바꾸고 끝나면 되돌린다. 공급자는 Mock으로 고정해 LLM을 부르지 않는다.
// 모든 대기에 제한 시간이 있다. 기다리는 로그가 오지 않으면 실패로 끝내고 PIE를 정리한다.
// 화면 표시(답변·실패 이유)와 움직임의 자연스러움은 여기서 보지 않는다.

#include "AIController.h"
#include "Blueprint/AIBlueprintHelperLibrary.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetLayoutLibrary.h"
#include "Blueprint/WidgetTree.h"
#include "Components/TextBlock.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "Abilities/GameplayAbilityTargetTypes.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BehaviorTreeComponent.h"
#include "BehaviorTree/BlackboardComponent.h"
#include "BrainComponent.h"
#include "Character/LyraHealthComponent.h"
#include "Development/LyraDeveloperSettings.h"
#include "Editor.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerStart.h"
#include "GameFramework/PlayerState.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "GenericPlatform/GenericPlatformInputDeviceMapper.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HttpPath.h"
#include "HttpServerModule.h"
#include "HttpServerRequest.h"
#include "HttpServerResponse.h"
#include "IHttpRouter.h"
#include "InputCoreTypes.h"
#include "InputKeyEventArgs.h"
#include "Internationalization/Regex.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/OutputDevice.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "Navigation/PathFollowingComponent.h"
#include "NavigationData.h"
#include "NavigationPath.h"
#include "Materials/MaterialInterface.h"
#include "NavigationSystem.h"
#include "Components/CapsuleComponent.h"
#include "PlayInEditorDataTypes.h"
#include "Settings/LevelEditorPlaySettings.h"
#include "Teams/LyraTeamSubsystem.h"
#include "Tests/AutomationEditorCommon.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace AgentWingman::PIETests
{
	const TCHAR* const MapPackage = TEXT("/ShooterMaps/Maps/L_Convolution_Blockout");
	const TCHAR* const ExperienceName = TEXT("B_AgentWingman_ControlPoints");
	const TCHAR* const VanillaExperienceName = TEXT("B_LyraShooterGame_ControlPoints");
	const TCHAR* const DefenseTreeName = TEXT("BT_AgentWingman_Defend");
	const TCHAR* const LyraBotTreeName = TEXT("BT_Lyra_Shooter_ControlPoint_Bot");
	const TCHAR* const LyraBotControllerClassName = TEXT("B_AI_Controller_LyraShooter_ControlPoint_C");
	const TCHAR* const WingmanControllerClassName = TEXT("B_AI_Controller_AgentWingman_C");

	/** LogAgentWingman 줄만 시각과 함께 모은다. */
	class FLogCapture : public FOutputDevice
	{
	public:
		struct FLine
		{
			FString Text;
			double Seconds = 0.0;
		};

		FLogCapture() { GLog->AddOutputDevice(this); }
		virtual ~FLogCapture() override { GLog->RemoveOutputDevice(this); }

		virtual void Serialize(const TCHAR* V, ELogVerbosity::Type Verbosity, const FName& Category) override
		{
			if (Category == TEXT("LogAgentWingman"))
			{
				FScopeLock Lock(&Mutex);
				Lines.Add({ V, FPlatformTime::Seconds() });
			}
		}
		virtual bool CanBeUsedOnAnyThread() const override { return true; }
		virtual bool CanBeUsedOnMultipleThreads() const override { return true; }

		TArray<FLine> GetLines() const
		{
			FScopeLock Lock(&Mutex);
			return Lines;
		}

	private:
		mutable FCriticalSection Mutex;
		TArray<FLine> Lines;
	};

	/** 콘솔 변수를 바꾸고 소멸할 때 원래 값으로 되돌린다. 우선순위는 건드리지 않는다(뒤의 설정 변경을 막지 않게). */
	class FScopedCVars
	{
	public:
		~FScopedCVars()
		{
			for (const TPair<FString, FString>& Pair : Originals)
			{
				if (IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(*Pair.Key))
				{
					Variable->SetWithCurrentPriority(*Pair.Value);
				}
			}
		}

		bool Set(const FString& Name, const FString& Value)
		{
			IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(*Name);
			if (!Variable)
			{
				return false;
			}
			if (!Originals.Contains(Name))
			{
				Originals.Add(Name, Variable->GetString());
			}
			Variable->SetWithCurrentPriority(*Value);
			return true;
		}

	private:
		TMap<FString, FString> Originals;
	};

	/** 시험마다 다른 PIE 조건. */
	struct FPIEOptions
	{
		/** Lyra 봇 수(동료는 별도). */
		int32 NumBots = 0;
		/** false면 모든 봇(동료 포함)이 쏘지 않는다. 적이 시험 대상을 먼저 죽이지 않게 할 때. */
		bool bBotsAttack = true;
		/** true면 바닐라 거점 경험. 동료·내비메시 재빌드가 없으므로 그 로그를 기다리지 않는다. */
		bool bVanillaExperience = false;
		/** false면 동료 색 설정(WingmanDisplayAsset)을 WingmanTintAsset으로 바꾼다(비우면 끔). */
		bool bWingmanTint = true;
		FString WingmanTintAsset;
	};

	/** 동료 색 설정을 메모리에서만 바꾸고 소멸할 때 되돌린다. 런타임 모듈을 링크하지 않으므로 리플렉션으로 바꾼다. */
	class FScopedWingmanTint
	{
	public:
		explicit FScopedWingmanTint(bool bChange, const FString& NewAsset)
		{
			const UClass* Class = bChange ? FindObject<UClass>(nullptr, TEXT("/Script/AgentWingmanRuntime.AIAgentSettings")) : nullptr;
			Property = Class ? CastField<FSoftObjectProperty>(Class->FindPropertyByName(TEXT("WingmanDisplayAsset"))) : nullptr;
			if (Property)
			{
				Settings = Class->GetDefaultObject();
				OldValue = Property->GetPropertyValue_InContainer(Settings.Get());
				Property->SetPropertyValue_InContainer(Settings.Get(), FSoftObjectPtr(FSoftObjectPath(NewAsset)));
			}
		}
		~FScopedWingmanTint()
		{
			if (UObjectInitialized() && Property && Settings.IsValid())
			{
				Property->SetPropertyValue_InContainer(Settings.Get(), OldValue);
			}
		}

	private:
		const FSoftObjectProperty* Property = nullptr;
		TWeakObjectPtr<UObject> Settings;
		FSoftObjectPtr OldValue;
	};

	/** 경험·봇 설정을 메모리에서만 지정하고 소멸할 때 되돌린다(SaveConfig를 부르지 않는다). */
	class FScopedLyraSettings
	{
	public:
		explicit FScopedLyraSettings(const FPIEOptions& Options)
		{
			ULyraDeveloperSettings* Settings = GetMutableDefault<ULyraDeveloperSettings>();
			OldExperience = Settings->ExperienceOverride;
			bOldOverrideBotCount = Settings->bOverrideBotCount;
			OldNumBots = Settings->OverrideNumPlayerBotsToSpawn;
			bOldBotsAttack = Settings->bAllowPlayerBotsToAttack;

			Settings->ExperienceOverride = FPrimaryAssetId(TEXT("LyraExperienceDefinition"), Options.bVanillaExperience ? VanillaExperienceName : ExperienceName);
			Settings->bOverrideBotCount = true;
			Settings->OverrideNumPlayerBotsToSpawn = Options.NumBots;
			Settings->bAllowPlayerBotsToAttack = Options.bBotsAttack;
		}
		~FScopedLyraSettings()
		{
			if (UObjectInitialized())
			{
				ULyraDeveloperSettings* Settings = GetMutableDefault<ULyraDeveloperSettings>();
				Settings->ExperienceOverride = OldExperience;
				Settings->bOverrideBotCount = bOldOverrideBotCount;
				Settings->OverrideNumPlayerBotsToSpawn = OldNumBots;
				Settings->bAllowPlayerBotsToAttack = bOldBotsAttack;
			}
		}

	private:
		FPrimaryAssetId OldExperience;
		bool bOldOverrideBotCount = false;
		int32 OldNumBots = 0;
		bool bOldBotsAttack = true;
	};

	/** 시험 하나의 상태. 마지막 latent command가 사라질 때 로그 장치·변수·설정이 함께 되돌아간다. */
	struct FContext
	{
		FContext(FAutomationTestBase& InTest, const FPIEOptions& Options) : Test(InTest), LyraSettings(Options), WingmanTint(!Options.bWingmanTint, Options.WingmanTintAsset) {}

		FAutomationTestBase& Test;
		FLogCapture Log;
		FScopedCVars CVars;
		FScopedLyraSettings LyraSettings;
		FScopedWingmanTint WingmanTint;
		/** 다음에 볼 로그 줄. WaitLog가 찾은 줄 다음으로 옮긴다. */
		int32 Cursor = 0;
		/** 마지막으로 찾은 줄의 시각. */
		double LastMatchSeconds = 0.0;
		/** 앞 단계가 실패하면 남은 단계를 건너뛴다. */
		bool bAborted = false;

		void Fail(const FString& Message)
		{
			Test.AddError(Message);
			bAborted = true;
		}

		UWorld* GetPlayWorld() const { return GEditor ? GEditor->PlayWorld.Get() : nullptr; }

		AAIController* FindWingman() const { return FindAIController(WingmanControllerClassName); }
		/** 전용 경험·바닐라 경험의 Lyra 거점 봇. */
		AAIController* FindLyraBot() const { return FindAIController(LyraBotControllerClassName); }

		AAIController* FindAIController(const TCHAR* ClassName) const
		{
			if (UWorld* World = GetPlayWorld())
			{
				for (TActorIterator<AAIController> It(World); It; ++It)
				{
					if (It->GetClass()->GetName() == ClassName)
					{
						return *It;
					}
				}
			}
			return nullptr;
		}
	};

	/** 시험 단계. 끝나면 true. 실패는 Context.Fail로 알린다. */
	struct FScriptStep
	{
		FString Description;
		TFunction<bool(FContext&)> Update;
		double TimeoutSeconds = 0.0;
	};

	/** 로그에서 정규식에 맞는 줄을 기다린다(커서 뒤만). */
	FScriptStep WaitLog(const FString& Pattern, double TimeoutSeconds)
	{
		return { FString::Printf(TEXT("log /%s/"), *Pattern), [Pattern](FContext& Context)
		{
			const TArray<FLogCapture::FLine> Lines = Context.Log.GetLines();
			const FRegexPattern Regex(Pattern);
			for (int32 Index = Context.Cursor; Index < Lines.Num(); ++Index)
			{
				if (FRegexMatcher(Regex, Lines[Index].Text).FindNext())
				{
					Context.Cursor = Index + 1;
					Context.LastMatchSeconds = Lines[Index].Seconds;
					Context.Test.AddInfo(FString::Printf(TEXT("seen: %s"), *Lines[Index].Text));
					return true;
				}
			}
			return false;
		}, TimeoutSeconds };
	}

	/** 한 번 실행하고 바로 다음 단계로 간다. */
	FScriptStep Do(const FString& Description, TFunction<void(FContext&)> Action)
	{
		return { Description, [Action = MoveTemp(Action)](FContext& Context) { Action(Context); return true; }, 0.0 };
	}

	/** 게임 콘솔과 같은 명령을 PIE 월드에 넣는다. */
	FScriptStep Exec(const FString& Command)
	{
		return Do(Command, [Command](FContext& Context)
		{
			UWorld* World = Context.GetPlayWorld();
			if (!World || !GEngine->Exec(World, *Command))
			{
				Context.Fail(FString::Printf(TEXT("console command not handled: %s"), *Command));
			}
		});
	}

	FScriptStep SetCVar(const FString& Name, const FString& Value)
	{
		return Do(Name + TEXT(" ") + Value, [Name, Value](FContext& Context)
		{
			if (!Context.CVars.Set(Name, Value))
			{
				Context.Fail(FString::Printf(TEXT("console variable not found: %s"), *Name));
			}
		});
	}

	/** 조건이 참이 될 때까지 기다린다. */
	FScriptStep Until(const FString& Description, double TimeoutSeconds, TFunction<bool(FContext&)> Condition)
	{
		return { Description, MoveTemp(Condition), TimeoutSeconds };
	}

	/** 시간만 보낸다(이동 중 상황을 만들 때). */
	FScriptStep Wait(double Seconds)
	{
		TSharedRef<double> EndSeconds = MakeShared<double>(0.0);
		return { FString::Printf(TEXT("wait %.1fs"), Seconds), [EndSeconds, Seconds](FContext&)
		{
			const double Now = FPlatformTime::Seconds();
			if (*EndSeconds == 0.0)
			{
				*EndSeconds = Now + Seconds;
			}
			return Now >= *EndSeconds;
		}, Seconds + 5.0 };
	}

	/** 지금까지의 로그에 이 글자가 든 줄이 없어야 한다. */
	FScriptStep ExpectNoLog(const FString& Text)
	{
		return Do(TEXT("no log: ") + Text, [Text](FContext& Context)
		{
			for (const FLogCapture::FLine& Line : Context.Log.GetLines())
			{
				if (Line.Text.Contains(Text, ESearchCase::CaseSensitive))
				{
					Context.Test.AddError(FString::Printf(TEXT("unexpected log: %s"), *Line.Text));
				}
			}
		});
	}

	/** 동료의 BT가 돌고 있어야 한다. */
	FScriptStep ExpectBehaviorTreeRunning()
	{
		return Do(TEXT("BT running"), [](FContext& Context)
		{
			const AAIController* Wingman = Context.FindWingman();
			const UBrainComponent* Brain = Wingman ? Wingman->GetBrainComponent() : nullptr;
			Context.Test.TestTrue(TEXT("BT is running"), Brain && Brain->IsRunning());
		});
	}

	/** 지금 도는 BT의 이름. 멈춰 있으면 빈 문자열. */
	FString GetRunningTreeName(const AAIController* Controller)
	{
		const UBehaviorTreeComponent* Component = Controller ? Cast<UBehaviorTreeComponent>(Controller->GetBrainComponent()) : nullptr;
		const UBehaviorTree* Tree = Component && Component->IsRunning() ? Component->GetRootTree() : nullptr;
		return Tree ? Tree->GetName() : FString();
	}

	/** 교전 진단용 한 줄: 표적, 적과의 각도, 체력, 무기 탄약. 탄약은 비공개 Lyra 클래스라 리플렉션으로 읽는다. */
	FString DescribeCombat(const AAIController* Controller, const APawn* Enemy)
	{
		const APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
		if (!Pawn)
		{
			return TEXT("no pawn");
		}
		const UBlackboardComponent* Blackboard = Controller->GetBlackboardComponent();
		const UObject* Target = Blackboard ? Blackboard->GetValueAsObject(TEXT("TargetEnemy")) : nullptr;
		const ULyraHealthComponent* Health = ULyraHealthComponent::FindHealthComponent(Pawn);
		const double EnemyYaw = Enemy ? (Enemy->GetActorLocation() - Pawn->GetActorLocation()).Rotation().Yaw : 0.0;
		FString Ammo;
		for (const UActorComponent* Component : Controller->GetComponents())
		{
			const FArrayProperty* Slots = Component && Component->GetClass()->GetName().Contains(TEXT("QuickBar"))
				? CastField<FArrayProperty>(Component->GetClass()->FindPropertyByName(TEXT("Slots"))) : nullptr;
			const FObjectPropertyBase* SlotProperty = Slots ? CastField<FObjectPropertyBase>(Slots->Inner) : nullptr;
			if (!SlotProperty)
			{
				continue;
			}
			FScriptArrayHelper Helper(Slots, Slots->ContainerPtrToValuePtr<void>(Component));
			for (int32 Index = 0; Index < Helper.Num(); ++Index)
			{
				const UObject* Item = SlotProperty->GetObjectPropertyValue(Helper.GetRawPtr(Index));
				const FProperty* StatTags = Item ? Item->GetClass()->FindPropertyByName(TEXT("StatTags")) : nullptr;
				if (StatTags)
				{
					StatTags->ExportTextItem_InContainer(Ammo, Item, nullptr, nullptr, PPF_None);
				}
			}
		}
		return FString::Printf(TEXT("target=%s enemyAngle=%.0f health=%.0f bt=%s ammo=%s"), *GetNameSafe(Target),
			FMath::FindDeltaAngleDegrees(static_cast<double>(Controller->GetControlRotation().Yaw), EnemyYaw), Health ? Health->GetHealth() : -1.f,
			*GetRunningTreeName(Controller), *Ammo.Replace(TEXT("Lyra.ShooterGame.Weapon."), TEXT("")));
	}

	/** 탄창에 남은 탄약. 0이 되면 스택이 지워져 글자가 없다. 무기가 없으면(탄창 크기도 없음) -1. */
	int32 GetMagazineAmmo(const AAIController* Controller)
	{
		const FString Text = DescribeCombat(Controller, nullptr);
		if (!Text.Contains(TEXT("\"MagazineSize\"")))
		{
			return -1;
		}
		const FString Key = TEXT("\"MagazineAmmo\"),StackCount=");
		const int32 Start = Text.Find(Key);
		return Start == INDEX_NONE ? 0 : FCString::Atoi(*Text.Mid(Start + Key.Len()));
	}

	/** 동료가 전용 방어 BT를 돌고 있어야 한다. */
	FScriptStep ExpectDefending()
	{
		return Do(TEXT("defense BT running"), [](FContext& Context)
		{
			Context.Test.TestEqual(TEXT("running BT"), GetRunningTreeName(Context.FindWingman()), FString(DefenseTreeName));
		});
	}

	/** 전용 방어 BT가 돌 때까지 기다린다. 이동 중에도 켜져 있어 시작 로그가 새로 찍히지 않을 수 있으므로 상태를 본다. */
	FScriptStep WaitDefending(double TimeoutSeconds = 2.0)
	{
		return Until(TEXT("defense BT running"), TimeoutSeconds, [](FContext& Context) { return GetRunningTreeName(Context.FindWingman()) == DefenseTreeName; });
	}

	/** Seconds 동안 동료가 처음 자리에서 MaxDriftCm 넘게 벗어나지 않아야 한다. 도중에 폰이 바뀌면 조건 불성립으로 끝낸다. */
	FScriptStep ExpectStaysFor(double Seconds, double MaxDriftCm = 100.0)
	{
		struct FState
		{
			TWeakObjectPtr<APawn> Pawn;
			FVector Origin = FVector::ZeroVector;
			double EndSeconds = 0.0;
			double MaxDrift = 0.0;
		};
		TSharedRef<FState> State = MakeShared<FState>();
		return { FString::Printf(TEXT("stays for %.0fs"), Seconds), [State, Seconds, MaxDriftCm](FContext& Context)
		{
			const AAIController* Wingman = Context.FindWingman();
			APawn* Pawn = Wingman ? Wingman->GetPawn() : nullptr;
			if (State->EndSeconds == 0.0)
			{
				State->Pawn = Pawn;
				State->Origin = Pawn ? Pawn->GetActorLocation() : FVector::ZeroVector;
				State->EndSeconds = FPlatformTime::Seconds() + Seconds;
			}
			if (!Pawn || Pawn != State->Pawn.Get())
			{
				Context.Fail(TEXT("condition not met: wingman pawn is gone while watching its position (not a verdict)"));
				return true;
			}
			State->MaxDrift = FMath::Max(State->MaxDrift, FVector::Dist2D(Pawn->GetActorLocation(), State->Origin));
			if (FPlatformTime::Seconds() < State->EndSeconds)
			{
				return false;
			}
			Context.Test.AddInfo(FString::Printf(TEXT("max drift over %.0fs: %.1fcm"), Seconds, State->MaxDrift));
			Context.Test.TestTrue(FString::Printf(TEXT("max drift %.1fcm <= %.0fcm"), State->MaxDrift, MaxDriftCm), State->MaxDrift <= MaxDriftCm);
			return true;
		}, Seconds + 5.0 };
	}

	/** 콘솔 AgentWingman.Debug.Plan: 단계 JSON을 그대로 넣는다. */
	FScriptStep ExecPlan(const FString& StepsJson)
	{
		return Exec(FString::Printf(TEXT("AgentWingman.Debug.Plan {\"reply\":\"ok\",\"steps\":[%s]}"), *StepsJson));
	}

	/** 동료가 이동 중일 때까지 기다린다(이동 상태 + 실제 속도). */
	FScriptStep WaitMoving(double TimeoutSeconds)
	{
		return Until(TEXT("wingman moving"), TimeoutSeconds, [](FContext& Context)
		{
			const AAIController* Wingman = Context.FindWingman();
			const APawn* Pawn = Wingman ? Wingman->GetPawn() : nullptr;
			return Pawn && Wingman->GetMoveStatus() == EPathFollowingStatus::Moving && Pawn->GetVelocity().Size2D() > 50.0;
		});
	}

	/** 지금 동료가 이동 중이어야 한다. */
	FScriptStep ExpectMoving()
	{
		return Do(TEXT("wingman still moving"), [](FContext& Context)
		{
			const AAIController* Wingman = Context.FindWingman();
			const APawn* Pawn = Wingman ? Wingman->GetPawn() : nullptr;
			const int32 Status = Wingman ? static_cast<int32>(Wingman->GetMoveStatus()) : -1;
			const double Speed = Pawn ? Pawn->GetVelocity().Size2D() : 0.0;
			Context.Test.TestTrue(FString::Printf(TEXT("wingman is moving (status=%d speed=%.0f)"), Status, Speed), Status == EPathFollowingStatus::Moving && Speed > 50.0);
		});
	}

	/** 콘솔 AgentWingman.Debug.Plan: 대상들로 차례로 이동하는 계획. */
	FScriptStep ExecMovePlan(const TArray<FString>& TargetIds)
	{
		TArray<FString> Steps;
		for (const FString& TargetId : TargetIds)
		{
			Steps.Add(FString::Printf(TEXT("{\"action\":\"MoveToTarget\",\"targetId\":\"%s\"}"), *TargetId));
		}
		return Exec(FString::Printf(TEXT("AgentWingman.Debug.Plan {\"reply\":\"ok\",\"steps\":[%s]}"), *FString::Join(Steps, TEXT(","))));
	}

	/** 측정 파일(Saved/AgentWingman/Metrics)에 있는 step 줄 전부. */
	TArray<FString> ReadStepMetricLines()
	{
		const FString Dir = FPaths::ProjectSavedDir() / TEXT("AgentWingman") / TEXT("Metrics");
		TArray<FString> Files;
		IFileManager::Get().FindFiles(Files, *(Dir / TEXT("metrics_*.jsonl")), true, false);
		TArray<FString> StepLines;
		for (const FString& File : Files)
		{
			TArray<FString> Lines;
			FFileHelper::LoadFileToStringArray(Lines, *(Dir / File));
			StepLines.Append(Lines.FilterByPredicate([](const FString& Line) { return Line.Contains(TEXT("\"event\":\"step\"")); }));
		}
		return StepLines;
	}

	/** 단계를 차례로 돌린다. 기다릴 것이 없으면 한 틱에 여러 단계를 끝낸다(로그를 본 그 틱에 상태를 확인하려고). */
	class FRunScriptCommand : public IAutomationLatentCommand
	{
	public:
		FRunScriptCommand(TSharedRef<FContext> InContext, TArray<FScriptStep> InSteps)
			: Context(InContext), Steps(MoveTemp(InSteps)) {}

		virtual bool Update() override
		{
			// PIE 시작 명령은 실패해도 끝난 것으로 넘어온다(오류는 그쪽이 남긴다). 첫 로그를 헛되이 기다리지 않는다.
			if (StepIndex == 0 && !Context->GetPlayWorld())
			{
				Context->Fail(TEXT("PIE is not running, script skipped"));
				return true;
			}

			while (!Context->bAborted && StepIndex < Steps.Num())
			{
				const double Now = FPlatformTime::Seconds();
				if (StepStartSeconds == 0.0)
				{
					StepStartSeconds = Now;
				}

				const FScriptStep& Step = Steps[StepIndex];
				if (!Step.Update(*Context))
				{
					if (Now - StepStartSeconds > Step.TimeoutSeconds)
					{
						Context->Fail(FString::Printf(TEXT("timed out after %.0fs waiting for %s"), Step.TimeoutSeconds, *Step.Description));
						break;
					}
					return false;
				}
				++StepIndex;
				StepStartSeconds = 0.0;
			}
			return true;
		}

	private:
		TSharedRef<FContext> Context;
		TArray<FScriptStep> Steps;
		int32 StepIndex = 0;
		double StepStartSeconds = 0.0;
	};

	/** PIE를 끝내고 월드가 사라질 때까지 기다린다. 앞이 실패했어도 돈다. */
	class FFinishPIECommand : public IAutomationLatentCommand
	{
	public:
		explicit FFinishPIECommand(TSharedRef<FContext> InContext) : Context(InContext) {}

		virtual bool Update() override
		{
			if (!Context->GetPlayWorld())
			{
				return true;
			}
			if (!bRequested)
			{
				bRequested = true;
				GEditor->RequestEndPlayMap();
			}
			if (GetCurrentRunTime() > 30.0)
			{
				Context->Fail(TEXT("PIE did not end in 30s"));
				return true;
			}
			return false;
		}

	private:
		TSharedRef<FContext> Context;
		bool bRequested = false;
	};

	/** 맵 열기 -> PIE 시작 -> 내비메시·동료 준비 대기 -> Steps -> PIE 종료. */
	void RunInPIE(FAutomationTestBase& Test, TArray<FScriptStep> Steps, const FPIEOptions& Options = FPIEOptions())
	{
		// Lyra의 연출 BP(스폰·사망·점프대·텔레포터)가 -nullrhi에서 나이아가라 컴포넌트를 못 만들어 None 오류를 낸다. 이 BP들의 오류만 무시한다.
		Test.AddExpectedErrorPlain(TEXT("GCNL_Spawning"), EAutomationExpectedErrorFlags::Contains, -1);
		Test.AddExpectedErrorPlain(TEXT("GCNL_Death"), EAutomationExpectedErrorFlags::Contains, -1);
		Test.AddExpectedErrorPlain(TEXT("GCNL_Launcher"), EAutomationExpectedErrorFlags::Contains, -1);
		Test.AddExpectedErrorPlain(TEXT("GCNL_Teleporter"), EAutomationExpectedErrorFlags::Contains, -1);
		// 플레이어가 죽어 있을 때 뜨는 Lyra 리스폰 타이머 위젯. 소리 장치가 없으면(-nosound) 카운트다운 소리가 None이라 오류를 낸다.
		Test.AddExpectedErrorPlain(TEXT("W_RespawnTimer"), EAutomationExpectedErrorFlags::Contains, -1);
		// 에디터를 둘 이상 동시에 켜면 엔진 AssetSearch 플러그인이 Saved/Search DB를 열지 못해 내는 오류. 게임과 무관하다.
		Test.AddExpectedErrorPlain(TEXT("Failed to open database for"), EAutomationExpectedErrorFlags::Contains, -1);
		// 화면을 그리는 실행(-RenderOffscreen)에서 엔진 플러그인이 PIE 시작 때 내는 오류. 게임과 무관하다.
		Test.AddExpectedErrorPlain(TEXT("Cannot set target window"), EAutomationExpectedErrorFlags::Contains, -1);
		if (Options.NumBots > 0)
		{
			// 봇끼리 쏘는 시험에서만 나오는 사격 연출 BP(2026-12-25 헤드리스 로그).
			Test.AddExpectedErrorPlain(TEXT("B_WeaponFire"), EAutomationExpectedErrorFlags::Contains, -1);
			Test.AddExpectedErrorPlain(TEXT("B_WeaponImpacts"), EAutomationExpectedErrorFlags::Contains, -1);
			Test.AddExpectedErrorPlain(TEXT("B_WeaponDecals"), EAutomationExpectedErrorFlags::Contains, -1);
		}

		TSharedRef<FContext> Context = MakeShared<FContext>(Test, Options);

		FRequestPlaySessionParams Params;
		// 사용자의 PIE 설정(넷 모드 등)에 좌우되지 않게 따로 만든다. 루트 해제는 FStartPIEForAutomationCommand 소멸자가 한다.
		ULevelEditorPlaySettings* PlaySettings = NewObject<ULevelEditorPlaySettings>();
		PlaySettings->SetPlayNetMode(EPlayNetMode::PIE_Standalone);
		PlaySettings->SetPlayNumberOfClients(1);
		PlaySettings->SetRunUnderOneProcess(true);
		PlaySettings->EnableGameSound = false;
		PlaySettings->AddToRoot();
		Params.EditorPlaySettings = PlaySettings;

		TArray<FScriptStep> Script;
		Script.Add(SetCVar(TEXT("AgentWingman.Provider"), TEXT("Mock")));
		Script.Add(SetCVar(TEXT("AgentWingman.Replay.Set"), TEXT("")));
		// 이 PC에 합성 서버가 켜져 있어도 시험이 말하지 않게 한다. 음성 대답 시험만 다시 켠다.
		Script.Add(SetCVar(TEXT("AgentWingman.Voice.Reply"), TEXT("0")));
		if (!Options.bVanillaExperience)
		{
			Script.Add(WaitLog(TEXT("experience loaded \\(\\w*") + FString(ExperienceName), 60.0));
			// 동료가 먼저 스폰되고 내비메시 재빌드는 그 뒤에 끝난다(2026-12-22 PIE 로그).
			Script.Add(WaitLog(TEXT("Wingman spawned: .*Pawn=B_"), 30.0));
			Script.Add(WaitLog(TEXT("NavMesh rebuild (finished|skipped): ActiveTiles="), 60.0));
		}
		Script.Add(Until(TEXT("player pawn"), 30.0, [](FContext& Context)
		{
			const APlayerController* Player = Context.GetPlayWorld() ? Context.GetPlayWorld()->GetFirstPlayerController() : nullptr;
			return Player && Player->GetPawn();
		}));
		Script.Append(MoveTemp(Steps));

		ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(MapPackage));
		ADD_LATENT_AUTOMATION_COMMAND(FStartPIEForAutomationCommand(Params));
		ADD_LATENT_AUTOMATION_COMMAND(FRunScriptCommand(Context, MoveTemp(Script)));
		ADD_LATENT_AUTOMATION_COMMAND(FFinishPIECommand(Context));
	}
}

// Q3: 단계 최대 시간을 넘기면 Timeout으로 끝나고, 멈추고, BT가 돌아온다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEStepTimeoutTest, "AgentWingman.PIE.StepTimeout",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEStepTimeoutTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<double> StepStartSeconds = MakeShared<double>(0.0);

	RunInPIE(*this, {
		SetCVar(TEXT("AgentWingman.Debug.StepMaxSeconds"), TEXT("1")),
		ExecMovePlan({ TEXT("CP_3"), TEXT("P1") }),
		WaitLog(TEXT("Step \\d+/1 started: MoveToTarget Target=CP_3"), 5.0),
		Do(TEXT("remember step start"), [StepStartSeconds](FContext& Context) { *StepStartSeconds = Context.LastMatchSeconds; }),
		WaitLog(TEXT("Move \\d+ started: Target=CP_3 .*Code=RequestSuccessful"), 5.0),
		WaitLog(TEXT("Step \\d+/1 finished: Result="), 10.0),
		Do(TEXT("check timeout"), [StepStartSeconds](FContext& Context)
		{
			const TArray<FLogCapture::FLine> Lines = Context.Log.GetLines();
			Context.Test.TestTrue(TEXT("step result is Timeout"), Lines[Context.Cursor - 1].Text.EndsWith(TEXT("Result=Timeout")));

			const double Elapsed = Context.LastMatchSeconds - *StepStartSeconds;
			Context.Test.AddInfo(FString::Printf(TEXT("step elapsed: %.2fs"), Elapsed));
			Context.Test.TestTrue(TEXT("elapsed is about 1s"), Elapsed > 0.5 && Elapsed < 3.0);

			// BT가 돌아오기 전 틱이라 이동이 없어야 한다.
			const AAIController* Wingman = Context.FindWingman();
			if (Context.Test.TestNotNull(TEXT("wingman controller"), Wingman))
			{
				Context.Test.TestEqual(TEXT("move status right after timeout"), static_cast<int32>(Wingman->GetMoveStatus()), static_cast<int32>(EPathFollowingStatus::Idle));
			}
		}),
		WaitLog(TEXT("Queue \\d+ finished: Result=Failed Step=1"), 2.0),
		ExpectBehaviorTreeRunning(),
		ExpectNoLog(TEXT("/2 started")),
	});
	return true;
}

// Q2: 1단계 대상에 갈 수 없으면 2단계를 시작하지 않고 Failed로 끝난다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEUnreachableTest, "AgentWingman.PIE.Unreachable",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEUnreachableTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		// 플레이어를 내비메시가 없는 공중(30m 위)에 세운다.
		Do(TEXT("lift player"), [](FContext& Context)
		{
			ACharacter* Player = Cast<ACharacter>(Context.GetPlayWorld()->GetFirstPlayerController()->GetPawn());
			if (!Player)
			{
				Context.Fail(TEXT("player pawn is not a character"));
				return;
			}
			Player->GetCharacterMovement()->SetMovementMode(MOVE_Flying);
			const FVector Before = Player->GetActorLocation();
			Player->SetActorLocation(Before + FVector(0.0, 0.0, 3000.0), false, nullptr, ETeleportType::TeleportPhysics);
			Context.Test.TestTrue(TEXT("player lifted"), Player->GetActorLocation().Z > Before.Z + 2900.0);
		}),
		ExecMovePlan({ TEXT("P1"), TEXT("CP_1") }),
		WaitLog(TEXT("Step \\d+/1 started: MoveToTarget Target=P1"), 5.0),
		WaitLog(TEXT("Move \\d+ started: Target=P1 .*Code=Unreachable GoalGap="), 5.0),
		WaitLog(TEXT("Step \\d+/1 finished: Result=Failed:Unreachable"), 5.0),
		WaitLog(TEXT("Queue \\d+ finished: Result=Failed Step=1"), 2.0),
		ExpectBehaviorTreeRunning(),
		// 다음 단계는 다음 틱에 시작하므로 조금 더 지켜본다.
		Wait(0.5),
		ExpectNoLog(TEXT("/2 started")),
	});
	return true;
}

// Q5: 이동 중 동료가 죽으면 남은 단계와 BT 복귀 없이 끝나고, 리스폰 뒤 새 명령이 된다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEWingmanDeathTest, "AgentWingman.PIE.WingmanDeath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEWingmanDeathTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<TWeakObjectPtr<APawn>> DeadPawn = MakeShared<TWeakObjectPtr<APawn>>();

	RunInPIE(*this, {
		ExecMovePlan({ TEXT("CP_1"), TEXT("CP_2") }),
		WaitLog(TEXT("Move \\d+ started: Target=CP_1 .*Code=RequestSuccessful"), 5.0),
		Wait(0.5),
		Do(TEXT("remember pawn"), [DeadPawn](FContext& Context)
		{
			const AAIController* Wingman = Context.FindWingman();
			*DeadPawn = Wingman ? Wingman->GetPawn() : nullptr;
			Context.Test.TestTrue(TEXT("wingman alive before kill"), DeadPawn->IsValid());
		}),
		Exec(TEXT("AgentWingman.Debug.KillWingman")),
		WaitLog(TEXT("Step \\d+/1 finished: Result=WingmanDied"), 5.0),
		WaitLog(TEXT("Queue \\d+ finished: Result=WingmanDied Step=1"), 2.0),
		Until(TEXT("wingman respawn with running BT"), 30.0, [DeadPawn](FContext& Context)
		{
			const AAIController* Wingman = Context.FindWingman();
			const APawn* Pawn = Wingman ? Wingman->GetPawn() : nullptr;
			const UBrainComponent* Brain = Wingman ? Wingman->GetBrainComponent() : nullptr;
			return Pawn && Pawn != DeadPawn->Get() && Brain && Brain->IsRunning();
		}),
		ExpectNoLog(TEXT("/2 started")),
		ExpectNoLog(TEXT("Wingman BT restarted")),
		Exec(TEXT("AgentWingman.Command 따라와")),
		WaitLog(TEXT("Step \\d+/1 started: MoveToTarget Target=P1"), 5.0),
		WaitLog(TEXT("Queue \\d+ finished: Result=Success Step=1"), 35.0),
		ExpectBehaviorTreeRunning(),
	});
	return true;
}

// Q5: 이동 중 PIE를 끝내면 Cancelled로 닫히고 BT 복귀를 시도하지 않는다(크래시·ensure는 자동화가 오류로 잡는다).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEEndWhileMovingTest, "AgentWingman.PIE.EndWhileMoving",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEEndWhileMovingTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		ExecMovePlan({ TEXT("CP_1"), TEXT("CP_2") }),
		WaitLog(TEXT("Move \\d+ started: Target=CP_1 .*Code=RequestSuccessful"), 5.0),
		Wait(0.5),
		Do(TEXT("end PIE"), [](FContext&) { GEditor->RequestEndPlayMap(); }),
		WaitLog(TEXT("Queue \\d+ finished: Result=Cancelled Step=1"), 10.0),
		Until(TEXT("PIE world gone"), 20.0, [](FContext& Context) { return Context.GetPlayWorld() == nullptr; }),
		ExpectNoLog(TEXT("/2 started")),
		ExpectNoLog(TEXT("Wingman BT restarted")),
	});
	return true;
}

// Q6: 규칙 명령이 큐로 실행되고, 측정 파일에 step 줄이 단계 수만큼 남는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIERuleAndMetricsTest, "AgentWingman.PIE.RuleAndMetrics",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIERuleAndMetricsTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<int32> LinesBefore = MakeShared<int32>(0);

	RunInPIE(*this, {
		SetCVar(TEXT("AgentWingman.Metrics"), TEXT("1")),
		Do(TEXT("count step lines"), [LinesBefore](FContext&) { *LinesBefore = ReadStepMetricLines().Num(); }),
		// 2단계 계획
		ExecMovePlan({ TEXT("CP_1"), TEXT("P1") }),
		WaitLog(TEXT("Queue \\d+ started: Steps=2"), 5.0),
		WaitLog(TEXT("Queue \\d+ finished: Result=Success Step=2"), 65.0),
		// 규칙 명령 1단계
		Exec(TEXT("AgentWingman.Command 따라와")),
		WaitLog(TEXT("Queue \\d+ started: Steps=1"), 5.0),
		WaitLog(TEXT("Queue \\d+ finished: Result=Success Step=1"), 35.0),
		Do(TEXT("check step lines"), [LinesBefore](FContext& Context)
		{
			const TArray<FString> Lines = ReadStepMetricLines();
			Context.Test.TestEqual(TEXT("step lines added (2 + 1)"), Lines.Num() - *LinesBefore, 3);
			for (int32 Index = *LinesBefore; Index < Lines.Num(); ++Index)
			{
				Context.Test.AddInfo(TEXT("metrics: ") + Lines[Index]);
			}
		}),
	});
	return true;
}

// Q4: 이동 중 잘못된 계획은 거절되고 이동이 계속되며, 새 계획은 진행 중인 큐를 교체한다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEReplaceTest, "AgentWingman.PIE.Replace",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEReplaceTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		ExecMovePlan({ TEXT("CP_1"), TEXT("CP_2") }),
		WaitLog(TEXT("Move 1 started: Target=CP_1 .*Code=RequestSuccessful"), 5.0),
		WaitMoving(5.0),
		// 없는 대상: 거절, 1번 큐는 계속
		ExecMovePlan({ TEXT("CP_9") }),
		WaitLog(TEXT("Plan rejected: Reason=UnknownTarget:CP_9 \\(Request 2\\)"), 2.0),
		Wait(0.5),
		ExpectMoving(),
		ExpectNoLog(TEXT("Queue 1 finished")),
		// 새 계획: 1번 큐 교체
		ExecMovePlan({ TEXT("P1") }),
		WaitLog(TEXT("Queue 1 finished: Result=Replaced Step=1"), 2.0),
		WaitLog(TEXT("Queue 3 started: Steps=1"), 2.0),
		WaitLog(TEXT("Queue 3 finished: Result=Success Step=1"), 35.0),
		ExpectNoLog(TEXT("Step 1/2 started")),
		ExpectNoLog(TEXT("Wingman BT restarted (Queue 1)")),
		ExpectBehaviorTreeRunning(),
	});
	return true;
}

// Q7: 이동 중 단계가 없는 계획은 답만 처리하고 이동은 끝까지 간다(화면 글자는 사람이 본다).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEEmptyPlanTest, "AgentWingman.PIE.EmptyPlan",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEEmptyPlanTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		ExecMovePlan({ TEXT("CP_1") }),
		WaitLog(TEXT("Move 1 started: Target=CP_1 .*Code=RequestSuccessful"), 5.0),
		WaitMoving(5.0),
		ExecMovePlan({}),
		WaitLog(TEXT("Plan has no steps: reply only \\(Request 2\\)"), 2.0),
		Wait(0.5),
		ExpectMoving(),
		ExpectNoLog(TEXT("Queue 1 finished")),
		WaitLog(TEXT("Queue 1 finished: Result=Success Step=1"), 35.0),
	});
	return true;
}

// "나에게 와": 플레이어까지 길이 이어지지 않아도 가까이 갈 수 있으면 거기까지 오고, 멀면 실패한다(2026-12-25 사용자 PIE 실패의 회귀 시험).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEPlayerPositionTest, "AgentWingman.PIE.PlayerPosition",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEPlayerPositionTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	/** 플레이어가 설 수 있는 지점의 종류. */
	enum ESpot { Reachable, NearGap, FarGap, SpotCount };
	struct FSpots
	{
		FVector Home = FVector::ZeroVector;		// 플레이어 시작 발 위치
		TArray<FVector> Points[SpotCount];
		TArray<FVector> Hazards;				// 점프대·텔레포터. 밟으면 날아가 죽거나 순간이동해(2026-12-25 실측) 장면이 달라진다
		FVector WingmanStart = FVector::ZeroVector;	// 장면마다 동료를 놓는 곳
		FVector WalkGoal = FVector::ZeroVector;	// 걷기 장면의 목적지
	};
	TSharedRef<FSpots> Spots = MakeShared<FSpots>();

	auto GetPlayer = [](FContext& Context) -> ACharacter*
	{
		const APlayerController* Controller = Context.GetPlayWorld() ? Context.GetPlayWorld()->GetFirstPlayerController() : nullptr;
		return Controller ? Cast<ACharacter>(Controller->GetPawn()) : nullptr;
	};
	// 장면 중간 동작은 플레이어가 있을 때만 한다. 없으면 크래시 대신 실패로 끝낸다.
	auto WithPlayer = [GetPlayer](TFunction<void(FContext&)> Action) -> TFunction<void(FContext&)>
	{
		return [GetPlayer, Action](FContext& Context)
		{
			if (!GetPlayer(Context))
			{
				Context.Fail(TEXT("scene: player is gone"));
				return;
			}
			Action(Context);
		};
	};
	auto PlaceFeet = [](ACharacter* Character, const FVector& Feet)
	{
		// 앞 장면에서 건 이동(SimpleMoveToLocation)이 남지 않게 한다.
		if (AController* Controller = Character->GetController())
		{
			Controller->StopMovement();
		}
		Character->GetCharacterMovement()->StopMovementImmediately();
		Character->SetActorLocation(Feet + FVector(0.0, 0.0, Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 3.0), false, nullptr, ETeleportType::TeleportPhysics);
	};
	// 시작점에서 원하는 거리에 가장 가까운 지점
	auto Pick = [Spots](ESpot Kind, double WantedDistance) -> FVector
	{
		FVector Best = Spots->Home;
		double BestError = TNumericLimits<double>::Max();
		for (const FVector& Point : Spots->Points[Kind])
		{
			const double Error = FMath::Abs(FVector::Dist2D(Point, Spots->Home) - WantedDistance);
			if (Error < BestError)
			{
				BestError = Error;
				Best = Point;
			}
		}
		return Best;
	};

	TArray<FScriptStep> Steps;
	// 플레이어는 무작위 PlayerStart에서 태어난다. 매번 같은 조건이 되게 점프대·텔레포터에서 가장 먼 PlayerStart로 옮긴다.
	Steps.Add(Do(TEXT("fix start"), [Spots, GetPlayer, PlaceFeet](FContext& Context)
	{
		UWorld* World = Context.GetPlayWorld();
		ACharacter* Player = GetPlayer(Context);
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			const FString ClassName = It->GetClass()->GetName();
			if ((ClassName.Contains(TEXT("Launcher")) || ClassName.Contains(TEXT("Teleport"))) && !ClassName.Contains(TEXT("GCN")))
			{
				Spots->Hazards.Add(It->GetActorLocation());
			}
		}
		const APlayerStart* BestStart = nullptr;
		double BestClearance = -1.0;
		for (TActorIterator<APlayerStart> It(World); It; ++It)
		{
			double Clearance = TNumericLimits<double>::Max();
			for (const FVector& Hazard : Spots->Hazards)
			{
				Clearance = FMath::Min(Clearance, FVector::Dist2D(Hazard, It->GetActorLocation()));
			}
			if (Clearance > BestClearance)
			{
				BestClearance = Clearance;
				BestStart = *It;
			}
		}
		if (!Player || !BestStart)
		{
			Context.Fail(TEXT("fix start: missing player or PlayerStart"));
			return;
		}
		PlaceFeet(Player, BestStart->GetActorLocation() - FVector(0.0, 0.0, BestStart->GetSimpleCollisionHalfHeight()));
		Context.Test.AddInfo(FString::Printf(TEXT("probe start: %s clearance=%.0f"), *BestStart->GetName(), BestClearance));
	}));
	Steps.Add(Wait(0.5));
	// 시작점 둘레의 바닥을 훑어 지점을 나눈다. 동료의 길 끝에서 그 지점까지의 거리가 기준이다(설정 500cm의 위아래로 여유를 둔다).
	Steps.Add(Do(TEXT("scan"), [Spots, GetPlayer](FContext& Context)
	{
		UWorld* World = Context.GetPlayWorld();
		ACharacter* Player = GetPlayer(Context);
		AAIController* Wingman = Context.FindWingman();
		UNavigationSystemV1* NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
		const ANavigationData* NavData = NavSys ? NavSys->GetDefaultNavDataInstance(FNavigationSystem::DontCreate) : nullptr;
		if (!Player || !Wingman || !NavData)
		{
			Context.Fail(TEXT("scan: missing player, wingman or nav data"));
			return;
		}
		Spots->Home = Player->GetNavAgentLocation();
		FCollisionQueryParams QueryParams;
		QueryParams.AddIgnoredActor(Player);
		QueryParams.AddIgnoredActor(Wingman->GetPawn());
		const float Radius = Player->GetCapsuleComponent()->GetScaledCapsuleRadius();
		const float HalfHeight = Player->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
		for (double X = -4000.0; X <= 4000.0; X += 200.0)
		{
			for (double Y = -4000.0; Y <= 4000.0; Y += 200.0)
			{
				const FVector Top = Spots->Home + FVector(X, Y, 800.0);
				double TopZ = Top.Z;
				for (int32 Layer = 0; Layer < 4; ++Layer)
				{
					FHitResult Hit;
					// 시작점보다 5m 넘게 아래(맵 바깥 바닥)는 보지 않는다.
					if (!World->LineTraceSingleByChannel(Hit, FVector(Top.X, Top.Y, TopZ), FVector(Top.X, Top.Y, Spots->Home.Z - 500.0), ECC_Pawn, QueryParams) || Hit.bStartPenetrating)
					{
						break;
					}
					TopZ = Hit.ImpactPoint.Z - 60.0;
					const FVector Feet = Hit.ImpactPoint;
					if (Hit.ImpactNormal.Z < 0.72 ||
						World->OverlapBlockingTestByChannel(Feet + FVector(0.0, 0.0, HalfHeight + 5.0), FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(Radius, HalfHeight), QueryParams))
					{
						continue;
					}
					FPathFindingQuery Query(*Wingman, *NavData, Wingman->GetNavAgentLocation(), Feet);
					Query.SetAllowPartialPaths(true);
					Query.SetRequireNavigableEndLocation(false);
					const FPathFindingResult Result = NavSys->FindPathSync(Query);
					if (!Result.IsSuccessful() || !Result.Path.IsValid() || Result.Path->GetPathPoints().IsEmpty())
					{
						continue;
					}
					const double Gap = FVector::Dist(Result.Path->GetPathPoints().Last().Location, Feet);
					if (!Result.Path->IsPartial() && Gap < 60.0)
					{
						Spots->Points[Reachable].Add(Feet);
					}
					else if (Result.Path->IsPartial() && Gap > 200.0 && Gap < 420.0)
					{
						Spots->Points[NearGap].Add(Feet);
					}
					else if (Result.Path->IsPartial() && Gap > 900.0)
					{
						Spots->Points[FarGap].Add(Feet);
					}
				}
			}
		}
		// 시작점까지의 길이 점프대·텔레포터에서 4m 넘게 떨어진 지점 가운데, 25m 안에서 가장 먼 곳이 걷기 목적지, 전체에서 가장 먼 곳이 동료 자리다.
		double WalkDistance = 0.0;
		double WingmanDistance = 0.0;
		for (const FVector& Point : Spots->Points[Reachable])
		{
			const double Distance = FVector::Dist2D(Point, Spots->Home);
			const bool bBetterWalk = Distance >= 1000.0 && Distance <= 2500.0 && Distance > WalkDistance;
			const bool bBetterWingman = Distance >= 2000.0 && Distance > WingmanDistance;
			if (!bBetterWalk && !bBetterWingman)
			{
				continue;
			}
			const FPathFindingResult Result = NavSys->FindPathSync(FPathFindingQuery(*Wingman, *NavData, Point, Spots->Home));
			if (!Result.IsSuccessful() || !Result.Path.IsValid() || Result.Path->IsPartial())
			{
				continue;
			}
			const TArray<FNavPathPoint>& PathPoints = Result.Path->GetPathPoints();
			bool bSafe = PathPoints.Num() > 1;
			for (int32 Index = 1; bSafe && Index < PathPoints.Num(); ++Index)
			{
				bSafe = !Spots->Hazards.ContainsByPredicate([&](const FVector& Hazard)
				{
					return FMath::PointDistToSegment(Hazard, PathPoints[Index - 1].Location, PathPoints[Index].Location) < 400.0;
				});
			}
			if (bSafe && bBetterWalk)
			{
				WalkDistance = Distance;
				Spots->WalkGoal = Point;
			}
			if (bSafe && bBetterWingman)
			{
				WingmanDistance = Distance;
				Spots->WingmanStart = Point;
			}
		}
		Context.Test.AddInfo(FString::Printf(TEXT("probe scan: reachable=%d nearGap=%d farGap=%d hazards=%d walk=%.0f wingman=%.0f"), Spots->Points[Reachable].Num(), Spots->Points[NearGap].Num(), Spots->Points[FarGap].Num(), Spots->Hazards.Num(), WalkDistance, WingmanDistance));
		if (WalkDistance <= 0.0 || WingmanDistance <= 0.0)
		{
			Context.Fail(TEXT("scan: no route clear of launchers and teleporters"));
			return;
		}
		if (Spots->Points[Reachable].Num() < 10 || Spots->Points[NearGap].IsEmpty())
		{
			Context.Fail(TEXT("scan: not enough spots to test"));
		}
		if (Spots->Points[FarGap].IsEmpty())
		{
			// 먼 지점은 시작 위치에 따라 없을 수 있다. 공중으로 대신한다.
			Spots->Points[FarGap].Add(Spots->Home + FVector(0.0, 0.0, 3000.0));
		}
	}));

	// 장면 하나: 둘을 놓고 -> "나에게 와" -> (1초 뒤 할 일) -> 결과와 남은 거리 판정
	auto AddScene = [&](const FString& Name, ESpot StartKind, const FString& ExpectedResult, TFunction<void(FContext&)> BeforeCommand, TFunction<void(FContext&)> MidMove)
	{
		Steps.Add(Do(Name, [=](FContext& Context)
		{
			// 공중 지점도 쓰므로 떨어지지 않게 둔다. 걷기 장면은 아래에서 걷기로 바꾼다.
			ACharacter* Player = GetPlayer(Context);
			if (!Player || !Context.FindWingman())
			{
				Context.Fail(TEXT("scene: player or wingman is gone"));
				return;
			}
			Player->GetCharacterMovement()->SetMovementMode(StartKind == FarGap ? MOVE_Flying : MOVE_Walking);
			PlaceFeet(Player, Pick(StartKind, StartKind == Reachable ? 0.0 : 800.0));
			if (ACharacter* Pawn = Cast<ACharacter>(Context.FindWingman()->GetPawn()))
			{
				PlaceFeet(Pawn, Spots->WingmanStart);
			}
		}));
		Steps.Add(Wait(0.4));
		if (BeforeCommand)
		{
			Steps.Add(Do(TEXT("before command"), WithPlayer(BeforeCommand)));
			Steps.Add(Wait(0.25));
		}
		Steps.Add(ExecMovePlan({ TEXT("P1") }));
		Steps.Add(WaitLog(TEXT("Move \\d+ started: Target=P1"), 5.0));
		if (MidMove)
		{
			Steps.Add(Wait(1.0));
			Steps.Add(Do(TEXT("mid move"), WithPlayer(MidMove)));
		}
		Steps.Add(WaitLog(TEXT("Step \\d+/1 finished: Result="), 35.0));
		Steps.Add(Do(TEXT("judge"), [=](FContext& Context)
		{
			const FString Line = Context.Log.GetLines()[Context.Cursor - 1].Text;
			if (!GetPlayer(Context) || !Context.FindWingman())
			{
				Context.Fail(FString::Printf(TEXT("[%s] player or wingman is gone: %s"), *Name, *Line));
				return;
			}
			const double Distance = FVector::Dist(GetPlayer(Context)->GetNavAgentLocation(), Context.FindWingman()->GetNavAgentLocation());
			Context.Test.AddInfo(FString::Printf(TEXT("probe result [%s]: %s | distance=%.0f"), *Name, *Line, Distance));
			Context.Test.TestTrue(FString::Printf(TEXT("[%s] ends with Result=%s"), *Name, *ExpectedResult), Line.EndsWith(TEXT("Result=") + ExpectedResult));
			// 설정값 500 + 도착 반경 150. 성공이면 그 안, 실패면 그 밖이어야 한다.
			Context.Test.TestEqual(FString::Printf(TEXT("[%s] wingman is near the player (distance=%.0f)"), *Name, Distance), Distance <= 660.0, ExpectedResult == TEXT("Success"));
		}));
	};

	const FString Success = TEXT("Success");
	const FString Unreachable = TEXT("Failed:Unreachable");
	AddScene(TEXT("standing reachable"), Reachable, Success, nullptr, nullptr);
	AddScene(TEXT("walks during move"), Reachable, Success, nullptr, [=](FContext& Context)
	{
		UAIBlueprintHelperLibrary::SimpleMoveToLocation(Context.GetPlayWorld()->GetFirstPlayerController(), Spots->WalkGoal);
	});
	AddScene(TEXT("jumping at command"), Reachable, Success, [=](FContext& Context) { GetPlayer(Context)->LaunchCharacter(FVector(0.0, 0.0, 700.0), false, true); }, nullptr);
	AddScene(TEXT("near gap at command"), NearGap, Success, nullptr, nullptr);
	AddScene(TEXT("far gap at command"), FarGap, Unreachable, nullptr, nullptr);
	AddScene(TEXT("goes to near gap during move"), Reachable, Success, nullptr, [=](FContext& Context) { PlaceFeet(GetPlayer(Context), Pick(NearGap, 800.0)); });
	AddScene(TEXT("goes to far gap during move"), Reachable, Unreachable, nullptr, [=](FContext& Context)
	{
		GetPlayer(Context)->GetCharacterMovement()->SetMovementMode(MOVE_Flying);
		PlaceFeet(GetPlayer(Context), Pick(FarGap, 800.0));
	});

	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

namespace AgentWingman::PIETests
{
	const TCHAR* const MoveCP1 = TEXT("{\"action\":\"MoveToTarget\",\"targetId\":\"CP_1\"}");
	const TCHAR* const MoveP1 = TEXT("{\"action\":\"MoveToTarget\",\"targetId\":\"P1\"}");
	const TCHAR* const HoldHere = TEXT("{\"action\":\"HoldPosition\"}");

	FString HoldFor(double Seconds, const TCHAR* TargetId = TEXT(""))
	{
		const FString Target = FCString::Strlen(TargetId) > 0 ? FString::Printf(TEXT("\"targetId\":\"%s\","), TargetId) : FString();
		return FString::Printf(TEXT("{\"action\":\"HoldPosition\",%s\"durationSeconds\":%.2f}"), *Target, Seconds);
	}

	/** 앞서 본 "holding" 로그부터 지금 본 로그까지의 시간을 잰다. */
	FScriptStep RememberTime(TSharedRef<double> Seconds)
	{
		return Do(TEXT("remember time"), [Seconds](FContext& Context) { *Seconds = Context.LastMatchSeconds; });
	}
	FScriptStep ExpectElapsed(TSharedRef<double> Since, double Min, double Max)
	{
		return Do(TEXT("check elapsed"), [Since, Min, Max](FContext& Context)
		{
			const double Elapsed = Context.LastMatchSeconds - *Since;
			Context.Test.TestTrue(FString::Printf(TEXT("elapsed %.2fs in [%.1f, %.1f]"), Elapsed, Min, Max), Elapsed >= Min && Elapsed <= Max);
			Context.Test.AddInfo(FString::Printf(TEXT("elapsed: %.2fs"), Elapsed));
		});
	}
}

// H1: 명령이 없으면 방어 BT가 돌고 60초 동안 자리를 지킨다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEIdleStaysTest, "AgentWingman.PIE.IdleStays",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEIdleStaysTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		Wait(1.0), // 스폰 직후 바닥에 내려앉는 시간
		ExpectDefending(),
		ExpectStaysFor(60.0),
		ExpectDefending(),
	});
	return true;
}

// H4: 시간을 정한 Hold는 그동안 BT가 돌고, 끝나면 다음 단계로 간다. 중간의 시간 없는 Hold는 거절한다. 아주 짧은 시간도 안전하다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEHoldTimedTest, "AgentWingman.PIE.HoldTimed",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEHoldTimedTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<double> HoldStart = MakeShared<double>(0.0);

	RunInPIE(*this, {
		// 디버그 최대 시간은 지키는 시간을 줄이지 않는다.
		SetCVar(TEXT("AgentWingman.Debug.StepMaxSeconds"), TEXT("1")),
		ExecPlan(HoldFor(5.0) + TEXT(",") + MoveP1),
		SetCVar(TEXT("AgentWingman.Debug.StepMaxSeconds"), TEXT("0")),
		WaitLog(TEXT("Step 1/1 holding: Seconds=5.00"), 2.0),
		RememberTime(HoldStart),
		WaitDefending(),
		ExpectDefending(),
		ExpectStaysFor(3.0),
		ExpectDefending(),
		WaitLog(TEXT("Step 1/1 finished: Result=Success"), 5.0),
		ExpectElapsed(HoldStart, 4.8, 6.0),
		WaitLog(TEXT("Step 1/2 started: MoveToTarget Target=P1"), 1.0),
		WaitLog(TEXT("Queue 1 finished: Result=Success Step=2"), 35.0),
		WaitDefending(),
		// 시간 없는 중간 Hold
		ExecPlan(FString(HoldHere) + TEXT(",") + MoveCP1),
		WaitLog(TEXT("Plan rejected: Reason=HoldNeedsDuration:steps\\[0\\] \\(Request 2\\)"), 2.0),
		ExpectDefending(),
		// 한 틱보다 짧은 Hold: 마지막이든 중간이든 BT는 켜져 있다.
		ExecPlan(HoldFor(0.01)),
		WaitLog(TEXT("Queue 3 finished: Result=Success Step=1"), 2.0),
		Wait(0.5),
		ExpectDefending(),
		ExecPlan(HoldFor(0.01) + TEXT(",") + MoveCP1),
		WaitLog(TEXT("Step 4/2 started: MoveToTarget Target=CP_1"), 2.0),
		WaitMoving(5.0),
		ExpectDefending(), // 이동 중에도 돈다(M3.11)
		WaitLog(TEXT("Queue 4 finished: Result=Success Step=2"), 35.0),
	});
	return true;
}

// H5: 이동한 뒤 지킨다. 큐는 성공으로 끝나고 60초 뒤에도 그 자리다. 새 명령이 오면 떠난다. 대상이 있는 Hold는 먼저 그 자리로 간다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEHoldAfterMoveTest, "AgentWingman.PIE.HoldAfterMove",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEHoldAfterMoveTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		ExecPlan(FString(MoveCP1) + TEXT(",") + HoldHere),
		WaitLog(TEXT("Step 1/1 finished: Result=(Success|AlreadyAtGoal)"), 35.0),
		WaitLog(TEXT("Step 1/2 started: HoldPosition Target=\\(here\\)"), 1.0),
		WaitLog(TEXT("Step 1/2 finished: Result=Holding"), 1.0),
		WaitLog(TEXT("Queue 1 finished: Result=Success Step=2"), 1.0),
		WaitDefending(),
		Wait(0.5),
		ExpectStaysFor(60.0),
		ExpectDefending(),
		// 대상이 있는 Hold: 이동 -> 지키기
		ExecPlan(TEXT("{\"action\":\"HoldPosition\",\"targetId\":\"CP_2\"}")),
		WaitLog(TEXT("Move 2 started: Target=CP_2 .*Code=RequestSuccessful"), 2.0),
		WaitMoving(5.0),
		WaitLog(TEXT("Step 2/1 finished: Result=Holding"), 35.0),
		WaitLog(TEXT("Queue 2 finished: Result=Success Step=1"), 1.0),
		Do(TEXT("near CP_2"), [](FContext& Context)
		{
			const AAIController* Wingman = Context.FindWingman();
			Context.Test.TestEqual(TEXT("arrived, not moving"), Wingman ? static_cast<int32>(Wingman->GetMoveStatus()) : -1, static_cast<int32>(EPathFollowingStatus::Idle));
		}),
		WaitDefending(),
	});
	return true;
}

// 선행 이동이 실패하면 지키기를 시작하지 않고 큐가 실패한다(시간 초과, 도달 불가).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEHoldMoveFailsTest, "AgentWingman.PIE.HoldMoveFails",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEHoldMoveFailsTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		SetCVar(TEXT("AgentWingman.Debug.StepMaxSeconds"), TEXT("1")),
		ExecPlan(HoldFor(5.0, TEXT("CP_3")) + TEXT(",") + MoveP1),
		WaitLog(TEXT("Step 1/1 started: HoldPosition Target=CP_3"), 2.0),
		WaitLog(TEXT("Step 1/1 finished: Result=Timeout"), 5.0),
		WaitLog(TEXT("Queue 1 finished: Result=Failed Step=1"), 1.0),
		WaitDefending(),
		SetCVar(TEXT("AgentWingman.Debug.StepMaxSeconds"), TEXT("0")),
		Do(TEXT("lift player"), [](FContext& Context)
		{
			ACharacter* Player = Cast<ACharacter>(Context.GetPlayWorld()->GetFirstPlayerController()->GetPawn());
			if (!Player)
			{
				Context.Fail(TEXT("player pawn is not a character"));
				return;
			}
			Player->GetCharacterMovement()->SetMovementMode(MOVE_Flying);
			Player->SetActorLocation(Player->GetActorLocation() + FVector(0.0, 0.0, 3000.0), false, nullptr, ETeleportType::TeleportPhysics);
		}),
		ExecPlan(HoldFor(5.0, TEXT("P1")) + TEXT(",") + MoveCP1),
		WaitLog(TEXT("Step 2/1 finished: Result=Failed:Unreachable"), 5.0),
		WaitLog(TEXT("Queue 2 finished: Result=Failed Step=1"), 1.0),
		WaitDefending(),
		Wait(0.5),
		ExpectDefending(),
		ExpectNoLog(TEXT("holding:")),
		ExpectNoLog(TEXT("/2 started")),
	});
	return true;
}

// H9(사망)·H7: 지키는 도중 동료가 죽으면 이동 없이 끝나고, 리스폰 지점에서 방어 BT가 돈다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEHoldDeathTest, "AgentWingman.PIE.HoldDeath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEHoldDeathTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		ExecPlan(HoldFor(10.0) + TEXT(",") + MoveCP1),
		WaitLog(TEXT("Step 1/1 holding: Seconds=10.00"), 2.0),
		WaitDefending(),
		Wait(1.0),
		Exec(TEXT("AgentWingman.Debug.KillWingman")),
		WaitLog(TEXT("Step 1/1 finished: Result=WingmanDied"), 2.0),
		WaitLog(TEXT("Queue 1 finished: Result=WingmanDied Step=1"), 1.0),
		// 리스폰: 빙의 뒤 BT 이름이 다시 찍힌다.
		WaitLog(TEXT("Wingman BT: BT_AgentWingman_Defend"), 30.0),
		Wait(1.0),
		ExpectDefending(),
		// 지키려던 시간(10초)이 지나도 이전 계획이 되살아나지 않고, 리스폰 자리를 지킨다.
		ExpectStaysFor(12.0),
		ExpectNoLog(TEXT("/2 started")),
		ExpectNoLog(TEXT("Wingman BT restarted")),
	});
	return true;
}

// H9(교체): 지키는 도중 새 명령이 오면 바로 떠나고, 이전 큐의 다음 단계는 실행되지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEHoldReplaceTest, "AgentWingman.PIE.HoldReplace",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEHoldReplaceTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		ExecPlan(HoldFor(6.0) + TEXT(",") + MoveCP1),
		WaitDefending(),
		Wait(1.0),
		ExecPlan(TEXT("{\"action\":\"MoveToTarget\",\"targetId\":\"CP_2\"}")),
		WaitLog(TEXT("Step 1/1 finished: Result=Replaced"), 1.0),
		WaitLog(TEXT("Queue 1 finished: Result=Replaced Step=1"), 1.0),
		WaitLog(TEXT("Move 2 started: Target=CP_2 .*Code=RequestSuccessful"), 1.0),
		WaitMoving(5.0),
		WaitLog(TEXT("Queue 2 finished: Result=Success Step=1"), 35.0),
		// 이전 Hold의 시간이 지나도 아무 일이 없어야 한다.
		Wait(6.0),
		ExpectNoLog(TEXT("Step 1/2 started")),
		ExpectDefending(),
	});
	return true;
}

// H6·H8: 적은 E1로 나오고, 죽으면 빠진다. 뒤 단계의 적이 죽으면 TargetLost로 끝나고 방어로 돌아간다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEEnemyTargetTest, "AgentWingman.PIE.EnemyTarget",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEEnemyTargetTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FPIEOptions Options;
	Options.NumBots = 1;
	Options.bBotsAttack = false;

	RunInPIE(*this, {
		Until(TEXT("enemy pawn"), 30.0, [](FContext& Context) { return Context.FindLyraBot() && Context.FindLyraBot()->GetPawn(); }),
		// 플레이어·동료는 적으로 나오지 않는다(적은 한 명뿐이라 E2가 없다).
		ExecPlan(FString(MoveCP1) + TEXT(",{\"action\":\"MoveToTarget\",\"targetId\":\"E1\"}")),
		WaitLog(TEXT("Context 1: P1 W1 CP_1 CP_2 CP_3 E1 Hash="), 2.0),
		WaitMoving(5.0),
		Do(TEXT("kill E1"), [](FContext& Context)
		{
			const APawn* Enemy = Context.FindLyraBot() ? Context.FindLyraBot()->GetPawn() : nullptr;
			Context.Test.AddInfo(FString::Printf(TEXT("enemy pawn: %s"), *GetNameSafe(Enemy)));
			GEngine->Exec(Context.GetPlayWorld(), TEXT("AgentWingman.Debug.KillTarget E1"));
			const ULyraHealthComponent* Health = ULyraHealthComponent::FindHealthComponent(Enemy);
			Context.Test.TestTrue(TEXT("E1 is the Lyra bot"), Health && Health->IsDeadOrDying());
		}),
		// 빈 계획도 컨텍스트를 새로 만든다. 죽은 적은 빠지고 이동은 계속된다.
		ExecPlan(FString()),
		WaitLog(TEXT("Context 2: P1 W1 CP_1 CP_2 CP_3 Hash="), 2.0),
		WaitLog(TEXT("Step 1/1 finished: Result=Success"), 35.0),
		WaitLog(TEXT("Step 1/2 started: MoveToTarget Target=E1"), 1.0),
		WaitLog(TEXT("Step 1/2 finished: Result=TargetLost"), 1.0),
		WaitLog(TEXT("Queue 1 finished: Result=Failed Step=2"), 1.0),
		WaitDefending(),
		ExpectDefending(),
	}, Options);
	return true;
}

// H2(로그로 볼 수 있는 부분): 적이 시야에 들어오면 그쪽을 보고 쏘고, 스스로 이동하지 않는다. 탄창이 비면 재장전하고 다시 쏜다. 연출은 사람이 본다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEDefendShootsTest, "AgentWingman.PIE.DefendShoots",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEDefendShootsTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FPIEOptions Options;
	Options.NumBots = 1;

	struct FState
	{
		TWeakObjectPtr<APawn> Enemy;
		FVector WingmanOrigin = FVector::ZeroVector;
		float StartHealth = 0.f;
		double NextReportSeconds = 0.0;
		int32 ReloadedAmmo = 0;
	};
	TSharedRef<FState> State = MakeShared<FState>();

	RunInPIE(*this, {
		Until(TEXT("both pawns"), 30.0, [](FContext& Context)
		{
			return Context.FindLyraBot() && Context.FindLyraBot()->GetPawn() && Context.FindWingman() && Context.FindWingman()->GetPawn();
		}),
		Wait(3.0), // 무기 지급을 기다린다
		// 이미 교전 중이면 결과가 흔들린다. 적의 BT를 멈추고 시야 밖 높은 곳으로 보내, 동료가 표적을 잊은 상태에서 시작한다.
		Do(TEXT("hide enemy"), [](FContext& Context)
		{
			AAIController* EnemyController = Context.FindLyraBot();
			ACharacter* Enemy = EnemyController ? Cast<ACharacter>(EnemyController->GetPawn()) : nullptr;
			if (!Enemy || !EnemyController->GetBrainComponent())
			{
				Context.Fail(TEXT("condition not met: enemy is gone (not a verdict)"));
				return;
			}
			EnemyController->GetBrainComponent()->StopLogic(TEXT("AgentWingmanTests"));
			EnemyController->StopMovement();
			Enemy->GetCharacterMovement()->SetMovementMode(MOVE_Flying);
			Enemy->GetCharacterMovement()->StopMovementImmediately();
			Enemy->SetActorLocation(Enemy->GetActorLocation() + FVector(0.0, 0.0, 20000.0), false, nullptr, ETeleportType::TeleportPhysics);
		}),
		Until(TEXT("wingman forgets enemy"), 10.0, [](FContext& Context)
		{
			const UBlackboardComponent* Blackboard = Context.FindWingman() ? Context.FindWingman()->GetBlackboardComponent() : nullptr;
			return Blackboard && !Blackboard->GetValueAsObject(TEXT("TargetEnemy"));
		}),
		Wait(1.5), // 지각 기억(MaxAge 1초)까지 지나게 한다
		// 적을 동료와 8m쯤 떨어진 시야가 트인 바닥에 세운다. 적이 반격·이동하지 않아 결과가 흔들리지 않는다.
		Do(TEXT("place enemy in sight"), [State](FContext& Context)
		{
			AAIController* EnemyController = Context.FindLyraBot();
			ACharacter* Enemy = EnemyController ? Cast<ACharacter>(EnemyController->GetPawn()) : nullptr;
			const APawn* Wingman = Context.FindWingman() ? Context.FindWingman()->GetPawn() : nullptr;
			UWorld* World = Context.GetPlayWorld();
			const UNavigationSystemV1* NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
			const ULyraHealthComponent* EnemyHealth = ULyraHealthComponent::FindHealthComponent(Enemy);
			if (!Enemy || !EnemyHealth || !Wingman || !NavSys)
			{
				Context.Fail(TEXT("condition not met: enemy or wingman is gone (not a verdict)"));
				return;
			}
			const double HalfHeight = Enemy->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
			// 봇의 시야는 보는 방향에서 좌우 90도(엔진 기본값)라 등 뒤의 적은 보지 못한다. 정면부터 좌우로 넓혀 가며 찾는다.
			const double FacingYaw = Context.FindWingman()->GetControlRotation().Yaw;
			for (int32 Try = 0; Try < 13; ++Try)
			{
				const double OffsetYaw = ((Try + 1) / 2) * (Try % 2 == 0 ? -10.0 : 10.0);
				const FVector Direction = FRotator(0.0, FacingYaw + OffsetYaw, 0.0).Vector();
				FNavLocation Spot;
				if (!NavSys->ProjectPointToNavigation(Wingman->GetNavAgentLocation() + Direction * 800.0, Spot, FVector(50.0, 50.0, 100.0)))
				{
					continue;
				}
				const FVector EnemyCenter = Spot.Location + FVector(0.0, 0.0, HalfHeight + 3.0);
				FCollisionQueryParams Query;
				Query.AddIgnoredActor(Wingman);
				Query.AddIgnoredActor(Enemy);
				if (World->LineTraceTestByChannel(Wingman->GetActorLocation(), EnemyCenter, ECC_Visibility, Query)
					|| World->LineTraceTestByChannel(Wingman->GetPawnViewLocation(), EnemyCenter, ECC_Visibility, Query))
				{
					continue;
				}
				Enemy->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
				Enemy->SetActorLocation(EnemyCenter, false, nullptr, ETeleportType::TeleportPhysics);
				State->Enemy = Enemy;
				State->WingmanOrigin = Wingman->GetActorLocation();
				State->StartHealth = EnemyHealth->GetHealth();
				Context.Test.AddInfo(FString::Printf(TEXT("enemy placed: %.0f degrees from facing, health=%.0f"), OffsetYaw, State->StartHealth));
				return;
			}
			Context.Fail(TEXT("condition not met: no clear spot 8m in front of the wingman (not a verdict)"));
		}),
		Until(TEXT("enemy loses health"), 15.0, [State](FContext& Context)
		{
			if (FPlatformTime::Seconds() >= State->NextReportSeconds)
			{
				State->NextReportSeconds = FPlatformTime::Seconds() + 2.0;
				Context.Test.AddInfo(DescribeCombat(Context.FindWingman(), State->Enemy.Get()));
			}
			const ULyraHealthComponent* Health = ULyraHealthComponent::FindHealthComponent(State->Enemy.Get());
			return Health && Health->GetHealth() < State->StartHealth;
		}),
		Do(TEXT("judge aim and position"), [State](FContext& Context)
		{
			const AAIController* Controller = Context.FindWingman();
			const APawn* Wingman = Controller ? Controller->GetPawn() : nullptr;
			const APawn* Enemy = State->Enemy.Get();
			const ULyraHealthComponent* EnemyHealth = ULyraHealthComponent::FindHealthComponent(Enemy);
			if (!Wingman || !Enemy || !EnemyHealth)
			{
				Context.Fail(TEXT("condition not met: pawn is gone (not a verdict)"));
				return;
			}
			const double WantedYaw = (Enemy->GetActorLocation() - Wingman->GetActorLocation()).Rotation().Yaw;
			const double YawError = FMath::Abs(FMath::FindDeltaAngleDegrees(WantedYaw, static_cast<double>(Controller->GetControlRotation().Yaw)));
			const double Drift = FVector::Dist2D(Wingman->GetActorLocation(), State->WingmanOrigin);
			const float Health = EnemyHealth->GetHealth();
			Context.Test.AddInfo(FString::Printf(TEXT("enemy health %.0f -> %.0f, yaw error %.1f, drift %.1fcm"), State->StartHealth, Health, YawError, Drift));
			Context.Test.TestTrue(TEXT("focus actor is the enemy"), Controller->GetFocusActor() == Enemy);
			Context.Test.TestTrue(TEXT("aims at the enemy (yaw error <= 10)"), YawError <= 10.0);
			Context.Test.TestTrue(TEXT("stays within 1m"), Drift <= 100.0);
		}),
		// 재장전: 적이 죽지 않게 하고 탄창이 빌 때까지 쏘게 한다. 다시 채워지고 또 쏘아야 한다.
		Do(TEXT("make enemy immune"), [State](FContext& Context)
		{
			UAbilitySystemComponent* AbilitySystem = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(State->Enemy.Get());
			if (!AbilitySystem)
			{
				Context.Fail(TEXT("condition not met: enemy has no ability system (not a verdict)"));
				return;
			}
			AbilitySystem->AddLooseGameplayTag(FGameplayTag::RequestGameplayTag(TEXT("Gameplay.DamageImmunity")));
		}),
		Until(TEXT("magazine empty"), 30.0, [](FContext& Context) { return GetMagazineAmmo(Context.FindWingman()) == 0; }),
		Until(TEXT("magazine reloaded"), 10.0, [State](FContext& Context)
		{
			State->ReloadedAmmo = GetMagazineAmmo(Context.FindWingman());
			return State->ReloadedAmmo > 0;
		}),
		Until(TEXT("shoots again"), 10.0, [State](FContext& Context)
		{
			const int32 Ammo = GetMagazineAmmo(Context.FindWingman());
			return Ammo >= 0 && Ammo < State->ReloadedAmmo;
		}),
		Do(TEXT("judge position after reload"), [State](FContext& Context)
		{
			const APawn* Wingman = Context.FindWingman() ? Context.FindWingman()->GetPawn() : nullptr;
			const double Drift = Wingman ? FVector::Dist2D(Wingman->GetActorLocation(), State->WingmanOrigin) : -1.0;
			Context.Test.AddInfo(FString::Printf(TEXT("reloaded to %d and shot again, drift %.1fcm"), State->ReloadedAmmo, Drift));
			Context.Test.TestTrue(TEXT("stays within 1m after reload"), Drift >= 0.0 && Drift <= 100.0);
		}),
	}, Options);
	return true;
}

// H7: 전용 경험의 Lyra 봇은 원래 거점 BT로 움직인다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIELyraBotMovesTest, "AgentWingman.PIE.LyraBotMoves",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIELyraBotMovesTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FPIEOptions Options;
	Options.NumBots = 1;

	TSharedRef<FVector> Start = MakeShared<FVector>(FVector::ZeroVector);
	RunInPIE(*this, {
		Until(TEXT("Lyra bot with its own BT"), 30.0, [Start](FContext& Context)
		{
			const AAIController* Bot = Context.FindLyraBot();
			if (!Bot || !Bot->GetPawn() || GetRunningTreeName(Bot) != LyraBotTreeName)
			{
				return false;
			}
			*Start = Bot->GetPawn()->GetActorLocation();
			return true;
		}),
		Until(TEXT("Lyra bot moved 3m"), 30.0, [Start](FContext& Context)
		{
			const AAIController* Bot = Context.FindLyraBot();
			return Bot && Bot->GetPawn() && Bot->GetMoveStatus() == EPathFollowingStatus::Moving && FVector::Dist2D(Bot->GetPawn()->GetActorLocation(), *Start) > 300.0;
		}),
	}, Options);
	return true;
}

// H7: 바닐라 경험에는 동료가 없고 Lyra 봇은 원래 BT를 돌린다. 움직임은 보지 않는다(5.8 내비메시 문제로 원래 움직이지 않는다).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEVanillaTest, "AgentWingman.PIE.Vanilla",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEVanillaTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FPIEOptions Options;
	Options.NumBots = 1;
	Options.bVanillaExperience = true;

	RunInPIE(*this, {
		Until(TEXT("Lyra bot with its own BT"), 60.0, [](FContext& Context)
		{
			const AAIController* Bot = Context.FindLyraBot();
			return Bot && Bot->GetPawn() && GetRunningTreeName(Bot) == LyraBotTreeName;
		}),
		Wait(3.0),
		Do(TEXT("no wingman"), [](FContext& Context) { Context.Test.TestNull(TEXT("wingman controller"), Context.FindWingman()); }),
		ExpectNoLog(TEXT("Wingman")),
		ExpectNoLog(TEXT("experience loaded")),
		ExpectNoLog(TEXT("Status ")),
	}, Options);
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// M3.3 수류탄. 계산만 보는 시험은 런타임 모듈의 AgentWingman.Grenade.*. 여기서는 Lyra의 실제 B_Grenade를 던져 판정한다.
// 폭발 위치는 런타임 로그와 별개로 투사체를 직접 지켜보고 잰다.
// ---------------------------------------------------------------------------------------------------------------------
namespace AgentWingman::PIETests
{
	const TCHAR* const GrenadeClassName = TEXT("B_Grenade_C");
	const TCHAR* const WingmanGrenadeAbilityName = TEXT("GA_AgentGrenade");
	const TCHAR* const PlayerGrenadeAbilityName = TEXT("GA_Grenade_C");
	const TCHAR* const GrenadeCooldownTag = TEXT("GameplayCue.Weapon.Grenade.Detonate");
	/** B_Grenade의 폭발 반경(태그 속성). */
	constexpr double GrenadeRadius = 450.0;

	APawn* GetWingmanPawn(const FContext& Context)
	{
		const AAIController* Wingman = Context.FindWingman();
		return Wingman ? Wingman->GetPawn() : nullptr;
	}

	APawn* GetPlayerPawn(const FContext& Context)
	{
		const APlayerController* Player = Context.GetPlayWorld() ? Context.GetPlayWorld()->GetFirstPlayerController() : nullptr;
		return Player ? Player->GetPawn() : nullptr;
	}

	APawn* GetEnemyPawn(const FContext& Context)
	{
		const AAIController* Bot = Context.FindLyraBot();
		return Bot ? Bot->GetPawn() : nullptr;
	}

	AActor* FindGrenade(const FContext& Context)
	{
		if (UWorld* World = Context.GetPlayWorld())
		{
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				if (It->GetClass()->GetName() == GrenadeClassName)
				{
					return *It;
				}
			}
		}
		return nullptr;
	}

	/** 이름이 같은 어빌리티 스펙의 핸들. 개수도 센다(한 번만 주었는지). */
	FGameplayAbilitySpecHandle FindAbilityByName(const UAbilitySystemComponent* AbilitySystem, const FString& ClassName, int32* OutCount = nullptr)
	{
		FGameplayAbilitySpecHandle Handle;
		int32 Count = 0;
		if (AbilitySystem)
		{
			for (const FGameplayAbilitySpec& Spec : AbilitySystem->GetActivatableAbilities())
			{
				if (Spec.Ability && Spec.Ability->GetClass()->GetName() == ClassName)
				{
					Handle = Spec.Handle;
					++Count;
				}
			}
		}
		if (OutCount)
		{
			*OutCount = Count;
		}
		return Handle;
	}

	bool IsWingmanOnGrenadeCooldown(const FContext& Context)
	{
		const UAbilitySystemComponent* AbilitySystem = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(GetWingmanPawn(Context));
		return AbilitySystem && AbilitySystem->HasMatchingGameplayTag(FGameplayTag::RequestGameplayTag(GrenadeCooldownTag));
	}

	/** 던지지 않았어야 한다: 투사체도 쿨다운도 없다. */
	FScriptStep ExpectNothingThrown()
	{
		return Do(TEXT("nothing thrown"), [](FContext& Context)
		{
			Context.Test.TestNull(TEXT("no grenade in the world"), FindGrenade(Context));
			Context.Test.TestFalse(TEXT("no cooldown"), IsWingmanOnGrenadeCooldown(Context));
		});
	}

	FScriptStep WaitGrenadeReady()
	{
		return Until(TEXT("grenade cooldown over"), 10.0, [](FContext& Context) { return !IsWingmanOnGrenadeCooldown(Context) && !FindGrenade(Context); });
	}

	/** 동료에게서 Distance만큼 떨어지고 사이가 트인 바닥에 대상을 옮긴다. 대상은 움직이지 않아야 한다. */
	FScriptStep PlaceInSight(const FString& Label, TFunction<APawn*(const FContext&)> GetTarget, double Distance)
	{
		return Do(FString::Printf(TEXT("place %s %.0fm away"), *Label, Distance / 100.0), [Label, GetTarget, Distance](FContext& Context)
		{
			ACharacter* Target = Cast<ACharacter>(GetTarget(Context));
			const APawn* Wingman = GetWingmanPawn(Context);
			UWorld* World = Context.GetPlayWorld();
			const UNavigationSystemV1* NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
			if (!Target || !Wingman || !NavSys)
			{
				Context.Fail(TEXT("condition not met: target or wingman is gone (not a verdict)"));
				return;
			}
			const double HalfHeight = Target->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
			FCollisionQueryParams Query;
			Query.AddIgnoredActor(Wingman);
			Query.AddIgnoredActor(Target);
			for (int32 Try = 0; Try < 72; ++Try)
			{
				const double Yaw = Wingman->GetActorRotation().Yaw + ((Try + 1) / 2) * (Try % 2 == 0 ? -5.0 : 5.0);
				FNavLocation Spot;
				if (!NavSys->ProjectPointToNavigation(Wingman->GetNavAgentLocation() + FRotator(0.0, Yaw, 0.0).Vector() * Distance, Spot, FVector(50.0, 50.0, 100.0)))
				{
					continue;
				}
				// 난간 옆은 뺀다. 튕긴 수류탄이 맵 밖으로 떨어지면 터지기 전에 KillZ(-100, 이 맵의 설정)에서 지워진다(2026-12-26 헤드리스 로그).
				bool bFloorAround = true;
				for (int32 Side = 0; Side < 12 && bFloorAround; ++Side)
				{
					const FVector Around = Spot.Location + FRotator(0.0, Side * 30.0, 0.0).Vector() * 400.0;
					bFloorAround = World->LineTraceTestByChannel(Around + FVector(0.0, 0.0, 100.0), Around - FVector(0.0, 0.0, 60.0), ECC_WorldDynamic, Query);
				}
				if (!bFloorAround)
				{
					continue;
				}
				// 허리 높이와 발 근처가 모두 트인 곳. 굵기를 두어 모서리에 스치는 곳을 뺀다.
				const FVector Center = Spot.Location + FVector(0.0, 0.0, HalfHeight + 3.0);
				if (World->SweepTestByChannel(Wingman->GetActorLocation() + FVector(0.0, 0.0, 25.0), Center, FQuat::Identity, ECC_WorldDynamic, FCollisionShape::MakeSphere(30.f), Query)
					|| World->SweepTestByChannel(Wingman->GetActorLocation() + FVector(0.0, 0.0, 25.0), Spot.Location + FVector(0.0, 0.0, 40.0), FQuat::Identity, ECC_WorldDynamic, FCollisionShape::MakeSphere(20.f), Query))
				{
					continue;
				}
				Target->GetCharacterMovement()->StopMovementImmediately();
				Target->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
				Target->SetActorLocation(Center, false, nullptr, ETeleportType::TeleportPhysics);
				Context.Test.AddInfo(FString::Printf(TEXT("%s placed %.0fcm from the wingman"), *Label, FVector::Dist(Wingman->GetActorLocation(), Center)));
				return;
			}
			Context.Fail(FString::Printf(TEXT("condition not met: no clear spot %.0fm around the wingman (not a verdict)"), Distance / 100.0));
		});
	}

	/** 지금 날아가는 투사체를 터질 때까지 지켜본 결과. */
	struct FGrenadeWatch
	{
		TWeakObjectPtr<AActor> Grenade;
		FVector LastLocation = FVector::ZeroVector;
		double StartSeconds = 0.0;
		double ExplodedAfter = -1.0;
		bool bMontageSeen = false;
	};

	/** 투사체가 터질 때까지(이동 컴포넌트가 꺼지거나 액터가 사라질 때까지) 위치를 따라간다. 그동안 동료의 투척 몽타주도 본다. */
	FScriptStep WatchGrenade(TSharedRef<FGrenadeWatch> Watch)
	{
		return { TEXT("grenade explodes"), [Watch](FContext& Context)
		{
			if (Watch->StartSeconds == 0.0)
			{
				Watch->Grenade = FindGrenade(Context);
				Watch->StartSeconds = FPlatformTime::Seconds();
				if (!Watch->Grenade.IsValid())
				{
					Context.Fail(TEXT("no grenade in the world right after the throw"));
					return true;
				}
				if (const UPrimitiveComponent* Collision = Cast<UPrimitiveComponent>(Watch->Grenade->GetRootComponent()))
				{
					// 경로 검사가 쓰는 채널(WorldDynamic)이 실제 투사체와 같은지.
					Context.Test.AddInfo(FString::Printf(TEXT("grenade collision: %s objectType=%d enabled=%d static=%d dynamic=%d pawn=%d"), *Collision->GetName(),
						static_cast<int32>(Collision->GetCollisionObjectType()), static_cast<int32>(Collision->GetCollisionEnabled()),
						static_cast<int32>(Collision->GetCollisionResponseToChannel(ECC_WorldStatic)), static_cast<int32>(Collision->GetCollisionResponseToChannel(ECC_WorldDynamic)),
						static_cast<int32>(Collision->GetCollisionResponseToChannel(ECC_Pawn))));
					Context.Test.TestEqual(TEXT("grenade object type is WorldDynamic"), static_cast<int32>(Collision->GetCollisionObjectType()), static_cast<int32>(ECC_WorldDynamic));
				}
			}

			const ACharacter* Wingman = Cast<ACharacter>(GetWingmanPawn(Context));
			const UAnimInstance* Anim = Wingman && Wingman->GetMesh() ? Wingman->GetMesh()->GetAnimInstance() : nullptr;
			const UAnimMontage* Montage = Anim ? Anim->GetCurrentActiveMontage() : nullptr;
			Watch->bMontageSeen |= Montage && Montage->GetName() == TEXT("AM_MM_Rifle_GrenadeToss");

			const AActor* Grenade = Watch->Grenade.Get();
			const UProjectileMovementComponent* Movement = Grenade ? Grenade->FindComponentByClass<UProjectileMovementComponent>() : nullptr;
			if (Grenade)
			{
				Watch->LastLocation = Grenade->GetActorLocation();
			}
			if (Movement && Movement->IsActive())
			{
				return false;
			}
			Watch->ExplodedAfter = FPlatformTime::Seconds() - Watch->StartSeconds;
			return true;
		}, 5.0 };
	}

	/** 폭발 위치와 대상의 발 사이 거리가 폭발 반경 안이어야 한다. */
	FScriptStep ExpectExplodedNear(TSharedRef<FGrenadeWatch> Watch, TFunction<APawn*(const FContext&)> GetTarget)
	{
		// 터지지 않고 사라진 것은 여기 오기 전에 WaitLog("Grenade exploded")가 거른다.
		return Do(TEXT("explosion is near the target"), [Watch, GetTarget](FContext& Context)
		{
			const APawn* Target = GetTarget(Context);
			if (!Target)
			{
				Context.Fail(TEXT("condition not met: target is gone (not a verdict)"));
				return;
			}
			const double Error = FVector::Dist(Watch->LastLocation, Target->GetNavAgentLocation());
			Context.Test.TestTrue(FString::Printf(TEXT("explosion %.0fcm from the target (<= %.0f), after %.2fs"), Error, GrenadeRadius, Watch->ExplodedAfter), Error <= GrenadeRadius);
			Context.Test.AddInfo(FString::Printf(TEXT("explosion error %.0fcm after %.2fs"), Error, Watch->ExplodedAfter));
		});
	}

	/** PIE 월드에만 있는 상자 벽. 세상이 끝나면 같이 사라진다. Size는 cm. */
	AActor* SpawnBox(FContext& Context, const FVector& Center, const FRotator& Rotation, const FVector& Size)
	{
		UWorld* World = Context.GetPlayWorld();
		UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		AStaticMeshActor* Box = World && Cube ? World->SpawnActor<AStaticMeshActor>(Center, Rotation) : nullptr;
		if (!Box)
		{
			Context.Fail(TEXT("condition not met: could not spawn a box (not a verdict)"));
			return nullptr;
		}
		Box->SetMobility(EComponentMobility::Movable);
		Box->GetStaticMeshComponent()->SetStaticMesh(Cube);
		Box->GetStaticMeshComponent()->SetCollisionProfileName(TEXT("BlockAll"));
		Box->SetActorScale3D(Size / 100.0);
		return Box;
	}

	struct FBoxes
	{
		TArray<TWeakObjectPtr<AActor>> Actors;
		FVector WallCenter = FVector::ZeroVector;
		/** 동료 -> 대상 방향. */
		FVector Direction = FVector::ForwardVector;
	};

	/**
	 * 플레이어 앞 BehindWall만큼 떨어진 곳에 벽을 세운다. bCeiling이면 벽 위 40cm부터 동료와 플레이어 사이를 덮는다.
	 * 벽은 옆으로 새지 않게 넓게(12m) 만든다.
	 */
	FScriptStep BuildWall(TSharedRef<FBoxes> Boxes, double Height, double BehindWall, bool bCeiling)
	{
		return Do(FString::Printf(TEXT("build %.1fm wall%s"), Height / 100.0, bCeiling ? TEXT(" and ceiling") : TEXT("")), [Boxes, Height, BehindWall, bCeiling](FContext& Context)
		{
			const APawn* Wingman = GetWingmanPawn(Context);
			const APawn* Player = GetPlayerPawn(Context);
			if (!Wingman || !Player)
			{
				Context.Fail(TEXT("condition not met: pawn is gone (not a verdict)"));
				return;
			}
			const FVector From = Wingman->GetNavAgentLocation();
			const FVector To = Player->GetNavAgentLocation();
			const FVector Direction = (To - From).GetSafeNormal2D();
			const FRotator Rotation = Direction.Rotation();
			Boxes->Direction = Direction;
			Boxes->WallCenter = To - Direction * BehindWall + FVector(0.0, 0.0, Height * 0.5);
			Boxes->Actors.Add(SpawnBox(Context, Boxes->WallCenter, Rotation, FVector(30.0, 1200.0, Height)));
			if (bCeiling)
			{
				const FVector Center = (From + To) * 0.5 + FVector(0.0, 0.0, Height + 40.0 + 15.0);
				Boxes->Actors.Add(SpawnBox(Context, Center, Rotation, FVector(FVector::Dist2D(From, To) + 600.0, 1200.0, 30.0)));
			}
		});
	}

	FScriptStep RemoveWalls(TSharedRef<FBoxes> Boxes)
	{
		return Do(TEXT("remove walls"), [Boxes](FContext&)
		{
			for (const TWeakObjectPtr<AActor>& Box : Boxes->Actors)
			{
				if (AActor* Actor = Box.Get())
				{
					Actor->Destroy();
				}
			}
			Boxes->Actors.Reset();
		});
	}

	/** 어빌리티 태그를 막아 발동이 실패하게 한다. */
	FScriptStep SetGrenadeBlocked(bool bBlocked)
	{
		return Do(bBlocked ? TEXT("block grenade abilities") : TEXT("unblock grenade abilities"), [bBlocked](FContext& Context)
		{
			UAbilitySystemComponent* AbilitySystem = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(GetWingmanPawn(Context));
			if (!AbilitySystem)
			{
				Context.Fail(TEXT("condition not met: wingman has no ability system (not a verdict)"));
				return;
			}
			const FGameplayTagContainer Tags(FGameplayTag::RequestGameplayTag(TEXT("Ability.Type.Action.Grenade")));
			bBlocked ? AbilitySystem->BlockAbilitiesWithTags(Tags) : AbilitySystem->UnBlockAbilitiesWithTags(Tags);
		});
	}

	/** 빈 계획 하나를 넣어 컨텍스트(P1·E1 등)를 만든다. Debug.ThrowGrenade는 가장 최근 명령의 ID를 쓴다. */
	TArray<FScriptStep> MakeContext()
	{
		return { ExecPlan(FString()), WaitLog(TEXT("Context \\d+: P1 W1 "), 2.0) };
	}
}

// G1·G4: 트인 곳의 10·17·25m 대상에 던져 매번 폭발 반경 안에서 터진다. 투척 몽타주가 재생된다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEGrenadeThrowTest, "AgentWingman.PIE.GrenadeThrow",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEGrenadeThrowTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TArray<FScriptStep> Steps = MakeContext();
	for (const double Distance : { 1000.0, 1700.0, 2500.0 })
	{
		TSharedRef<FGrenadeWatch> Watch = MakeShared<FGrenadeWatch>();
		Steps.Append({
			WaitGrenadeReady(),
			PlaceInSight(TEXT("player"), GetPlayerPawn, Distance),
			Wait(0.5),
			Exec(TEXT("AgentWingman.Debug.ThrowGrenade P1")),
			WaitLog(TEXT("Grenade planned: "), 1.0),
			WaitLog(TEXT("Grenade launched: Projectile=B_Grenade_C_\\d+ .*Montage=AM_MM_Rifle_GrenadeToss Seconds=0\\.87"), 1.0),
			WaitLog(TEXT("Debug.ThrowGrenade: thrown Id=P1"), 1.0),
			WatchGrenade(Watch),
			WaitLog(TEXT("Grenade exploded: "), 1.0),
			ExpectExplodedNear(Watch, GetPlayerPawn),
			Do(TEXT("montage was playing"), [Watch](FContext& Context) { Context.Test.TestTrue(TEXT("toss montage was active on the wingman"), Watch->bMontageSeen); }),
		});
	}
	Steps.Add(ExpectNoLog(TEXT("Grenade lost")));
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// G2: 2.5m 벽 뒤의 대상. 낮은 궤적은 막히고, 더 높은 궤적을 골라 벽 너머에서 터진다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEGrenadeOverWallTest, "AgentWingman.PIE.GrenadeOverWall",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEGrenadeOverWallTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FBoxes> Boxes = MakeShared<FBoxes>();
	TSharedRef<FGrenadeWatch> Watch = MakeShared<FGrenadeWatch>();
	TArray<FScriptStep> Steps = MakeContext();
	Steps.Append({
		PlaceInSight(TEXT("player"), GetPlayerPawn, 1500.0),
		Wait(0.5),
		BuildWall(Boxes, 250.0, 500.0, /*bCeiling=*/false),
		Wait(0.2),
		Exec(TEXT("AgentWingman.Debug.ThrowGrenade P1")),
		// 앞의 후보가 하나 이상 막혔어야 한다.
		WaitLog(TEXT("Grenade planned: .*Blocked=[1-9]\\d*/"), 1.0),
		WaitLog(TEXT("Debug.ThrowGrenade: thrown Id=P1"), 1.0),
		WatchGrenade(Watch),
		WaitLog(TEXT("Grenade exploded: "), 1.0),
		ExpectExplodedNear(Watch, GetPlayerPawn),
		Do(TEXT("exploded beyond the wall"), [Boxes, Watch](FContext& Context)
		{
			const double Beyond = FVector::DotProduct(Watch->LastLocation - Boxes->WallCenter, Boxes->Direction);
			Context.Test.TestTrue(FString::Printf(TEXT("explosion is %.0fcm beyond the wall"), Beyond), Beyond > 15.0);
		}),
	});
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// G3: 높은 벽, 벽과 천장, 사거리 밖. 투사체도 쿨다운도 생기지 않는다. 치우면 바로 던진다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEGrenadeBlockedTest, "AgentWingman.PIE.GrenadeBlocked",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEGrenadeBlockedTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FBoxes> Boxes = MakeShared<FBoxes>();
	TArray<FScriptStep> Steps = MakeContext();
	Steps.Append({
		PlaceInSight(TEXT("player"), GetPlayerPawn, 1500.0),
		Wait(0.5),
		BuildWall(Boxes, 1000.0, 500.0, /*bCeiling=*/false),
		Wait(0.2),
		Exec(TEXT("AgentWingman.Debug.ThrowGrenade P1")),
		WaitLog(TEXT("Grenade not planned: Reason=PathBlocked .*FirstBlocker=StaticMeshActor"), 1.0),
		WaitLog(TEXT("Debug.ThrowGrenade: not thrown Id=P1 Reason=PathBlocked"), 1.0),
		ExpectNothingThrown(),
		RemoveWalls(Boxes),
		// G2와 같은 벽에 천장만 더한다: 넘어갈 높은 궤적이 막힌다.
		BuildWall(Boxes, 250.0, 500.0, /*bCeiling=*/true),
		Wait(0.2),
		Exec(TEXT("AgentWingman.Debug.ThrowGrenade P1")),
		WaitLog(TEXT("Debug.ThrowGrenade: not thrown Id=P1 Reason=PathBlocked"), 1.0),
		ExpectNothingThrown(),
		RemoveWalls(Boxes),
		Do(TEXT("lift player 45m"), [](FContext& Context)
		{
			ACharacter* Player = Cast<ACharacter>(GetPlayerPawn(Context));
			if (!Player)
			{
				Context.Fail(TEXT("condition not met: player is gone (not a verdict)"));
				return;
			}
			Player->GetCharacterMovement()->SetMovementMode(MOVE_Flying);
			Player->SetActorLocation(Player->GetActorLocation() + FVector(0.0, 0.0, 4500.0), false, nullptr, ETeleportType::TeleportPhysics);
		}),
		Exec(TEXT("AgentWingman.Debug.ThrowGrenade P1")),
		WaitLog(TEXT("Debug.ThrowGrenade: not thrown Id=P1 Reason=OutOfRange"), 1.0),
		ExpectNothingThrown(),
		// 실패 셋이 아무것도 남기지 않았는지: 같은 자리에서 바로 던져진다.
		PlaceInSight(TEXT("player"), GetPlayerPawn, 1500.0),
		Wait(0.5),
		Exec(TEXT("AgentWingman.Debug.ThrowGrenade P1")),
		WaitLog(TEXT("Debug.ThrowGrenade: thrown Id=P1"), 1.0),
	});
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// 거절: 모르는 ID, 자기 자신, 연속 투척, 막힌 어빌리티, 잘못된 발사 값. 값이 잘못되면 커밋 전에 취소한다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEGrenadeRejectsTest, "AgentWingman.PIE.GrenadeRejects",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEGrenadeRejectsTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	/** 발사 값을 직접 넣어 발동한다. Velocity가 없으면 데이터 없이. 테스트 모듈은 런타임 모듈을 링크하지 않아 리플렉션으로 만든다. */
	auto TriggerWith = [](const FString& Label, TOptional<FVector> Velocity)
	{
		return Do(TEXT("trigger with ") + Label, [Velocity](FContext& Context)
		{
			UAbilitySystemComponent* AbilitySystem = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(GetWingmanPawn(Context));
			const FGameplayAbilitySpecHandle Handle = FindAbilityByName(AbilitySystem, WingmanGrenadeAbilityName);
			UScriptStruct* Struct = FindObject<UScriptStruct>(nullptr, TEXT("/Script/AgentWingmanRuntime.AIAgentGrenadeTargetData"));
			const FStructProperty* VelocityProperty = Struct ? CastField<FStructProperty>(Struct->FindPropertyByName(TEXT("LaunchVelocity"))) : nullptr;
			if (!Handle.IsValid() || !VelocityProperty)
			{
				Context.Fail(TEXT("wingman grenade ability or its launch data struct not found"));
				return;
			}
			FGameplayEventData Event;
			if (Velocity.IsSet())
			{
				void* Memory = FMemory::Malloc(Struct->GetStructureSize(), Struct->GetMinAlignment());
				Struct->InitializeStruct(Memory);
				*VelocityProperty->ContainerPtrToValuePtr<FVector>(Memory) = Velocity.GetValue();
				// new로 만든 것이 아니라 핸들의 Add(기본 delete)를 쓰지 않고, 엔진 역직렬화와 같은 해제자를 붙인다(GameplayAbilityTargetTypes.cpp:237).
				Event.TargetData.Data.Add(TSharedPtr<FGameplayAbilityTargetData>(static_cast<FGameplayAbilityTargetData*>(Memory), FGameplayAbilityTargetDataDeleter()));
			}
			AbilitySystem->TriggerAbilityFromGameplayEvent(Handle, AbilitySystem->AbilityActorInfo.Get(), FGameplayTag(), &Event, *AbilitySystem);
		});
	};

	TArray<FScriptStep> Steps = MakeContext();
	Steps.Append({
		PlaceInSight(TEXT("player"), GetPlayerPawn, 1500.0),
		Wait(0.5),
		Exec(TEXT("AgentWingman.Debug.ThrowGrenade E9")),
		WaitLog(TEXT("not thrown Id=E9 Reason=UnknownTarget:E9"), 1.0),
		Exec(TEXT("AgentWingman.Debug.ThrowGrenade W1")),
		WaitLog(TEXT("not thrown Id=W1 Reason=TargetIsSelf:W1"), 1.0),
		TriggerWith(TEXT("no data"), {}),
		WaitLog(TEXT("Grenade cancelled: Reason=NoLaunchData"), 1.0),
		TriggerWith(TEXT("NaN"), FVector(NAN, 0.0, 0.0)),
		WaitLog(TEXT("Grenade cancelled: Reason=InvalidVelocity"), 1.0),
		TriggerWith(TEXT("too fast"), FVector(2600.0, 0.0, 0.0)),
		WaitLog(TEXT("Grenade cancelled: Reason=InvalidVelocity"), 1.0),
		SetGrenadeBlocked(true),
		Exec(TEXT("AgentWingman.Debug.ThrowGrenade P1")),
		WaitLog(TEXT("not thrown Id=P1 Reason=ActivateFailed:\\S+"), 1.0),
		SetGrenadeBlocked(false),
		ExpectNothingThrown(),
		// 여기까지 아무것도 소모하지 않았으므로 바로 던져지고, 이어서 던지면 쿨다운이다.
		Exec(TEXT("AgentWingman.Debug.ThrowGrenade P1")),
		WaitLog(TEXT("Debug.ThrowGrenade: thrown Id=P1"), 1.0),
		Exec(TEXT("AgentWingman.Debug.ThrowGrenade P1")),
		WaitLog(TEXT("not thrown Id=P1 Reason=Cooldown\\([45]\\.\\ds\\)"), 1.0),
		Do(TEXT("only one grenade"), [](FContext& Context)
		{
			int32 Count = 0;
			for (TActorIterator<AActor> It(Context.GetPlayWorld()); It; ++It)
			{
				Count += It->GetClass()->GetName() == GrenadeClassName ? 1 : 0;
			}
			Context.Test.TestEqual(TEXT("grenades in the world"), Count, 1);
		}),
	});
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// 적(E1)에게 던지면 피해를 준다. 직접 맞으면 신관을 기다리지 않는다. 죽은 적은 TargetLost.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEGrenadeEnemyTest, "AgentWingman.PIE.GrenadeEnemy",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEGrenadeEnemyTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FPIEOptions Options;
	Options.NumBots = 1;
	// 동료도 쏘지 않으므로 체력이 줄면 수류탄 때문이다.
	Options.bBotsAttack = false;

	TSharedRef<FGrenadeWatch> Watch = MakeShared<FGrenadeWatch>();
	TSharedRef<float> StartHealth = MakeShared<float>(0.f);
	TArray<FScriptStep> Steps = {
		Until(TEXT("enemy pawn"), 30.0, [](FContext& Context) { return GetEnemyPawn(Context) != nullptr; }),
		Wait(3.0), // 스폰 보호가 끝나길 기다린다
		Do(TEXT("stop enemy"), [](FContext& Context)
		{
			AAIController* Enemy = Context.FindLyraBot();
			if (!Enemy || !Enemy->GetBrainComponent())
			{
				Context.Fail(TEXT("condition not met: enemy is gone (not a verdict)"));
				return;
			}
			Enemy->GetBrainComponent()->StopLogic(TEXT("AgentWingmanTests"));
			Enemy->StopMovement();
		}),
		PlaceInSight(TEXT("enemy"), GetEnemyPawn, 1200.0),
		Wait(0.5),
		ExecPlan(FString()),
		WaitLog(TEXT("Context \\d+: .* E1 Hash="), 2.0),
		Do(TEXT("remember health"), [StartHealth](FContext& Context)
		{
			const ULyraHealthComponent* Health = ULyraHealthComponent::FindHealthComponent(GetEnemyPawn(Context));
			*StartHealth = Health ? Health->GetHealth() : 0.f;
		}),
		Exec(TEXT("AgentWingman.Debug.ThrowGrenade E1")),
		WaitLog(TEXT("Debug.ThrowGrenade: thrown Id=E1"), 1.0),
		WatchGrenade(Watch),
		WaitLog(TEXT("Grenade exploded: "), 1.0),
		Do(TEXT("enemy was hurt"), [Watch, StartHealth](FContext& Context)
		{
			const ULyraHealthComponent* Health = ULyraHealthComponent::FindHealthComponent(GetEnemyPawn(Context));
			const float Now = Health ? Health->GetHealth() : 0.f;
			Context.Test.AddInfo(FString::Printf(TEXT("enemy health %.0f -> %.0f, exploded after %.2fs"), *StartHealth, Now, Watch->ExplodedAfter));
			Context.Test.TestTrue(TEXT("enemy lost health"), *StartHealth > 0.f && Now < *StartHealth);
			Context.Test.TestTrue(TEXT("exploded on contact, before the 2s fuse"), Watch->ExplodedAfter < 1.9);
		}),
		WaitGrenadeReady(),
		Exec(TEXT("AgentWingman.Debug.KillTarget E1")),
		Exec(TEXT("AgentWingman.Debug.ThrowGrenade E1")),
		WaitLog(TEXT("not thrown Id=E1 Reason=TargetLost"), 1.0),
		ExpectNothingThrown(),
	};
	RunInPIE(*this, MoveTemp(Steps), Options);
	return true;
}

namespace AgentWingman::PIETests
{
	float GetPawnHealth(const APawn* Pawn)
	{
		const ULyraHealthComponent* Health = ULyraHealthComponent::FindHealthComponent(Pawn);
		return Health ? Health->GetHealth() : 0.f;
	}

	/** 적을 세우고 컨텍스트에 E1을 넣는다. 동료도 적도 쏘지 않는 옵션과 함께 쓴다. */
	TArray<FScriptStep> StopEnemyAndMakeContext()
	{
		return {
			Until(TEXT("enemy pawn"), 30.0, [](FContext& Context) { return GetEnemyPawn(Context) != nullptr; }),
			Wait(3.0), // 스폰 보호가 끝나길 기다린다
			Do(TEXT("stop enemy"), [](FContext& Context)
			{
				AAIController* Enemy = Context.FindLyraBot();
				if (!Enemy || !Enemy->GetBrainComponent())
				{
					Context.Fail(TEXT("condition not met: enemy is gone (not a verdict)"));
					return;
				}
				Enemy->GetBrainComponent()->StopLogic(TEXT("AgentWingmanTests"));
				Enemy->StopMovement();
			}),
			ExecPlan(FString()),
			WaitLog(TEXT("Context \\d+: .* E1 Hash="), 2.0),
		};
	}

	/** 동료의 체력이 그대로여야 한다(자기 수류탄에 다치지 않음). */
	FScriptStep ExpectWingmanUnhurt(TSharedRef<float> StartHealth)
	{
		return Do(TEXT("wingman unhurt"), [StartHealth](FContext& Context)
		{
			const float Now = GetPawnHealth(GetWingmanPawn(Context));
			Context.Test.AddInfo(FString::Printf(TEXT("wingman health %.0f -> %.0f"), *StartHealth, Now));
			Context.Test.TestTrue(TEXT("wingman kept its health"), *StartHealth > 0.f && Now >= *StartHealth);
		});
	}

	/** CP_1(이름순 첫 거점)의 바닥에서 1.2m 앞에 적을, 12m 떨어진 트인 곳에 동료를 세운다. */
	FScriptStep PlaceEnemyOnControlPoint()
	{
		return Do(TEXT("place enemy on CP_1, wingman 12m away"), [](FContext& Context)
		{
			UWorld* World = Context.GetPlayWorld();
			ACharacter* Wingman = Cast<ACharacter>(GetWingmanPawn(Context));
			ACharacter* Enemy = Cast<ACharacter>(GetEnemyPawn(Context));
			const UNavigationSystemV1* NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
			AActor* Point = nullptr;
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				if (It->GetClass()->GetName() == TEXT("B_ControlPointVolume_C") && (!Point || It->GetName() < Point->GetName()))
				{
					Point = *It;
				}
			}
			FNavLocation Floor;
			if (!Wingman || !Enemy || !NavSys || !Point || !NavSys->ProjectPointToNavigation(Point->GetActorLocation(), Floor, FVector(100.0, 100.0, 500.0)))
			{
				Context.Fail(TEXT("condition not met: pawn, control point or its floor not found (not a verdict)"));
				return;
			}
			const FVector Up(0.0, 0.0, Wingman->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 3.0);
			FCollisionQueryParams Query;
			Query.AddIgnoredActor(Wingman);
			Query.AddIgnoredActor(Enemy);
			for (int32 Try = 0; Try < 72; ++Try)
			{
				const FVector Direction = FRotator(0.0, Try * 5.0, 0.0).Vector();
				FNavLocation From;
				FNavLocation Stand;
				if (!NavSys->ProjectPointToNavigation(Floor.Location + Direction * 1200.0, From, FVector(50.0, 50.0, 100.0))
					|| !NavSys->ProjectPointToNavigation(Floor.Location + Direction * 120.0, Stand, FVector(30.0, 30.0, 100.0))
					|| World->SweepTestByChannel(From.Location + Up, Stand.Location + Up, FQuat::Identity, ECC_WorldDynamic, FCollisionShape::MakeSphere(30.f), Query))
				{
					continue;
				}
				Wingman->GetCharacterMovement()->StopMovementImmediately();
				Enemy->GetCharacterMovement()->StopMovementImmediately();
				Wingman->SetActorLocation(From.Location + Up, false, nullptr, ETeleportType::TeleportPhysics);
				Enemy->SetActorLocation(Stand.Location + Up, false, nullptr, ETeleportType::TeleportPhysics);
				return;
			}
			Context.Fail(TEXT("condition not met: no clear line to CP_1 (not a verdict)"));
		});
	}
}

// 너무 가까운 대상은 거절한다(TooClose). 하한 바로 밖에서는 던지고, 동료는 다치지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEGrenadeTooCloseTest, "AgentWingman.PIE.GrenadeTooClose",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEGrenadeTooCloseTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FPIEOptions Options;
	Options.NumBots = 1;
	Options.bBotsAttack = false;

	TSharedRef<float> StartHealth = MakeShared<float>(0.f);
	TArray<FScriptStep> Steps = StopEnemyAndMakeContext();
	Steps.Append({
		Do(TEXT("remember wingman health"), [StartHealth](FContext& Context) { *StartHealth = GetPawnHealth(GetWingmanPawn(Context)); }),
		PlaceInSight(TEXT("enemy"), GetEnemyPawn, 300.0),
		Wait(0.3),
		Exec(TEXT("AgentWingman.Debug.ThrowGrenade E1")),
		// 거절하지 않으면 여기서 동료의 체력이 준다.
		Wait(2.5),
		ExpectWingmanUnhurt(StartHealth),
		WaitLog(TEXT("not thrown Id=E1 Reason=TooClose"), 1.0),
		ExpectNothingThrown(),
		// 하한(6m) 바로 밖의 적: 닿자마자 터진다.
		PlaceInSight(TEXT("enemy"), GetEnemyPawn, 680.0),
		Wait(0.3),
		Exec(TEXT("AgentWingman.Debug.ThrowGrenade E1")),
		WaitLog(TEXT("Debug.ThrowGrenade: thrown Id=E1"), 1.0),
		WaitLog(TEXT("Grenade exploded: "), 4.0),
		Wait(0.3),
		ExpectWingmanUnhurt(StartHealth),
		WaitGrenadeReady(),
		// 하한 바로 밖의 아군: 튕긴 뒤 신관으로 터진다.
		PlaceInSight(TEXT("player"), GetPlayerPawn, 680.0),
		Wait(0.3),
		Exec(TEXT("AgentWingman.Debug.ThrowGrenade P1")),
		WaitLog(TEXT("Debug.ThrowGrenade: thrown Id=P1"), 1.0),
		WaitLog(TEXT("Grenade exploded: "), 4.0),
		Wait(0.3),
		ExpectWingmanUnhurt(StartHealth),
	});
	RunInPIE(*this, MoveTemp(Steps), Options);
	return true;
}

// 거점을 노릴 때 거점에 선 적은 장애물이 아니다: 막혔다고 거절하지 않고 던져서 적에게 피해를 준다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEGrenadeEnemyOnPointTest, "AgentWingman.PIE.GrenadeEnemyOnPoint",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEGrenadeEnemyOnPointTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FPIEOptions Options;
	Options.NumBots = 1;
	Options.bBotsAttack = false;

	TSharedRef<float> StartHealth = MakeShared<float>(0.f);
	TArray<FScriptStep> Steps = StopEnemyAndMakeContext();
	Steps.Append({
		PlaceEnemyOnControlPoint(),
		Wait(0.3),
		Do(TEXT("remember enemy health"), [StartHealth](FContext& Context) { *StartHealth = GetPawnHealth(GetEnemyPawn(Context)); }),
		Exec(TEXT("AgentWingman.Debug.ThrowGrenade CP_1")),
		// 첫 후보(가장 낮은 궤적)가 적에게 닿으므로 막힌 후보가 없어야 한다.
		WaitLog(TEXT("Grenade planned: Target=B_ControlPointVolume_C\\S* .*Blocked=0/"), 1.0),
		WaitLog(TEXT("Debug.ThrowGrenade: thrown Id=CP_1"), 1.0),
		WaitLog(TEXT("Grenade exploded: "), 4.0),
		Wait(0.2),
		Do(TEXT("enemy on the point was hurt"), [StartHealth](FContext& Context)
		{
			const float Now = GetPawnHealth(GetEnemyPawn(Context));
			Context.Test.AddInfo(FString::Printf(TEXT("enemy health %.0f -> %.0f"), *StartHealth, Now));
			Context.Test.TestTrue(TEXT("enemy lost health"), *StartHealth > 0.f && Now < *StartHealth);
		}),
	});
	RunInPIE(*this, MoveTemp(Steps), Options);
	return true;
}

// 동료가 죽으면 던지지 않고, 리스폰 뒤에는 처음 받은 어빌리티로 다시 던진다(중복으로 주지 않는다).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEGrenadeRespawnTest, "AgentWingman.PIE.GrenadeRespawn",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEGrenadeRespawnTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FGrenadeWatch> Watch = MakeShared<FGrenadeWatch>();
	TArray<FScriptStep> Steps = MakeContext();
	Steps.Append({
		Exec(TEXT("AgentWingman.Debug.KillWingman")),
		Exec(TEXT("AgentWingman.Debug.ThrowGrenade P1")),
		WaitLog(TEXT("not thrown Id=P1 Reason=(WingmanDead|NoWingmanPawn)"), 1.0),
		WaitLog(TEXT("Grenade ability kept: Pawn=B_"), 30.0),
		Until(TEXT("respawned wingman"), 10.0, [](FContext& Context)
		{
			const ULyraHealthComponent* Health = ULyraHealthComponent::FindHealthComponent(GetWingmanPawn(Context));
			return Health && !Health->IsDeadOrDying();
		}),
		Wait(1.0),
		Do(TEXT("one grenade ability"), [](FContext& Context)
		{
			int32 Count = 0;
			FindAbilityByName(UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(GetWingmanPawn(Context)), WingmanGrenadeAbilityName, &Count);
			Context.Test.TestEqual(TEXT("grenade ability count"), Count, 1);
		}),
	});
	Steps.Append(MakeContext());
	Steps.Append({
		PlaceInSight(TEXT("player"), GetPlayerPawn, 1500.0),
		Wait(0.5),
		Exec(TEXT("AgentWingman.Debug.ThrowGrenade P1")),
		WaitLog(TEXT("Debug.ThrowGrenade: thrown Id=P1"), 1.0),
		WatchGrenade(Watch),
		WaitLog(TEXT("Grenade exploded: "), 1.0),
		ExpectExplodedNear(Watch, GetPlayerPawn),
	});
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// G4: 동료가 던진 뒤에도 플레이어의 원래 수류탄(GA_Grenade)은 원래 속도(2500)로 나간다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEGrenadePlayerTest, "AgentWingman.PIE.GrenadePlayer",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEGrenadePlayerTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FGrenadeWatch> Watch = MakeShared<FGrenadeWatch>();
	TArray<FScriptStep> Steps = MakeContext();
	Steps.Append({
		PlaceInSight(TEXT("player"), GetPlayerPawn, 1000.0),
		Wait(0.5),
		Exec(TEXT("AgentWingman.Debug.ThrowGrenade P1")),
		WaitLog(TEXT("Debug.ThrowGrenade: thrown Id=P1"), 1.0),
		WatchGrenade(Watch),
		WaitLog(TEXT("Grenade exploded: "), 1.0),
		Until(TEXT("wingman grenade gone"), 10.0, [](FContext& Context) { return !FindGrenade(Context); }),
		Do(TEXT("player throws"), [](FContext& Context)
		{
			UAbilitySystemComponent* AbilitySystem = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(GetPlayerPawn(Context));
			const FGameplayAbilitySpecHandle Handle = FindAbilityByName(AbilitySystem, PlayerGrenadeAbilityName);
			if (!Handle.IsValid() || !AbilitySystem->TryActivateAbility(Handle))
			{
				Context.Fail(TEXT("player GA_Grenade not found or not activated"));
			}
		}),
		Until(TEXT("player grenade speed"), 2.0, [](FContext& Context)
		{
			const AActor* Grenade = FindGrenade(Context);
			const UProjectileMovementComponent* Movement = Grenade ? Grenade->FindComponentByClass<UProjectileMovementComponent>() : nullptr;
			if (!Movement)
			{
				return false;
			}
			const double Speed = Movement->Velocity.Size();
			Context.Test.AddInfo(FString::Printf(TEXT("player grenade: initialSpeed=%.0f speed=%.0f"), Movement->InitialSpeed, Speed));
			Context.Test.TestTrue(TEXT("InitialSpeed is still 2500"), FMath::IsNearlyEqual(Movement->InitialSpeed, 2500.f, 1.f));
			Context.Test.TestTrue(FString::Printf(TEXT("speed %.0f is about 2500"), Speed), FMath::IsNearlyEqual(Speed, 2500.0, 60.0));
			return true;
		}),
	});
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// ---------------------------------------------------------------------------
// M3.4: 큐의 CastAbility(조준 -> 투척)와 실패 처리.
namespace AgentWingman::PIETests
{
	/** UAIAgentActionComponent::ExecutorFocusPriority와 같은 값(테스트 모듈은 런타임 모듈을 링크하지 않는다). */
	constexpr uint8 AimFocusPriority = 3;

	FString CastJson(const FString& TargetId)
	{
		return FString::Printf(TEXT("{\"action\":\"CastAbility\",\"abilityId\":\"Grenade\",\"targetId\":\"%s\"}"), *TargetId);
	}

	FString MoveJson(const FString& TargetId)
	{
		return FString::Printf(TEXT("{\"action\":\"MoveToTarget\",\"targetId\":\"%s\"}"), *TargetId);
	}

	/** 동료의 몸통 Yaw와 대상 방향의 차이(도). 폰이 없으면 -1. */
	double GetYawErrorTo(const FContext& Context, const APawn* Target)
	{
		const APawn* Wingman = GetWingmanPawn(Context);
		return Wingman && Target ? FMath::Abs(FMath::FindDeltaAngleDegrees(Wingman->GetActorRotation().Yaw,
			(Target->GetActorLocation() - Wingman->GetActorLocation()).Rotation().Yaw)) : -1.0;
	}

	/** 동료를 대상의 반대쪽으로 돌린다. 바로 다음 단계가 같은 틱에 이어진다. */
	FScriptStep TurnWingmanAway(TFunction<APawn*(const FContext&)> GetTarget)
	{
		return Do(TEXT("turn wingman away"), [GetTarget](FContext& Context)
		{
			APawn* Wingman = GetWingmanPawn(Context);
			const APawn* Target = GetTarget(Context);
			if (!Wingman || !Target)
			{
				Context.Fail(TEXT("condition not met: pawn is gone (not a verdict)"));
				return;
			}
			const FRotator Away(0.0, (Wingman->GetActorLocation() - Target->GetActorLocation()).Rotation().Yaw, 0.0);
			Wingman->SetActorRotation(Away, ETeleportType::TeleportPhysics);
			Wingman->GetController()->SetControlRotation(Away);
			Context.Test.TestTrue(TEXT("wingman faces away"), GetYawErrorTo(Context, Target) > 170.0);
		});
	}

	/** 동료가 대상을 보고 있어야 한다(또는 bAway면 등지고 있어야 한다). */
	FScriptStep ExpectFacing(TFunction<APawn*(const FContext&)> GetTarget, bool bAway = false)
	{
		return Do(bAway ? TEXT("wingman still faces away") : TEXT("wingman faces the target"), [GetTarget, bAway](FContext& Context)
		{
			const double Error = GetYawErrorTo(Context, GetTarget(Context));
			Context.Test.AddInfo(FString::Printf(TEXT("yaw error to the target: %.1f"), Error));
			Context.Test.TestTrue(FString::Printf(TEXT("yaw error %.1f"), Error), bAway ? Error > 170.0 : Error >= 0.0 && Error <= 5.0);
		});
	}

	/** 조준용 포커스가 남아 있지 않아야 한다. */
	FScriptStep ExpectAimFocusCleared(const FString& When)
	{
		return Do(TEXT("aim focus cleared ") + When, [When](FContext& Context)
		{
			const AAIController* Wingman = Context.FindWingman();
			if (!Wingman)
			{
				Context.Fail(TEXT("condition not met: wingman controller is gone (not a verdict)"));
				return;
			}
			Context.Test.TestNull(TEXT("aim focus actor ") + When, Wingman->GetFocusActorForPriority(AimFocusPriority));
			Context.Test.TestFalse(TEXT("aim focal point ") + When, FAISystem::IsValidLocation(Wingman->GetFocalPointForPriority(AimFocusPriority)));
		});
	}

	/** 이동하는 쪽을 보고 있어야 한다(옛 대상을 계속 보면 어긋난다). 모퉁이에서 잠깐 어긋날 수 있어 맞을 때까지 기다린다. */
	FScriptStep WaitFacingMove()
	{
		return Until(TEXT("wingman faces its movement"), 3.0, [](FContext& Context)
		{
			const APawn* Wingman = GetWingmanPawn(Context);
			if (!Wingman || Wingman->GetVelocity().Size2D() < 100.0)
			{
				return false;
			}
			const double Error = FMath::Abs(FMath::FindDeltaAngleDegrees(Wingman->GetActorRotation().Yaw, Wingman->GetVelocity().Rotation().Yaw));
			if (Error > 20.0)
			{
				return false;
			}
			Context.Test.AddInfo(FString::Printf(TEXT("yaw error to the movement: %.1f"), Error));
			return true;
		});
	}

	/** 지금까지 이 글자가 든 줄이 Count번이어야 한다. */
	FScriptStep ExpectLogCount(const FString& Text, int32 Count)
	{
		return Do(FString::Printf(TEXT("%d log lines with: %s"), Count, *Text), [Text, Count](FContext& Context)
		{
			int32 Found = 0;
			for (const FLogCapture::FLine& Line : Context.Log.GetLines())
			{
				Found += Line.Text.Contains(Text, ESearchCase::CaseSensitive) ? 1 : 0;
			}
			Context.Test.TestEqual(TEXT("lines with ") + Text, Found, Count);
		});
	}
}

// A1: 등지고 있던 동료가 돌아서 적에게 던지고, 거점으로 이동해 자리를 지킨다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIECastSequenceTest, "AgentWingman.PIE.CastSequence",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIECastSequenceTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FPIEOptions Options;
	Options.NumBots = 1;
	Options.bBotsAttack = false;

	TSharedRef<float> StartHealth = MakeShared<float>(0.f);
	TArray<FScriptStep> Steps = StopEnemyAndMakeContext();
	Steps.Append({
		PlaceInSight(TEXT("enemy"), GetEnemyPawn, 1200.0),
		Wait(0.5),
		Do(TEXT("remember enemy health"), [StartHealth](FContext& Context) { *StartHealth = GetPawnHealth(GetEnemyPawn(Context)); }),
		TurnWingmanAway(GetEnemyPawn),
		ExecPlan(CastJson(TEXT("E1")) + TEXT(",") + MoveJson(TEXT("CP_1")) + TEXT(",{\"action\":\"HoldPosition\"}")),
		WaitLog(TEXT("Queue \\d+ started: Steps=3"), 1.0),
		WaitLog(TEXT("Step \\d+/1 started: CastAbility Target=E1 Ability=Grenade"), 1.0),
		WaitLog(TEXT("Aim \\d+ started: Target=E1"), 1.0),
		WaitLog(TEXT("Grenade launched: "), 2.0),
		// 던진 틱의 몸통 방향을 직접 잰다.
		ExpectFacing(GetEnemyPawn),
		WaitLog(TEXT("Step \\d+/1 finished: Result=Success"), 1.0),
		WaitLog(TEXT("Step \\d+/2 started: MoveToTarget Target=CP_1"), 1.0),
		Until(TEXT("enemy lost health"), 4.0, [StartHealth](FContext& Context)
		{
			const float Now = GetPawnHealth(GetEnemyPawn(Context));
			if (*StartHealth <= 0.f || Now >= *StartHealth)
			{
				return false;
			}
			Context.Test.AddInfo(FString::Printf(TEXT("enemy health %.0f -> %.0f"), *StartHealth, Now));
			return true;
		}),
		WaitLog(TEXT("Step \\d+/2 finished: Result=(Success|AlreadyAtGoal)"), 35.0),
		WaitLog(TEXT("Step \\d+/3 finished: Result=Holding"), 2.0),
		WaitLog(TEXT("Queue \\d+ finished: Result=Success Step=3"), 1.0),
		WaitDefending(),
		ExpectDefending(),
		ExpectAimFocusCleared(TEXT("after the queue")),
	});
	RunInPIE(*this, MoveTemp(Steps), Options);
	return true;
}

// A2: 쿨다운이면 돌아서지 않고 남은 시간과 함께 끝난다. 쿨다운이 끝나면 다시 던진다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIECastCooldownTest, "AgentWingman.PIE.CastCooldown",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIECastCooldownTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TArray<FScriptStep> Steps = {
		PlaceInSight(TEXT("player"), GetPlayerPawn, 1500.0),
		Wait(0.5),
		ExecPlan(CastJson(TEXT("P1"))),
		WaitLog(TEXT("Queue \\d+ finished: Result=Success Step=1"), 2.0),
		WaitLog(TEXT("Wingman BT restarted"), 1.0),
		// 이미 대상을 보고 있으면 조준했는지 알 수 없으므로 돌려놓고 명령한다.
		TurnWingmanAway(GetPlayerPawn),
		ExecPlan(CastJson(TEXT("P1")) + TEXT(",") + MoveJson(TEXT("CP_1"))),
		WaitLog(TEXT("Step \\d+/1 finished: Result=Cooldown\\([45]\\.\\ds\\)"), 1.0),
		WaitLog(TEXT("Queue \\d+ finished: Result=Failed Step=1"), 1.0),
		ExpectLogCount(TEXT("Aim "), 2), // 첫 투척의 started, done
		Wait(0.5),
		ExpectFacing(GetPlayerPawn, /*bAway=*/true),
		ExpectNoLog(TEXT("/2 started")),
		WaitGrenadeReady(),
		ExecPlan(CastJson(TEXT("P1"))),
		WaitLog(TEXT("Grenade launched: "), 2.0),
		ExpectFacing(GetPlayerPawn),
		WaitLog(TEXT("Queue \\d+ finished: Result=Success Step=1"), 1.0),
	};
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// A3: 조준 중 적이 죽으면 던지지 않고 TargetLost로 끝나고 방어 BT로 돌아온다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIECastTargetLostTest, "AgentWingman.PIE.CastTargetLost",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIECastTargetLostTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FPIEOptions Options;
	Options.NumBots = 1;
	Options.bBotsAttack = false;

	TArray<FScriptStep> Steps = StopEnemyAndMakeContext();
	Steps.Append({
		PlaceInSight(TEXT("enemy"), GetEnemyPawn, 1200.0),
		Wait(0.5),
		SetCVar(TEXT("AgentWingman.Debug.AimHoldSeconds"), TEXT("3")),
		TurnWingmanAway(GetEnemyPawn),
		ExecPlan(CastJson(TEXT("E1")) + TEXT(",") + MoveJson(TEXT("CP_1"))),
		WaitLog(TEXT("Aim \\d+ started: Target=E1"), 1.0),
		Wait(0.5),
		ExpectFacing(GetEnemyPawn),
		ExpectNoLog(TEXT("Grenade planned")),
		Exec(TEXT("AgentWingman.Debug.KillTarget E1")),
		WaitLog(TEXT("Step \\d+/1 finished: Result=TargetLost"), 1.0),
		ExpectAimFocusCleared(TEXT("right after TargetLost")),
		WaitLog(TEXT("Queue \\d+ finished: Result=Failed Step=1"), 1.0),
		WaitLog(TEXT("Wingman BT restarted"), 1.0),
		// 조준 유지 시간이 지난 뒤에도 던지지 않아야 한다.
		Wait(3.0),
		ExpectNothingThrown(),
		ExpectNoLog(TEXT("Grenade planned")),
		ExpectNoLog(TEXT("/2 started")),
		ExpectDefending(),
	});
	RunInPIE(*this, MoveTemp(Steps), Options);
	return true;
}

// A4: 조준이 최대 시간을 넘기면 Timeout. 방어 BT로 돌아오고, 다음 이동에서는 가는 쪽을 본다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIECastTimeoutTest, "AgentWingman.PIE.CastTimeout",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIECastTimeoutTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<double> AimStartSeconds = MakeShared<double>(0.0);
	TArray<FScriptStep> Steps = {
		PlaceInSight(TEXT("player"), GetPlayerPawn, 1500.0),
		Wait(0.5),
		SetCVar(TEXT("AgentWingman.Debug.AimHoldSeconds"), TEXT("3")),
		SetCVar(TEXT("AgentWingman.Debug.StepMaxSeconds"), TEXT("1")),
		ExecPlan(CastJson(TEXT("P1")) + TEXT(",") + MoveJson(TEXT("CP_1"))),
		WaitLog(TEXT("Aim \\d+ started: Target=P1"), 1.0),
		Do(TEXT("remember aim start"), [AimStartSeconds](FContext& Context) { *AimStartSeconds = Context.LastMatchSeconds; }),
		WaitLog(TEXT("Step \\d+/1 finished: Result=Timeout"), 3.0),
		Do(TEXT("elapsed about 1s"), [AimStartSeconds](FContext& Context)
		{
			const double Elapsed = Context.LastMatchSeconds - *AimStartSeconds;
			Context.Test.AddInfo(FString::Printf(TEXT("aimed for %.2fs"), Elapsed));
			Context.Test.TestTrue(TEXT("elapsed is about 1s"), Elapsed > 0.5 && Elapsed < 2.5);
		}),
		// BT가 돌아오면 그쪽에서도 지우므로 그 전(같은 틱)에 본다.
		ExpectAimFocusCleared(TEXT("right after Timeout")),
		WaitLog(TEXT("Queue \\d+ finished: Result=Failed Step=1"), 1.0),
		WaitLog(TEXT("Wingman BT restarted"), 1.0),
		Wait(3.0),
		ExpectNothingThrown(),
		ExpectNoLog(TEXT("Grenade planned")),
		ExpectNoLog(TEXT("/2 started")),
		ExpectDefending(),
		SetCVar(TEXT("AgentWingman.Debug.StepMaxSeconds"), TEXT("0")),
		ExecMovePlan({ TEXT("CP_1") }),
		WaitMoving(5.0),
		WaitFacingMove(),
	};
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// A5: 잘못된 계획은 실행 전에 거절되고 하던 이동은 계속된다. 실행 중 실패한 투척 뒤의 단계는 시작하지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIECastRejectsTest, "AgentWingman.PIE.CastRejects",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIECastRejectsTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FBoxes> Boxes = MakeShared<FBoxes>();
	TSharedRef<double> ApproachStartSeconds = MakeShared<double>(0.0);
	RunInPIE(*this, {
		// 실행 중 실패 1: 길이 막힘
		PlaceInSight(TEXT("player"), GetPlayerPawn, 1500.0),
		Wait(0.5),
		// 벽 앞에 막혀 서도 플레이어와 6m보다 멀어야 TooClose가 아니라 PathBlocked로 끝난다.
		BuildWall(Boxes, 1000.0, 800.0, /*bCeiling=*/false),
		Wait(0.2),
		ExecPlan(CastJson(TEXT("P1")) + TEXT(",") + MoveJson(TEXT("CP_1"))),
		// 다가가 보다가 시간이 다 되면 처음 이유로 끝난다(M3.15).
		WaitLog(TEXT("Approach \\d+ started: Target=P1 Reason=PathBlocked"), 2.0),
		Do(TEXT("remember approach start"), [ApproachStartSeconds](FContext& Context) { *ApproachStartSeconds = Context.LastMatchSeconds; }),
		WaitLog(TEXT("Step \\d+/1 finished: Result=PathBlocked"), 11.0),
		Do(TEXT("gave up after about 8s"), [ApproachStartSeconds](FContext& Context)
		{
			const double Elapsed = Context.LastMatchSeconds - *ApproachStartSeconds;
			Context.Test.TestTrue(FString::Printf(TEXT("approached for %.2fs"), Elapsed), Elapsed > 7.0 && Elapsed < 10.0);
			Context.Test.AddInfo(FString::Printf(TEXT("approached for %.2fs"), Elapsed));
		}),
		WaitLog(TEXT("Queue \\d+ finished: Result=Failed Step=1"), 1.0),
		WaitDefending(),
		RemoveWalls(Boxes),
		// 실행 중 실패 2: 어빌리티 발동이 거부됨(종료 콜백이 오지 않는 경로)
		Wait(0.2),
		SetGrenadeBlocked(true),
		ExecPlan(CastJson(TEXT("P1")) + TEXT(",") + MoveJson(TEXT("CP_1"))),
		WaitLog(TEXT("Step \\d+/1 finished: Result=ActivateFailed:Ability\\.\\S+"), 2.0),
		ExpectAimFocusCleared(TEXT("right after ActivateFailed")),
		WaitLog(TEXT("Queue \\d+ finished: Result=Failed Step=1"), 1.0),
		WaitLog(TEXT("Wingman BT restarted"), 1.0),
		SetGrenadeBlocked(false),
		Wait(0.5),
		ExpectNothingThrown(),
		ExpectNoLog(TEXT("/2 started")),
		ExpectDefending(),
		// 실행 전 거절: 이동 중에 넣어도 이동은 계속된다.
		ExecMovePlan({ TEXT("CP_1") }),
		WaitLog(TEXT("Move \\d+ started: Target=CP_1 .*Code=RequestSuccessful"), 5.0),
		WaitMoving(5.0),
		ExecPlan(TEXT("{\"action\":\"CastAbility\",\"abilityId\":\"Dash\",\"targetId\":\"P1\"}")),
		WaitLog(TEXT("Plan rejected: Reason=AbilityNotAllowed:Dash "), 1.0),
		ExecPlan(TEXT("{\"action\":\"CastAbility\",\"abilityId\":\"Grenade\"}")),
		WaitLog(TEXT("Plan rejected: Reason=AbilityNeedsTarget:Grenade "), 1.0),
		ExecPlan(MoveJson(TEXT("P1")) + TEXT(",") + CastJson(TEXT("W1"))),
		WaitLog(TEXT("Plan rejected: Reason=TargetIsSelf:W1 "), 1.0),
		ExpectMoving(),
		// 거절된 계획은 큐를 시작하지도, 하던 큐를 끝내지도 않는다.
		ExpectLogCount(TEXT(" started: Steps="), 3),
		ExpectLogCount(TEXT(" finished: Result=Failed Step=1"), 2),
		ExpectNoLog(TEXT("Result=Replaced")),
	});
	return true;
}

// A6: 조준 중 새 명령이 오면 Replaced로 끝나고 던지지 않는다. 새 이동은 가는 쪽을 본다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIECastReplaceTest, "AgentWingman.PIE.CastReplace",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIECastReplaceTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		PlaceInSight(TEXT("player"), GetPlayerPawn, 1500.0),
		Wait(0.5),
		SetCVar(TEXT("AgentWingman.Debug.AimHoldSeconds"), TEXT("3")),
		ExecPlan(CastJson(TEXT("P1"))),
		WaitLog(TEXT("Aim \\d+ started: Target=P1"), 1.0),
		Wait(0.5),
		ExecMovePlan({ TEXT("CP_1") }),
		WaitLog(TEXT("Queue \\d+ finished: Result=Replaced Step=1"), 1.0),
		WaitLog(TEXT("Step \\d+/1 started: MoveToTarget Target=CP_1"), 1.0),
		ExpectAimFocusCleared(TEXT("right after Replaced")),
		WaitMoving(5.0),
		WaitFacingMove(),
		Wait(3.0),
		ExpectNothingThrown(),
		ExpectNoLog(TEXT("Grenade planned")),
	});
	return true;
}

// A6·A7: 조준 중 동료가 죽으면 WingmanDied로 끝나고 던지지 않는다. BT 복귀를 타지 않는 경로라 포커스를 따로 본다. 리스폰 뒤에는 큐로 다시 던진다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIECastDeathTest, "AgentWingman.PIE.CastDeath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIECastDeathTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<TWeakObjectPtr<APawn>> DeadPawn = MakeShared<TWeakObjectPtr<APawn>>();
	TSharedRef<FGrenadeWatch> Watch = MakeShared<FGrenadeWatch>();
	RunInPIE(*this, {
		SetCVar(TEXT("AgentWingman.Debug.AimHoldSeconds"), TEXT("3")),
		ExecPlan(CastJson(TEXT("P1")) + TEXT(",") + MoveJson(TEXT("CP_1"))),
		WaitLog(TEXT("Aim \\d+ started: Target=P1"), 1.0),
		Wait(0.5),
		Do(TEXT("remember pawn"), [DeadPawn](FContext& Context)
		{
			*DeadPawn = GetWingmanPawn(Context);
			const AAIController* Wingman = Context.FindWingman();
			// 지워졌는지 보려면 먼저 걸려 있어야 한다.
			Context.Test.TestNotNull(TEXT("aim focus is set while aiming"), Wingman ? Wingman->GetFocusActorForPriority(AimFocusPriority) : nullptr);
		}),
		Exec(TEXT("AgentWingman.Debug.KillWingman")),
		WaitLog(TEXT("Step \\d+/1 finished: Result=WingmanDied"), 2.0),
		WaitLog(TEXT("Queue \\d+ finished: Result=WingmanDied Step=1"), 1.0),
		ExpectAimFocusCleared(TEXT("right after death")),
		Until(TEXT("wingman respawn with running BT"), 30.0, [DeadPawn](FContext& Context)
		{
			const APawn* Pawn = GetWingmanPawn(Context);
			return Pawn && Pawn != DeadPawn->Get() && GetRunningTreeName(Context.FindWingman()) == DefenseTreeName;
		}),
		ExpectAimFocusCleared(TEXT("after respawn")),
		ExpectNothingThrown(),
		ExpectNoLog(TEXT("Grenade planned")),
		ExpectNoLog(TEXT("/2 started")),
		// A7
		SetCVar(TEXT("AgentWingman.Debug.AimHoldSeconds"), TEXT("0")),
		Wait(1.0),
		PlaceInSight(TEXT("player"), GetPlayerPawn, 1500.0),
		Wait(0.5),
		ExecPlan(CastJson(TEXT("P1"))),
		WaitLog(TEXT("Grenade launched: "), 2.0),
		WatchGrenade(Watch),
		WaitLog(TEXT("Grenade exploded: "), 1.0),
		ExpectExplodedNear(Watch, GetPlayerPawn),
		ExpectLogCount(TEXT("Result=Success Step=1"), 1),
	});
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// M3.7 상태 표시. 문구 조합은 런타임 모듈의 AgentWingman.Status.*. 여기서는 실제 명령에 따라 바뀌는 순서와, Lyra HUD에 만들어진 위젯의 글자를 본다.
// 크기·위치·화면 가장자리 동작은 사람이 본다.
// Lyra의 인디케이터 캔버스는 화면이 한 번 그려진 뒤에야 위젯을 만든다(SActorCanvas::UpdateCanvas). 그래서 -nullrhi에서는 위젯 대신 상태 로그만 보고,
// 위젯 글자까지 보려면 -nullrhi 대신 -RenderOffscreen으로 AgentWingman.PIE.Status를 돌린다.
// ---------------------------------------------------------------------------------------------------------------------
namespace AgentWingman::PIETests
{
	/** 인디케이터 캔버스가 만든 상태 위젯. 없으면 nullptr. */
	UUserWidget* FindStatusWidget(const FContext& Context)
	{
		for (TObjectIterator<UUserWidget> It; It; ++It)
		{
			if (It->GetClass()->GetName() == TEXT("AIAgentStatusWidget") && It->GetWorld() == Context.GetPlayWorld() && It->GetCachedWidget().IsValid())
			{
				return *It;
			}
		}
		return nullptr;
	}

	FString GetStatusLine(const FContext& Context, const TCHAR* LineName)
	{
		const UUserWidget* Widget = FindStatusWidget(Context);
		const UTextBlock* Line = Widget && Widget->WidgetTree ? Cast<UTextBlock>(Widget->WidgetTree->FindWidget(LineName)) : nullptr;
		return Line && Line->GetVisibility() != ESlateVisibility::Collapsed ? Line->GetText().ToString() : FString();
	}

	bool IsHudPainted() { return !FParse::Param(FCommandLine::Get(), TEXT("nullrhi")); }

	/** 인디케이터가 등록되고, 화면을 그리는 실행이면 위젯도 만들어질 때까지 기다린다. */
	FScriptStep WaitStatusWidget()
	{
		return Until(TEXT("status indicator (and widget when the HUD is painted)"), 15.0, [](FContext& Context)
		{
			const bool bAdded = Context.Log.GetLines().ContainsByPredicate([](const FLogCapture::FLine& Line) { return Line.Text.StartsWith(TEXT("Status indicator added")); });
			return bAdded && (!IsHudPainted() || FindStatusWidget(Context) != nullptr);
		});
	}

	/** 위젯에 실제로 들어간 두 줄. Command가 비면 첫 줄은 숨겨져 있어야 한다. */
	FScriptStep ExpectStatusLines(const FString& Command, const FString& State)
	{
		return Do(TEXT("status widget: ") + State, [Command, State](FContext& Context)
		{
			if (!IsHudPainted())
			{
				FString Last;
				for (const FLogCapture::FLine& Line : Context.Log.GetLines())
				{
					if (Line.Text.StartsWith(TEXT("Status shown: ")))
					{
						Last = Line.Text;
					}
				}
				Context.Test.TestEqual(TEXT("last status (no HUD painting, widget not checked)"), Last, FString::Printf(TEXT("Status shown: \"%s\" | %s"), *Command, *State));
				return;
			}
			Context.Test.TestEqual(TEXT("status command line"), GetStatusLine(Context, TEXT("CommandLine")), Command.IsEmpty() ? FString() : FString::Printf(TEXT("\"%s\""), *Command));
			Context.Test.TestEqual(TEXT("status state line"), GetStatusLine(Context, TEXT("StateLine")), State);
		});
	}

	FScriptStep WaitStatus(const FString& Command, const FString& State, double TimeoutSeconds)
	{
		return WaitLog(FString::Printf(TEXT("^Status shown: \"%s\" \\| %s$"), *Command, *State), TimeoutSeconds);
	}
}

// 명령 하나의 처음부터 끝까지: 대기 -> 조준 -> 이동 -> 지키기(큐가 끝나도 남음). 투척 하나짜리는 완료를 잠깐 보인 뒤 대기로 돌아간다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEStatusFlowTest, "AgentWingman.PIE.StatusFlow",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEStatusFlowTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		WaitStatusWidget(),
		ExpectStatusLines(FString(), TEXT("대기 중")),
		PlaceInSight(TEXT("player"), GetPlayerPawn, 1500.0),
		Wait(0.5),
		ExecPlan(CastJson(TEXT("P1")) + TEXT(",") + MoveJson(TEXT("CP_1")) + TEXT(",{\"action\":\"HoldPosition\"}")),
		WaitStatus(TEXT("시험 계획"), TEXT("수류탄 조준: P1 \\(1/3\\)"), 1.0),
		WaitStatus(TEXT("시험 계획"), TEXT("이동 중: CP_1 \\(2/3\\)"), 2.0),
		ExpectStatusLines(TEXT("시험 계획"), TEXT("이동 중: CP_1 (2/3)")),
		WaitStatus(TEXT("시험 계획"), TEXT("지키는 중 \\(3/3\\)"), 35.0),
		WaitLog(TEXT("Queue \\d+ finished: Result=Success Step=3"), 1.0),
		Wait(4.0),
		ExpectStatusLines(TEXT("시험 계획"), TEXT("지키는 중")),
		// 완료 표시
		PlaceInSight(TEXT("player"), GetPlayerPawn, 1500.0),
		Wait(0.5),
		ExecPlan(CastJson(TEXT("P1"))),
		WaitStatus(TEXT("시험 계획"), TEXT("완료"), 2.0),
		WaitStatus(FString(), TEXT("대기 중"), 5.0),
		ExpectStatusLines(FString(), TEXT("대기 중")),
	});
	return true;
}

// 실패: 거절은 하던 일을 바꾸지 않고 잠깐만 가린다. 큐가 실패하면 이유를 보인 뒤 대기로 돌아간다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEStatusProblemTest, "AgentWingman.PIE.StatusProblem",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEStatusProblemTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		WaitStatusWidget(),
		// 자리를 지키는 동안 거절: 6초 뒤 "지키는 중"이 돌아온다(이동은 6초 안에 끝날 수 있어 쓰지 않는다).
		ExecPlan(TEXT("{\"action\":\"HoldPosition\"}")),
		WaitStatus(TEXT("시험 계획"), TEXT("지키는 중"), 2.0),
		ExecPlan(TEXT("{\"action\":\"CastAbility\",\"abilityId\":\"Dash\",\"targetId\":\"P1\"}")),
		WaitStatus(TEXT("시험 계획"), TEXT("실패: 쓸 수 없는 능력"), 1.0),
		ExpectStatusLines(TEXT("시험 계획"), TEXT("실패: 쓸 수 없는 능력")),
		Wait(4.0),
		ExpectStatusLines(TEXT("시험 계획"), TEXT("실패: 쓸 수 없는 능력")),
		WaitStatus(TEXT("시험 계획"), TEXT("지키는 중"), 4.0),
		// 큐 실패
		SetCVar(TEXT("AgentWingman.Debug.StepMaxSeconds"), TEXT("1")),
		ExecMovePlan({ TEXT("CP_3") }),
		WaitStatus(TEXT("시험 계획"), TEXT("이동 중: CP_3"), 1.0),
		WaitStatus(TEXT("시험 계획"), TEXT("실패: 시간 초과"), 3.0),
		WaitStatus(FString(), TEXT("대기 중"), 8.0),
		ExpectStatusLines(FString(), TEXT("대기 중")),
	});
	return true;
}

// 응답 대기: 하던 일을 함께 보이고, 답이 오면 지워진다. 녹화 당시 지연을 재현해 LLM 없이 본다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEStatusThinkingTest, "AgentWingman.PIE.StatusThinking",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEStatusThinkingTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		WaitStatusWidget(),
		SetCVar(TEXT("AgentWingman.Replay.Delay"), TEXT("1")),
		ExecPlan(TEXT("{\"action\":\"HoldPosition\"}")),
		WaitStatus(TEXT("시험 계획"), TEXT("지키는 중"), 2.0),
		Exec(TEXT("AgentWingman.Command 안녕?")),
		WaitStatus(TEXT("안녕\\?"), TEXT("생각 중\\.\\.\\. \\(지키는 중\\)"), 1.0),
		ExpectStatusLines(TEXT("안녕?"), TEXT("생각 중... (지키는 중)")),
		WaitLog(TEXT("^Status shown: "), 30.0),
		Do(TEXT("thinking is over"), [](FContext& Context)
		{
			const FString State = IsHudPainted() ? GetStatusLine(Context, TEXT("StateLine")) : Context.Log.GetLines()[Context.Cursor - 1].Text;
			Context.Test.AddInfo(TEXT("after the answer: ") + State);
			Context.Test.TestFalse(TEXT("still thinking"), State.IsEmpty() || State.Contains(TEXT("생각 중")));
		}),
		// 녹화가 없는 명령: 바로 실패
		Exec(TEXT("AgentWingman.Command no such recording for this")),
		WaitStatus(TEXT("no such recording for th\\.\\.\\."), TEXT("실패: 저장된 답 없음"), 2.0),
	});
	return true;
}

// 사망: 큐 유무와 관계없이 쓰러짐. 리스폰하면 대기로 돌아가고, 새 폰을 따라가 다시 표시된다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEStatusDeathTest, "AgentWingman.PIE.StatusDeath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEStatusDeathTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		WaitStatusWidget(),
		ExecMovePlan({ TEXT("CP_1") }),
		WaitMoving(5.0),
		Exec(TEXT("AgentWingman.Debug.KillWingman")),
		WaitLog(TEXT("Queue \\d+ finished: Result=WingmanDied"), 2.0),
		WaitStatus(FString(), TEXT("쓰러짐"), 2.0),
		ExpectStatusLines(FString(), TEXT("쓰러짐")),
		WaitStatus(FString(), TEXT("대기 중"), 30.0),
		// 큐가 없을 때의 사망
		Until(TEXT("respawned with defense BT"), 15.0, [](FContext& Context) { return GetRunningTreeName(Context.FindWingman()) == DefenseTreeName; }),
		Exec(TEXT("AgentWingman.Debug.KillWingman")),
		WaitStatus(FString(), TEXT("쓰러짐"), 2.0),
		WaitStatus(FString(), TEXT("대기 중"), 30.0),
		Until(TEXT("respawned again"), 15.0, [](FContext& Context) { return GetRunningTreeName(Context.FindWingman()) == DefenseTreeName; }),
		ExecMovePlan({ TEXT("CP_1") }),
		WaitStatus(TEXT("시험 계획"), TEXT("이동 중: CP_1"), 2.0),
		ExpectStatusLines(TEXT("시험 계획"), TEXT("이동 중: CP_1")),
	});
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// M3.5 규칙 명령과 클라우드 측정
// ---------------------------------------------------------------------------------------------------------------------

// F1·F3: 거점 이동과 멈춤이 공급자 없이 실행된다. Provider를 Local로 두어, 규칙이 공급자를 부르면 로그로 드러나게 한다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIERuleStopTest, "AgentWingman.PIE.RuleStop",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIERuleStopTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		WaitStatusWidget(),
		SetCVar(TEXT("AgentWingman.Provider"), TEXT("Local")),
		Exec(TEXT("AgentWingman.Command 2번 거점으로 가")),
		WaitLog(TEXT("Request 1 done: Provider=Rule Result=Plan Steps=1"), 1.0),
		WaitLog(TEXT("Step 1/1 started: MoveToTarget Target=CP_2"), 1.0),
		WaitMoving(5.0),
		Wait(0.5),
		Exec(TEXT("AgentWingman.Command 멈춰")),
		WaitLog(TEXT("Request 2 done: Provider=Rule Result=Plan Steps=1"), 1.0),
		WaitLog(TEXT("Queue 1 finished: Result=Replaced Step=1"), 1.0),
		WaitLog(TEXT("Step 2/1 started: HoldPosition Target=\\(here\\)"), 1.0),
		WaitLog(TEXT("Step 2/1 finished: Result=Holding"), 1.0),
		WaitDefending(),
		ExpectStatusLines(TEXT("멈춰"), TEXT("지키는 중")),
		Wait(0.5), // 관성으로 미끄러지는 시간
		ExpectStaysFor(10.0),
		ExpectDefending(),
		ExpectNoLog(TEXT("Provider selected")),
		ExpectNoLog(TEXT("Provider=Local")),
	});
	return true;
}

// "여기 지켜": 플레이어가 있는 곳으로 와서 지킨다. 갈 수 없으면 지키기를 시작하지 않고 실패한다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIERuleHoldHereTest, "AgentWingman.PIE.RuleHoldHere",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIERuleHoldHereTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		Exec(TEXT("AgentWingman.Command 1번 거점으로 가")),
		WaitLog(TEXT("Queue 1 finished: Result=Success Step=1"), 35.0),
		Exec(TEXT("AgentWingman.Command 여기 지켜")),
		WaitLog(TEXT("Request 2 done: Provider=Rule"), 1.0),
		WaitLog(TEXT("Step 2/1 started: HoldPosition Target=P1"), 1.0),
		WaitMoving(5.0),
		WaitLog(TEXT("Step 2/1 finished: Result=Holding"), 35.0),
		Do(TEXT("near player"), [](FContext& Context)
		{
			const APawn* Wingman = GetWingmanPawn(Context);
			const APawn* Player = GetPlayerPawn(Context);
			const double Distance = Wingman && Player ? FVector::Dist2D(Wingman->GetActorLocation(), Player->GetActorLocation()) : -1.0;
			Context.Test.TestTrue(FString::Printf(TEXT("holding near the player (%.0fcm)"), Distance), Distance >= 0.0 && Distance < 400.0);
		}),
		WaitDefending(),
		ExpectDefending(),
		Do(TEXT("lift player"), [](FContext& Context)
		{
			ACharacter* Player = Cast<ACharacter>(GetPlayerPawn(Context));
			if (!Player)
			{
				Context.Fail(TEXT("player pawn is not a character"));
				return;
			}
			Player->GetCharacterMovement()->SetMovementMode(MOVE_Flying);
			Player->SetActorLocation(Player->GetActorLocation() + FVector(0.0, 0.0, 3000.0), false, nullptr, ETeleportType::TeleportPhysics);
		}),
		Exec(TEXT("AgentWingman.Command 여기 지켜")),
		WaitLog(TEXT("Step 3/1 finished: Result=Failed:Unreachable"), 5.0),
		WaitLog(TEXT("Queue 3 finished: Result=Failed Step=1"), 1.0),
		WaitDefending(),
		ExpectDefending(),
	});
	return true;
}

// 응답을 기다리는 중 "멈춰": 앞 명령을 버리고, 늦게 온 답은 처리하지 않는다. 동료가 죽어 있어 멈춤이 시작되지 못해도 같다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIERuleStopPendingTest, "AgentWingman.PIE.RuleStopPending",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIERuleStopPendingTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		WaitStatusWidget(),
		// 녹화 당시 지연(약 7.7초)을 재현한다.
		SetCVar(TEXT("AgentWingman.Replay.Delay"), TEXT("1")),
		Exec(TEXT("AgentWingman.Command 안녕?")),
		WaitStatus(TEXT("안녕\\?"), TEXT("생각 중\\.\\.\\."), 1.0),
		Exec(TEXT("AgentWingman.Command 멈춰")),
		WaitLog(TEXT("Request 1 cancelled"), 1.0),
		WaitLog(TEXT("Step 2/1 finished: Result=Holding"), 1.0),
		ExpectStatusLines(TEXT("멈춰"), TEXT("지키는 중")),
		WaitLog(TEXT("Request 1 discarded: late response"), 15.0),
		ExpectNoLog(TEXT("Request 1 done")),
		ExpectStatusLines(TEXT("멈춰"), TEXT("지키는 중")),
		// 사망 중
		Exec(TEXT("AgentWingman.Command 안녕?")),
		Exec(TEXT("AgentWingman.Debug.KillWingman")),
		WaitStatus(FString(), TEXT("쓰러짐"), 2.0),
		Exec(TEXT("AgentWingman.Command 멈춰")),
		WaitLog(TEXT("Request 3 cancelled"), 1.0),
		WaitLog(TEXT("Plan not executed: Reason=(WingmanDead|NoWingmanPawn) \\(Request 4\\)"), 1.0),
		WaitLog(TEXT("Request 3 discarded: late response"), 15.0),
		ExpectNoLog(TEXT("Request 3 done")),
	});
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// M3.6 명령 출처, 자동 방어 표시, 복합 명령 재생
// ---------------------------------------------------------------------------------------------------------------------
namespace AgentWingman::PIETests
{
	/** 고정 녹화(Tests/Recordings)가 있는 복합 명령. 녹화는 [Cast E1, Move CP_1, 시간 없는 Hold]인 응답만 쓴다. */
	const TCHAR* const CompoundCommand = TEXT("적한테 수류탄 던지고 1번 거점으로 가서 지켜");
	/** 머리 위에는 24자까지 보인다. */
	const TCHAR* const CompoundShown = TEXT("적한테 수류탄 던지고 1번 거점으로 가서 지\\.\\.\\.");
	const TCHAR* const RecordedSource = TEXT("^\\[저장된 답 · \\w+\\]$");

	/** 지금 보이는 출처. Pattern이 비면 출처가 없어야 한다. */
	FScriptStep ExpectSource(const FString& Pattern)
	{
		return Do(TEXT("status source: ") + Pattern, [Pattern](FContext& Context)
		{
			FString Source;
			if (IsHudPainted())
			{
				Source = GetStatusLine(Context, TEXT("SourceLine"));
			}
			else
			{
				const FString Prefix = TEXT("Status source: ");
				for (const FLogCapture::FLine& Line : Context.Log.GetLines())
				{
					if (Line.Text.StartsWith(Prefix))
					{
						Source = Line.Text.Mid(Prefix.Len()).Replace(TEXT("(none)"), TEXT(""));
					}
				}
			}
			const bool bMatches = Pattern.IsEmpty() ? Source.IsEmpty() : FRegexMatcher(FRegexPattern(Pattern), Source).FindNext();
			Context.Test.TestTrue(FString::Printf(TEXT("source \"%s\" matches \"%s\""), *Source, *Pattern), bMatches);
			Context.Test.AddInfo(TEXT("source shown: ") + (Source.IsEmpty() ? FString(TEXT("(none)")) : Source));
		});
	}

	FScriptStep MakeEnemyImmune()
	{
		return Do(TEXT("make enemy immune"), [](FContext& Context)
		{
			UAbilitySystemComponent* AbilitySystem = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(GetEnemyPawn(Context));
			if (!AbilitySystem)
			{
				Context.Fail(TEXT("condition not met: enemy has no ability system (not a verdict)"));
				return;
			}
			AbilitySystem->AddLooseGameplayTag(FGameplayTag::RequestGameplayTag(TEXT("Gameplay.DamageImmunity")));
		});
	}

	/** 적을 놓고 동료를 그쪽으로 돌린다. PlaceInSight는 등 뒤까지 고를 수 있는데, 방어 중인 동료는 좌우 90도 밖의 적을 보지 못한다. */
	FScriptStep FaceEnemy()
	{
		return Do(TEXT("face the enemy"), [](FContext& Context)
		{
			APawn* Wingman = GetWingmanPawn(Context);
			const APawn* Enemy = GetEnemyPawn(Context);
			if (!Wingman || !Enemy)
			{
				Context.Fail(TEXT("condition not met: pawn is gone (not a verdict)"));
				return;
			}
			Context.Test.AddInfo(FString::Printf(TEXT("yaw error before turning: %.1f"), GetYawErrorTo(Context, Enemy)));
			const FRotator Toward(0.0, (Enemy->GetActorLocation() - Wingman->GetActorLocation()).Rotation().Yaw, 0.0);
			Wingman->SetActorRotation(Toward, ETeleportType::TeleportPhysics);
			Wingman->GetController()->SetControlRotation(Toward);
		});
	}

	/** 멈춘 적을 시야 밖 높은 곳으로 보낸다. PlaceInSight로 다시 내려놓는다. */
	FScriptStep HideEnemy()
	{
		return Do(TEXT("hide enemy"), [](FContext& Context)
		{
			ACharacter* Enemy = Cast<ACharacter>(GetEnemyPawn(Context));
			if (!Enemy)
			{
				Context.Fail(TEXT("condition not met: enemy is gone (not a verdict)"));
				return;
			}
			Enemy->GetCharacterMovement()->SetMovementMode(MOVE_Flying);
			Enemy->GetCharacterMovement()->StopMovementImmediately();
			Enemy->SetActorLocation(Enemy->GetActorLocation() + FVector(0.0, 0.0, 20000.0), false, nullptr, ETeleportType::TeleportPhysics);
		});
	}

	FScriptStep ExecCompound()
	{
		return Exec(FString(TEXT("AgentWingman.Command ")) + CompoundCommand);
	}
}

// C6: 화면에 보이는 명령의 출처가 붙고, 새 명령이 오면 바뀌고, 앞 명령의 것이 남지 않는다. LLM은 AllowCloud=0이라 요청이 나가지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEStatusSourceTest, "AgentWingman.PIE.StatusSource",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEStatusSourceTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		WaitStatusWidget(),
		ExpectSource(FString()),
		SetCVar(TEXT("AgentWingman.Replay.PluginOnly"), TEXT("1")),
		SetCVar(TEXT("AgentWingman.Replay.Delay"), TEXT("1")),
		Exec(TEXT("AgentWingman.Command 멈춰")),
		WaitStatus(TEXT("멈춰"), TEXT("지키는 중"), 1.0),
		ExpectSource(TEXT("^\\[규칙\\]$")),
		// 하던 일이 있는 채로 응답을 기다리면 기다리는 명령의 출처가 보인다.
		Exec(TEXT("AgentWingman.Command 안녕?")),
		WaitStatus(TEXT("안녕\\?"), TEXT("생각 중\\.\\.\\. \\(지키는 중\\)"), 1.0),
		ExpectSource(TEXT("^\\[저장된 답\\]$")),
		// 답(글)이 오면 하던 명령과 그 출처로 돌아간다.
		WaitStatus(TEXT("멈춰"), TEXT("지키는 중"), 15.0),
		ExpectSource(TEXT("^\\[규칙\\]$")),
		// 이동 중에 기다릴 때와 새 명령으로 바뀔 때
		ExecMovePlan({ TEXT("CP_3") }),
		WaitStatus(TEXT("시험 계획"), TEXT("이동 중: CP_3"), 1.0),
		ExpectSource(TEXT("^\\[시험\\]$")),
		Exec(TEXT("AgentWingman.Command 안녕?")),
		WaitStatus(TEXT("안녕\\?"), TEXT("생각 중\\.\\.\\. \\(이동 중: CP_3\\)"), 1.0),
		ExpectSource(TEXT("^\\[저장된 답\\]$")),
		Exec(TEXT("AgentWingman.Command 멈춰")),
		WaitStatus(TEXT("멈춰"), TEXT("지키는 중"), 1.0),
		ExpectSource(TEXT("^\\[규칙\\]$")),
		// 실패·거절
		Exec(TEXT("AgentWingman.Command no such recording for this")),
		WaitStatus(TEXT("no such recording for th\\.\\.\\."), TEXT("실패: 저장된 답 없음"), 1.0),
		ExpectSource(TEXT("^\\[저장된 답\\]$")),
		ExecPlan(TEXT("{\"action\":\"MoveToTarget\",\"targetId\":\"E9\"}")),
		WaitStatus(TEXT("시험 계획"), TEXT("실패: 모르는 대상"), 1.0),
		ExpectSource(TEXT("^\\[시험\\]$")),
		WaitLog(TEXT("Request \\d+ discarded: late response"), 15.0), // 앞 공급자가 끝나야 다음 공급자로 바뀐다
		SetCVar(TEXT("AgentWingman.AllowCloud"), TEXT("0")),
		SetCVar(TEXT("AgentWingman.Provider"), TEXT("Gemini")),
		Exec(TEXT("AgentWingman.Command 엄폐해")),
		WaitLog(TEXT("Request \\d+ failed: Provider=Gemini Reason=CloudBlocked"), 1.0),
		WaitStatus(TEXT("엄폐해"), TEXT("실패: 외부 전송 꺼짐"), 1.0),
		Wait(0.5),
		ExpectSource(TEXT("^\\[LLM · Gemini\\]$")),
		// 실패 표시가 끝나면 하던 명령의 출처로 돌아간다.
		WaitStatus(TEXT("멈춰"), TEXT("지키는 중"), 8.0),
		ExpectSource(TEXT("^\\[규칙\\]$")),
		SetCVar(TEXT("AgentWingman.ShowSource"), TEXT("0")),
		Wait(1.0),
		ExpectSource(FString()),
		ExpectStatusLines(TEXT("멈춰"), TEXT("지키는 중")),
		SetCVar(TEXT("AgentWingman.ShowSource"), TEXT("1")),
		Wait(1.0),
		ExpectSource(TEXT("^\\[규칙\\]$")),
		Exec(TEXT("AgentWingman.Debug.KillWingman")),
		WaitStatus(FString(), TEXT("쓰러짐"), 2.0),
		ExpectSource(FString()),
		WaitStatus(FString(), TEXT("대기 중"), 30.0),
		ExpectSource(FString()),
	});
	return true;
}

// C8: 명령 없이 적을 상대하면 게임 AI의 자동 방어로 보이고, 적이 없어지면 사라진다. 지키는 중이면 명령의 출처를 유지한다. 이동 중에도 보인다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEStatusEngagedTest, "AgentWingman.PIE.StatusEngaged",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEStatusEngagedTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FPIEOptions Options;
	Options.NumBots = 1;
	Options.bBotsAttack = true;

	TArray<FScriptStep> Steps = StopEnemyAndMakeContext();
	Steps.Insert(WaitStatusWidget(), 0);
	Steps.Append({
		MakeEnemyImmune(),
		HideEnemy(),
		Wait(3.0), // 스폰 직후의 교전 표시와 지각 기억이 지나게 한다
		ExpectStatusLines(FString(), TEXT("대기 중")),
		ExpectSource(FString()),
		PlaceInSight(TEXT("enemy"), GetEnemyPawn, 1000.0),
		FaceEnemy(),
		WaitStatus(FString(), TEXT("자동 방어: 교전 중"), 10.0),
		ExpectSource(TEXT("^\\[게임 AI\\]$")),
		Wait(3.0),
		ExpectStatusLines(FString(), TEXT("자동 방어: 교전 중")), // 재장전·감지 틈에도 깜빡이지 않는다
		HideEnemy(),
		WaitStatus(FString(), TEXT("대기 중"), 10.0),
		ExpectSource(FString()),
		Exec(TEXT("AgentWingman.Command 멈춰")),
		WaitStatus(TEXT("멈춰"), TEXT("지키는 중"), 1.0),
		Wait(1.5),
		PlaceInSight(TEXT("enemy"), GetEnemyPawn, 1000.0),
		FaceEnemy(),
		WaitStatus(TEXT("멈춰"), TEXT("지키는 중, 교전 중"), 10.0),
		ExpectSource(TEXT("^\\[규칙\\]$")),
		ExecMovePlan({ TEXT("CP_1") }),
		WaitStatus(TEXT("시험 계획"), TEXT("이동 중: CP_1, 교전 중"), 0.5), // 이동하면서도 싸운다(M3.11)
		HideEnemy(),
		WaitStatus(TEXT("시험 계획"), TEXT("이동 중: CP_1"), 4.0),
		ExpectStatusLines(TEXT("시험 계획"), TEXT("이동 중: CP_1")),
	});
	RunInPIE(*this, MoveTemp(Steps), Options);
	return true;
}

// C8: 표적은 있지만 사격이 막혀 있으면 싸우는 중이 아니다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEStatusNotFiringTest, "AgentWingman.PIE.StatusNotFiring",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEStatusNotFiringTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FPIEOptions Options;
	Options.NumBots = 1;
	Options.bBotsAttack = false;

	TArray<FScriptStep> Steps = StopEnemyAndMakeContext();
	Steps.Append({
		PlaceInSight(TEXT("enemy"), GetEnemyPawn, 1000.0),
		FaceEnemy(),
		Until(TEXT("wingman has the enemy as its target"), 10.0, [](FContext& Context)
		{
			const UBlackboardComponent* Blackboard = Context.FindWingman() ? Context.FindWingman()->GetBlackboardComponent() : nullptr;
			return Blackboard && Blackboard->GetValueAsObject(TEXT("TargetEnemy")) == GetEnemyPawn(Context);
		}),
		Wait(3.0),
		ExpectNoLog(TEXT("교전 중")),
	});
	RunInPIE(*this, MoveTemp(Steps), Options);
	return true;
}

namespace AgentWingman::PIETests
{
	/** 녹화한 복합 명령을 재생해 투척 -> 이동 -> 지키기를 본다. SetName이 비면 기본 폴더의 고정 자료. Command가 비면 콘솔로 명령한다. */
	bool RunCompoundReplay(FAutomationTestBase& Test, const FString& SetName, TArray<FScriptStep> Command = {})
	{
		FPIEOptions Options;
		Options.NumBots = 1;
		Options.bBotsAttack = false;

		const FString SourcePattern = SetName.IsEmpty() ? FString(RecordedSource) : FString::Printf(TEXT("^\\[저장된 답 · %s\\]$"), *SetName);
		TArray<FScriptStep> Steps = StopEnemyAndMakeContext();
		Steps.Append({
			SetCVar(TEXT("AgentWingman.Replay.PluginOnly"), TEXT("1")),
			SetCVar(TEXT("AgentWingman.Replay.Set"), SetName),
			PlaceInSight(TEXT("enemy"), GetEnemyPawn, 1200.0),
			Wait(0.5),
		});
		if (Command.IsEmpty())
		{
			Command.Add(ExecCompound());
		}
		Steps.Append(MoveTemp(Command));
		Steps.Append({
			WaitLog((SetName.IsEmpty() ? FString(TEXT("Replay cmd_\\w+: Request \\d+ Source=Plugin ")) : FString(TEXT("Replay cmd_\\w+: Request \\d+ Source=Plugin/")) + SetName + TEXT(" ")), 1.0),
			WaitLog(TEXT("Request \\d+ done: Provider=Mock Result=Plan Steps=3"), 2.0),
			WaitLog(TEXT("Step \\d+/1 started: CastAbility Target=E1 Ability=Grenade"), 1.0),
			WaitLog(TEXT("Grenade launched: "), 3.0),
			WaitLog(TEXT("Step \\d+/1 finished: Result=Success"), 1.0),
			WaitLog(TEXT("Step \\d+/2 started: MoveToTarget Target=CP_1"), 1.0),
			ExpectSource(SourcePattern),
			WaitLog(TEXT("Step \\d+/2 finished: Result=(Success|AlreadyAtGoal)"), 35.0),
			WaitLog(TEXT("Step \\d+/3 finished: Result=Holding"), 2.0),
			WaitLog(TEXT("Queue \\d+ finished: Result=Success Step=3"), 1.0),
			WaitDefending(),
			ExpectDefending(),
			ExpectSource(SourcePattern),
			ExpectNoLog(TEXT("Replay context mismatch")),
		});
		RunInPIE(Test, MoveTemp(Steps), Options);
		return true;
	}
}

// C2: 녹화한 복합 명령을 재생하면 투척 -> 이동 -> 지키기가 차례로 실행된다. LLM은 부르지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIECompoundReplayTest, "AgentWingman.PIE.CompoundReplay",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIECompoundReplayTest::RunTest(const FString& Parameters)
{
	return AgentWingman::PIETests::RunCompoundReplay(*this, FString());
}

// M3.9 V3: vLLM이 실제로 낸 응답(측정 때 받은 본문)을 재생해도 같은 순서로 실행된다. 서버는 부르지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEVllmReplayTest, "AgentWingman.PIE.VllmReplay",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEVllmReplayTest::RunTest(const FString& Parameters)
{
	return AgentWingman::PIETests::RunCompoundReplay(*this, TEXT("vLLM"));
}

// C2: 녹화 때와 적 수가 달라도 E1이 있으면 경고만 내고 실행한다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIECompoundTwoEnemiesTest, "AgentWingman.PIE.CompoundTwoEnemies",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIECompoundTwoEnemiesTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FPIEOptions Options;
	Options.NumBots = 3;
	Options.bBotsAttack = false;

	RunInPIE(*this, {
		SetCVar(TEXT("AgentWingman.Replay.PluginOnly"), TEXT("1")),
		Until(TEXT("enemy pawn"), 30.0, [](FContext& Context) { return GetEnemyPawn(Context) != nullptr; }),
		Wait(3.0),
		ExecCompound(),
		WaitLog(TEXT("Context \\d+: .* E1 E2.* Hash="), 1.0),
		WaitLog(TEXT("Replay context mismatch: "), 1.0),
		WaitLog(TEXT("Queue \\d+ started: Steps=3"), 2.0),
		WaitLog(TEXT("Step \\d+/1 started: CastAbility Target=E1 Ability=Grenade"), 1.0),
	}, Options);
	return true;
}

// C2: 적이 없으면 계획 전체를 거절하고 하던 일은 이어진다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIECompoundNoEnemyTest, "AgentWingman.PIE.CompoundNoEnemy",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIECompoundNoEnemyTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		SetCVar(TEXT("AgentWingman.Replay.PluginOnly"), TEXT("1")),
		Exec(TEXT("AgentWingman.Command 3번 거점으로 가")),
		WaitMoving(5.0),
		ExecCompound(),
		WaitLog(TEXT("Plan rejected: Reason=UnknownTarget:E1"), 2.0),
		WaitStatus(CompoundShown, TEXT("실패: 모르는 대상"), 1.0),
		ExpectSource(RecordedSource),
		ExpectMoving(),
		WaitLog(TEXT("Step 1/1 finished: Result=Success"), 35.0),
		ExpectNoLog(TEXT("CastAbility Target=E1")),
	});
	return true;
}

// C3: 복합 명령의 투척이 쿨다운으로 실패하면 이동하지 않고 방어로 돌아가고, 이유가 화면에 뜬다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIECompoundCooldownTest, "AgentWingman.PIE.CompoundCooldown",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIECompoundCooldownTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FPIEOptions Options;
	Options.NumBots = 1;
	Options.bBotsAttack = false;

	TArray<FScriptStep> Steps = StopEnemyAndMakeContext();
	Steps.Append({
		SetCVar(TEXT("AgentWingman.Replay.PluginOnly"), TEXT("1")),
		MakeEnemyImmune(), // 적이 죽으면 쿨다운이 아니라 UnknownTarget:E1이 된다
		PlaceInSight(TEXT("enemy"), GetEnemyPawn, 1200.0),
		Wait(0.5),
		ExecCompound(),
		WaitLog(TEXT("Step \\d+/1 finished: Result=Success"), 4.0),
		WaitLog(TEXT("Step \\d+/2 started: MoveToTarget Target=CP_1"), 1.0),
		ExecCompound(),
		WaitLog(TEXT("Queue \\d+ finished: Result=Replaced Step=2"), 2.0),
		WaitLog(TEXT("Step \\d+/1 finished: Result=Cooldown\\("), 1.0),
		WaitLog(TEXT("Queue \\d+ finished: Result=Failed Step=1"), 1.0),
		WaitStatus(CompoundShown, TEXT("실패: 수류탄 준비 중"), 1.0),
		ExpectSource(RecordedSource),
		Wait(0.7), // 관성과 BT 복귀
		ExpectDefending(),
		ExpectStaysFor(3.0),
		ExpectLogCount(TEXT("/2 started"), 1), // 첫 명령의 이동뿐
	});
	RunInPIE(*this, MoveTemp(Steps), Options);
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// M3.8 계속 따라다니기(FollowTarget)와 말하지 않은 지키기 시간
// ---------------------------------------------------------------------------------------------------------------------
namespace AgentWingman::PIETests
{
	const TCHAR* const FollowP1 = TEXT("{\"action\":\"FollowTarget\",\"targetId\":\"P1\"}");

	FScriptStep PlacePlayer(double DistanceCm) { return PlaceInSight(TEXT("player"), GetPlayerPawn, DistanceCm); }

	/** 동료와 플레이어 사이가 다시 출발하는 거리(500cm) 안이어야 한다. */
	FScriptStep ExpectNearPlayer()
	{
		return Do(TEXT("near player"), [](FContext& Context)
		{
			const APawn* Wingman = GetWingmanPawn(Context);
			const APawn* Player = GetPlayerPawn(Context);
			const double Distance = Wingman && Player ? FVector::Dist(Wingman->GetActorLocation(), Player->GetActorLocation()) : -1.0;
			Context.Test.TestTrue(FString::Printf(TEXT("near the player (%.0fcm)"), Distance), Distance >= 0.0 && Distance <= 510.0);
		});
	}

	/** 멀어지면 출발하고, 다 오면 선다. 방어 BT는 내내 돈다. */
	TArray<FScriptStep> ExpectFollowsOnce()
	{
		return {
			WaitLog(TEXT("Follow \\d+ moving: Distance="), 2.0),
			WaitMoving(5.0),
			ExpectDefending(), // 이동 중에도 돈다(M3.11)
			WaitLog(TEXT("Follow \\d+ standing: Distance="), 20.0),
			WaitDefending(),
			ExpectNearPlayer(),
			ExpectDefending(),
		};
	}

	FScriptStep LiftPlayer()
	{
		return Do(TEXT("lift player"), [](FContext& Context)
		{
			ACharacter* Player = Cast<ACharacter>(GetPlayerPawn(Context));
			if (!Player)
			{
				Context.Fail(TEXT("player pawn is not a character"));
				return;
			}
			Player->GetCharacterMovement()->SetMovementMode(MOVE_Flying);
			Player->GetCharacterMovement()->StopMovementImmediately();
			Player->SetActorLocation(Player->GetActorLocation() + FVector(0.0, 0.0, 3000.0), false, nullptr, ETeleportType::TeleportPhysics);
		});
	}
}

// T1: 가까우면 서 있고, 두 번 멀어지면 두 번 따라간다. 스스로 끝나지 않고 최대 시간(Debug.StepMaxSeconds)에도 걸리지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEFollowTest, "AgentWingman.PIE.Follow",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEFollowTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TArray<FScriptStep> Steps = {
		WaitStatusWidget(),
		PlacePlayer(350.0),
		Wait(0.5),
		SetCVar(TEXT("AgentWingman.Debug.StepMaxSeconds"), TEXT("1")),
		Exec(TEXT("AgentWingman.Command 따라다녀")),
		WaitLog(TEXT("Step 1/1 started: FollowTarget Target=P1"), 1.0),
		WaitLog(TEXT("Follow 1 standing: Distance="), 1.0),
		WaitDefending(),
		ExpectStatusLines(TEXT("따라다녀"), TEXT("따라가는 중")),
		ExpectStaysFor(4.0),
		ExpectDefending(),
		ExpectNoLog(TEXT("Follow 1 moving")),
		PlacePlayer(1500.0),
	};
	Steps.Append(ExpectFollowsOnce());
	Steps.Append({
		ExpectStatusLines(TEXT("따라다녀"), TEXT("따라가는 중")),
		Wait(0.5), // 관성
		ExpectStaysFor(3.0),
		PlacePlayer(1500.0),
	});
	Steps.Append(ExpectFollowsOnce());
	Steps.Append({
		ExpectLogCount(TEXT("Follow 1 moving"), 2),
		ExpectNoLog(TEXT("Step 1/1 finished")),
		ExpectNoLog(TEXT("Queue 1 finished")),
	});
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// T2: 이동 중 "멈춰"와 서 있을 때의 새 명령이 따라가기를 끝낸다. 그 뒤에는 플레이어가 멀어져도 따라가지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEFollowReplaceTest, "AgentWingman.PIE.FollowReplace",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEFollowReplaceTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		WaitStatusWidget(),
		PlacePlayer(2000.0),
		Exec(TEXT("AgentWingman.Command follow me")),
		WaitLog(TEXT("Follow 1 moving: Distance="), 1.0),
		WaitMoving(5.0),
		Exec(TEXT("AgentWingman.Command 멈춰")),
		WaitLog(TEXT("Step 1/1 finished: Result=Replaced"), 1.0),
		WaitLog(TEXT("Queue 1 finished: Result=Replaced Step=1"), 1.0),
		WaitLog(TEXT("Step 2/1 finished: Result=Holding"), 1.0),
		WaitDefending(),
		ExpectStatusLines(TEXT("멈춰"), TEXT("지키는 중")),
		Wait(0.5),
		PlacePlayer(1500.0),
		ExpectStaysFor(4.0),
		ExpectLogCount(TEXT("Follow 1 "), 2), // target, moving
		// 서 있을 때의 새 명령
		PlacePlayer(350.0),
		Wait(0.3),
		Exec(TEXT("AgentWingman.Command 따라다녀")),
		WaitLog(TEXT("Follow 3 standing: Distance="), 1.0),
		WaitDefending(),
		Exec(TEXT("AgentWingman.Command 1번 거점으로 가")),
		WaitLog(TEXT("Queue 3 finished: Result=Replaced Step=1"), 1.0),
		LiftPlayer(), // 좁은 길에서는 서 있는 플레이어의 몸에 막혀 Failed:Blocked가 난다(이 시험이 볼 것이 아님)
		WaitLog(TEXT("Queue 4 finished: Result=Success Step=1"), 35.0),
		WaitDefending(),
		Wait(0.5),
		ExpectStaysFor(3.0),
		ExpectNoLog(TEXT("Follow 3 moving")),
	});
	return true;
}

// T3·T7: 할 수 없는 따라가기는 거절하고, 하던 따라가기는 거절·응답 대기에도 이어진다. 거절 이유는 섰다 가도 지워지지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEFollowKeepsTest, "AgentWingman.PIE.FollowKeeps",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEFollowKeepsTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TArray<FScriptStep> Steps = {
		WaitStatusWidget(),
		SetCVar(TEXT("AgentWingman.Replay.PluginOnly"), TEXT("1")),
		SetCVar(TEXT("AgentWingman.Replay.Delay"), TEXT("1")),
		PlacePlayer(350.0),
		Exec(TEXT("AgentWingman.Command 따라다녀")),
		WaitLog(TEXT("Follow 1 standing: Distance="), 1.0),
		ExecPlan(TEXT("{\"action\":\"FollowTarget\",\"targetId\":\"CP_1\"}")),
		WaitLog(TEXT("Plan rejected: Reason=FollowNeedsPlayer:CP_1 \\(Request 2\\)"), 1.0),
		ExecPlan(FString(FollowP1) + TEXT(",") + MoveCP1),
		WaitLog(TEXT("Plan rejected: Reason=FollowNotLast:steps\\[0\\] \\(Request 3\\)"), 1.0),
		WaitStatus(TEXT("시험 계획"), TEXT("실패: 따라가기는 마지막에만 됨"), 1.0),
		PlacePlayer(1500.0),
	};
	Steps.Append(ExpectFollowsOnce());
	Steps.Append({
		ExpectStatusLines(TEXT("시험 계획"), TEXT("실패: 따라가기는 마지막에만 됨")), // 출발·도착이 지우지 않았다
		WaitStatus(TEXT("따라다녀"), TEXT("따라가는 중"), 8.0),
		// 응답을 기다리는 중
		Exec(TEXT("AgentWingman.Command 안녕?")),
		WaitStatus(TEXT("안녕\\?"), TEXT("생각 중\\.\\.\\. \\(따라가는 중\\)"), 1.0),
		PlacePlayer(1500.0),
	});
	Steps.Append(ExpectFollowsOnce());
	Steps.Append({
		WaitStatus(TEXT("따라다녀"), TEXT("따라가는 중"), 20.0),
		ExpectNoLog(TEXT("Queue 1 finished")),
	});
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// T4: 닿을 수 없는 곳으로 가면 서서 방어하며 기다리고, 돌아오면 다시 따라간다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEFollowBlockedTest, "AgentWingman.PIE.FollowBlocked",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEFollowBlockedTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TArray<FScriptStep> Steps = {
		WaitStatusWidget(),
		PlacePlayer(350.0),
		Exec(TEXT("AgentWingman.Command 따라다녀")),
		WaitLog(TEXT("Follow 1 standing: Distance="), 1.0),
		WaitDefending(),
		LiftPlayer(),
		WaitLog(TEXT("Follow 1 blocked: Reason="), 2.0),
		ExpectStaysFor(4.0),
		ExpectDefending(),
		ExpectNoLog(TEXT("Wingman BT stopped")), // 갈 수 없는 동안 껐다 켜지 않는다
		ExpectStatusLines(TEXT("따라다녀"), TEXT("따라가는 중")),
		PlacePlayer(1500.0),
	};
	Steps.Append(ExpectFollowsOnce());
	Steps.Add(ExpectNoLog(TEXT("Queue 1 finished")));
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// 따라가던 중 플레이어가 죽으면 서서 기다리고, 리스폰하면 새 폰을 따라간다. 죽어 있는 동안의 명령은 거절된다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEFollowRespawnTest, "AgentWingman.PIE.FollowRespawn",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEFollowRespawnTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TArray<FScriptStep> Steps = {
		PlacePlayer(2000.0),
		Exec(TEXT("AgentWingman.Command 따라다녀")),
		WaitLog(TEXT("Follow 1 target: Actor="), 1.0),
		WaitMoving(5.0),
		Exec(TEXT("AgentWingman.Debug.KillTarget P1")),
		WaitLog(TEXT("Follow 1 waiting for respawn"), 1.0),
		WaitDefending(),
		ExpectDefending(),
		Exec(TEXT("AgentWingman.Command 따라다녀")),
		WaitLog(TEXT("Plan rejected: Reason=(UnknownTarget|TargetInvalid):P1 \\(Request 2\\)"), 1.0),
		WaitLog(TEXT("Follow 1 target: Actor="), 30.0),
		WaitLog(TEXT("Follow 1 standing: Distance="), 40.0),
		ExpectNearPlayer(),
		Wait(0.5),
		PlacePlayer(1500.0),
	};
	Steps.Append(ExpectFollowsOnce());
	Steps.Add(ExpectNoLog(TEXT("Queue 1 finished")));
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// 앞 단계를 하는 동안 플레이어가 죽어도 따라가기 단계는 시작되고, 리스폰을 기다려 따라간다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEFollowAfterStepTest, "AgentWingman.PIE.FollowAfterStep",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEFollowAfterStepTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		WaitStatusWidget(),
		ExecPlan(FString(MoveCP1) + TEXT(",") + FollowP1),
		WaitLog(TEXT("Move 1 started: Target=CP_1 .*Code=RequestSuccessful"), 2.0),
		WaitMoving(5.0),
		Exec(TEXT("AgentWingman.Debug.KillTarget P1")),
		WaitLog(TEXT("Step 1/1 finished: Result=(Success|AlreadyAtGoal)"), 35.0),
		WaitLog(TEXT("Step 1/2 started: FollowTarget Target=P1"), 1.0),
		WaitStatus(TEXT("시험 계획"), TEXT("따라가는 중 \\(2/2\\)"), 1.0),
		WaitLog(TEXT("Follow 1 target: Actor="), 30.0),
		WaitLog(TEXT("Follow 1 standing: Distance="), 40.0),
		ExpectNearPlayer(),
		ExpectNoLog(TEXT("TargetLost")),
		ExpectNoLog(TEXT("Queue 1 finished")),
	});
	return true;
}

// 서서 적과 싸우다가도 플레이어가 멀어지면 따라간다. 이동하면서 쏘는지는 PIE.MoveFight.Follow가 본다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEFollowFightTest, "AgentWingman.PIE.FollowFight",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEFollowFightTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FPIEOptions Options;
	Options.NumBots = 1;
	Options.bBotsAttack = true;

	TArray<FScriptStep> Steps = StopEnemyAndMakeContext();
	Steps.Insert(WaitStatusWidget(), 0);
	Steps.Append({
		MakeEnemyImmune(),
		HideEnemy(),
		Wait(3.0), // 지각 기억이 지나게 한다
		PlacePlayer(300.0),
		Wait(0.3),
		Exec(TEXT("AgentWingman.Command 따라다녀")),
		WaitLog(TEXT("Follow \\d+ standing: Distance="), 1.0),
		WaitDefending(),
		PlaceInSight(TEXT("enemy"), GetEnemyPawn, 1000.0),
		FaceEnemy(),
		WaitStatus(TEXT("따라다녀"), TEXT("따라가는 중, 교전 중"), 10.0),
		ExpectSource(TEXT("^\\[규칙\\]$")),
		PlacePlayer(1500.0),
		WaitLog(TEXT("Follow \\d+ moving: Distance="), 1.0),
		WaitMoving(5.0),
		ExpectDefending(),
		HideEnemy(),
		WaitLog(TEXT("Follow \\d+ standing: Distance="), 20.0),
		WaitDefending(),
		ExpectNearPlayer(),
		ExpectNoLog(TEXT("Queue 2 finished")),
	});
	RunInPIE(*this, MoveTemp(Steps), Options);
	return true;
}

// 동료가 이동 중이나 서 있을 때 죽으면 따라가기가 끝나고, 리스폰 자리를 지킨다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEFollowDeathTest, "AgentWingman.PIE.FollowDeath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEFollowDeathTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		WaitStatusWidget(),
		PlacePlayer(2000.0),
		Exec(TEXT("AgentWingman.Command 따라다녀")),
		WaitMoving(5.0),
		Exec(TEXT("AgentWingman.Debug.KillWingman")),
		WaitLog(TEXT("Queue 1 finished: Result=WingmanDied Step=1"), 2.0),
		WaitStatus(FString(), TEXT("쓰러짐"), 2.0),
		WaitLog(TEXT("Wingman BT: BT_AgentWingman_Defend"), 30.0),
		Wait(1.0),
		PlacePlayer(1500.0),
		ExpectStaysFor(4.0),
		ExpectDefending(),
		// 서 있을 때
		PlacePlayer(350.0),
		Wait(0.3),
		Exec(TEXT("AgentWingman.Command 따라다녀")),
		WaitLog(TEXT("Follow 2 standing: Distance="), 1.0),
		WaitDefending(),
		Exec(TEXT("AgentWingman.Debug.KillWingman")),
		WaitLog(TEXT("Queue 2 finished: Result=WingmanDied Step=1"), 2.0),
		WaitLog(TEXT("Wingman BT: BT_AgentWingman_Defend"), 30.0),
		Wait(1.0),
		PlacePlayer(1500.0),
		ExpectStaysFor(4.0),
		ExpectDefending(),
		ExpectNoLog(TEXT("Follow 2 moving")),
		ExpectLogCount(TEXT("Follow 1 moving"), 1),
	});
	return true;
}

// 이동이 밖에서 끊기면(텔레포트 등) 1초쯤 뒤 다시 출발한다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEFollowInterruptedTest, "AgentWingman.PIE.FollowInterrupted",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEFollowInterruptedTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<double> StoppedAt = MakeShared<double>(0.0);

	RunInPIE(*this, {
		PlacePlayer(2500.0),
		Exec(TEXT("AgentWingman.Command 따라다녀")),
		WaitLog(TEXT("Follow 1 moving: Distance="), 1.0),
		WaitMoving(5.0),
		Do(TEXT("stop the move from outside"), [](FContext& Context) { Context.FindWingman()->StopMovement(); }),
		WaitLog(TEXT("Follow 1 interrupted: Result=Failed:Aborted"), 1.0),
		RememberTime(StoppedAt),
		WaitLog(TEXT("Follow 1 moving: Distance="), 3.0),
		ExpectElapsed(StoppedAt, 0.8, 1.8),
		WaitLog(TEXT("Follow 1 standing: Distance="), 20.0),
		ExpectNearPlayer(),
		ExpectNoLog(TEXT("Queue 1 finished")),
	});
	return true;
}

// 따라가는 중 PIE를 끝내면 Cancelled로 닫힌다(크래시·ensure는 자동화가 오류로 잡는다).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEEndWhileFollowingTest, "AgentWingman.PIE.EndWhileFollowing",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEEndWhileFollowingTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		PlacePlayer(2000.0),
		Exec(TEXT("AgentWingman.Command 따라다녀")),
		WaitMoving(5.0),
		Do(TEXT("end PIE"), [](FContext&) { GEditor->RequestEndPlayMap(); }),
		WaitLog(TEXT("Queue 1 finished: Result=Cancelled Step=1"), 10.0),
		Until(TEXT("PIE world gone"), 20.0, [](FContext& Context) { return Context.GetPlayWorld() == nullptr; }),
	});
	return true;
}

// T8: 모델이 마지막 지키기에 말하지 않은 시간을 붙인 응답(재생)을 시간 없이 실행한다. 명령에 시간이 있으면 그대로 둔다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEUnspokenHoldTest, "AgentWingman.PIE.UnspokenHold",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEUnspokenHoldTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	// 이 시험만 쓰는 문장이다. 녹화 ID는 문장으로 정해지므로, 먼저 한 번 실패시켜 로그에서 ID를 얻어 Saved에 만들고 끝나면 지운다.
	TArray<FScriptStep> Steps;
	auto AddCase = [&Steps](const FString& Command, const FString& ExpectFinish)
	{
		TSharedRef<FString> Path = MakeShared<FString>();
		Steps.Add(Exec(TEXT("AgentWingman.Command ") + Command));
		Steps.Add(WaitLog(TEXT("Request \\d+ failed: Provider=Mock Reason=NoRecording.*cmd_\\w+"), 1.0));
		Steps.Add(Do(TEXT("write recording"), [Path](FContext& Context)
		{
			const FString Line = Context.Log.GetLines()[Context.Cursor - 1].Text;
			FRegexMatcher Matcher(FRegexPattern(TEXT("(cmd_\\w+)")), Line);
			if (!Matcher.FindNext())
			{
				Context.Fail(TEXT("no scenario id in: ") + Line);
				return;
			}
			const FString Id = Matcher.GetCaptureGroup(1);
			*Path = FPaths::ProjectSavedDir() / TEXT("AgentWingman") / TEXT("Recordings") / Id + TEXT(".json");
			const FString Json = FString::Printf(TEXT("{\"format\":1,\"scenarioId\":\"%s\",\"wireFormat\":\"ChatCompletions\",\"httpStatus\":200,\"responseBody\":%s}"), *Id,
				TEXT("\"{\\\"choices\\\":[{\\\"message\\\":{\\\"role\\\":\\\"assistant\\\",\\\"tool_calls\\\":[{\\\"id\\\":\\\"1\\\",\\\"type\\\":\\\"function\\\",\\\"function\\\":{\\\"name\\\":\\\"submit_plan\\\",\\\"arguments\\\":\\\"{\\\\\\\"reply\\\\\\\":\\\\\\\"2초 동안 지킬게.\\\\\\\",\\\\\\\"steps\\\\\\\":[{\\\\\\\"action\\\\\\\":\\\\\\\"HoldPosition\\\\\\\",\\\\\\\"durationSeconds\\\\\\\":2}]}\\\"}}]},\\\"finish_reason\\\":\\\"tool_calls\\\"}]}\""));
			if (!FFileHelper::SaveStringToFile(Json, **Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
			{
				Context.Fail(TEXT("cannot write ") + *Path);
			}
		}));
		Steps.Add(Exec(TEXT("AgentWingman.Command ") + Command));
		Steps.Add(Do(TEXT("delete recording"), [Path](FContext&) { IFileManager::Get().Delete(**Path); })); // 재생은 시작할 때 파일을 다 읽는다
		Steps.Add(WaitLog(TEXT("Request \\d+ done: Provider=Mock Result=Plan Steps=1"), 2.0));
		Steps.Add(WaitLog(ExpectFinish, 4.0));
	};
	AddCase(TEXT("AgentWingman 자동 시험 문장: 그 자리를 지켜"), TEXT("Step \\d+/1 finished: Result=Holding"));
	Steps.Add(ExpectLogCount(TEXT("Plan adjusted: dropped unspoken hold duration 2.0s from steps[0]"), 1));
	Steps.Add(ExpectNoLog(TEXT(" holding: Seconds=")));
	AddCase(TEXT("AgentWingman 자동 시험 문장: 그 자리를 2초 지켜"), TEXT("Step \\d+/1 finished: Result=Success"));
	Steps.Add(ExpectLogCount(TEXT("Plan adjusted"), 1));
	Steps.Add(ExpectLogCount(TEXT(" holding: Seconds=2.00"), 1));
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// F4 측정. 외부 API를 실제로 부르므로 명령줄에 -AgentWingmanMeasure=<Gemini|Claude|OpenAI>가 있을 때만 돈다(없으면 건너뜀).
// 한 번에 명령 5개. 적이 없으면 경기가 약 2분 16초에 끝나서 두 회차를 PIE 두 번으로 나눈다. 채점은 로그의 "Request n plan"과 "Context n json"으로 한다.
namespace AgentWingman::PIETests
{
	/** 응답 하나를 기다린다. HTTP·연결·키 오류면 남은 호출을 하지 않고, 시간 초과는 두 번 연속일 때 멈춘다. */
	FScriptStep WaitMeasuredAnswer(TSharedRef<int32> TimeoutsInRow, double MaxSeconds = 40.0)
	{
		return { TEXT("measured answer"), [TimeoutsInRow](FContext& Context)
		{
			const TArray<FLogCapture::FLine> Lines = Context.Log.GetLines();
			for (; Context.Cursor < Lines.Num(); ++Context.Cursor)
			{
				const FString& Text = Lines[Context.Cursor].Text;
				if (FRegexMatcher(FRegexPattern(TEXT("^Request \\d+ (done|failed): ")), Text).FindNext())
				{
					++Context.Cursor;
					Context.Test.AddInfo(TEXT("measured: ") + Text);
					const bool bTimedOut = Text.Contains(TEXT("Reason=TimedOut"));
					*TimeoutsInRow = bTimedOut ? *TimeoutsInRow + 1 : 0;
					const bool bAnswered = Text.Contains(TEXT(" done: ")) || Text.Contains(TEXT("Reason=ParseFailed"));
					if ((!bAnswered && !bTimedOut) || *TimeoutsInRow >= 2)
					{
						Context.Fail(TEXT("measurement stopped, no more requests: ") + Text);
					}
					return true;
				}
			}
			return false;
		}, MaxSeconds };
	}

	bool RunMeasure(FAutomationTestBase& Test)
	{
		FString Provider;
		if (!FParse::Value(FCommandLine::Get(), TEXT("AgentWingmanMeasure="), Provider))
		{
			Test.AddInfo(TEXT("SKIPPED: no -AgentWingmanMeasure=<provider>, no request was sent"));
			return true;
		}
		if (Provider != TEXT("Gemini") && Provider != TEXT("Claude") && Provider != TEXT("OpenAI"))
		{
			Test.AddError(TEXT("unknown provider for measurement: ") + Provider);
			return false;
		}

		TArray<FScriptStep> Steps;
		Steps.Add(SetCVar(TEXT("AgentWingman.Record"), TEXT("0")));
		Steps.Add(SetCVar(TEXT("AgentWingman.Provider"), Provider));
		// -AgentWingmanMeasureDryRun: 클라우드 차단을 켠 채 돌려, 요청 없이 멈추는지 본다.
		Steps.Add(SetCVar(TEXT("AgentWingman.AllowCloud"), FParse::Param(FCommandLine::Get(), TEXT("AgentWingmanMeasureDryRun")) ? TEXT("0") : TEXT("1")));

		TSharedRef<int32> TimeoutsInRow = MakeShared<int32>(0);
		const TCHAR* const Commands[] = {
			TEXT("2번 거점으로 가서 거기를 지켜"),
			TEXT("1번 거점에 갔다가 나한테 돌아와"),
			TEXT("여기서 10초만 기다렸다가 3번 거점으로 가"),
			TEXT("go to point 3, hold it for 10 seconds, then come back to me"),
			TEXT("제일 가까운 거점으로 가"),
		};
		for (const TCHAR* Command : Commands)
		{
			Steps.Add(Exec(FString(TEXT("AgentWingman.Command ")) + Command));
			Steps.Add(WaitMeasuredAnswer(TimeoutsInRow));
			// 무료 등급의 분당 한도를 피한다.
			Steps.Add(Wait(6.0));
		}
		RunInPIE(Test, MoveTemp(Steps));
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentMeasureRound1Test, "AgentWingman.Measure.Round1",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAIAgentMeasureRound1Test::RunTest(const FString& Parameters) { return AgentWingman::PIETests::RunMeasure(*this); }

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentMeasureRound2Test, "AgentWingman.Measure.Round2",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAIAgentMeasureRound2Test::RunTest(const FString& Parameters) { return AgentWingman::PIETests::RunMeasure(*this); }

// M3.6 C4: 로컬 모델의 복합 명령. -AgentWingmanMeasureCompound=Local이 있을 때만 돈다. 회차마다 문장 3개를 보내고 응답을 녹화해 따로 모아 둔다
// (녹화 파일 이름은 문장으로만 정해져 다음 회차가 덮어쓴다). 채점은 로그의 "Request n plan"으로 한다.
namespace AgentWingman::PIETests
{
	/** FirstLine 뒤에 녹화된 파일을 Saved/AgentWingman/MeasureCompound로 복사한다. 이번 명령이 시간 초과로 녹화를 남기지 않았으면 앞 명령의 것을 복사하지 않는다. */
	FScriptStep KeepLastRecording(int32 Round, TSharedRef<int32> FirstLine)
	{
		return Do(TEXT("keep recording"), [Round, FirstLine](FContext& Context)
		{
			FString Path;
			const TArray<FLogCapture::FLine> Lines = Context.Log.GetLines();
			for (int32 Index = *FirstLine; Index < Lines.Num(); ++Index)
			{
				const FLogCapture::FLine& Line = Lines[Index];
				FString Rest;
				if (Line.Text.StartsWith(TEXT("Recorded ")) && Line.Text.Split(TEXT(" -> "), nullptr, &Rest))
				{
					Rest.Split(TEXT(" (Request "), &Path, nullptr);
				}
			}
			const FString Target = FPaths::ProjectSavedDir() / TEXT("AgentWingman") / TEXT("MeasureCompound")
				/ FString::Printf(TEXT("%s_r%d_%s"), *FDateTime::Now().ToString(TEXT("%H%M%S")), Round, *FPaths::GetCleanFilename(Path));
			if (Path.IsEmpty() || IFileManager::Get().Copy(*Target, *Path) != COPY_OK)
			{
				Context.Test.AddWarning(TEXT("recording not kept: ") + Path);
			}
		});
	}

	bool RunCompoundMeasure(FAutomationTestBase& Test, int32 Round)
	{
		FString Provider;
		if (!FParse::Value(FCommandLine::Get(), TEXT("AgentWingmanMeasureCompound="), Provider))
		{
			Test.AddInfo(TEXT("SKIPPED: no -AgentWingmanMeasureCompound=Local, no request was sent"));
			return true;
		}
		if (Provider != TEXT("Local"))
		{
			Test.AddError(TEXT("compound measurement is local only: ") + Provider);
			return false;
		}

		FPIEOptions Options;
		Options.NumBots = 1;
		Options.bBotsAttack = false;

		TArray<FScriptStep> Steps;
		Steps.Add(SetCVar(TEXT("AgentWingman.Record"), TEXT("1")));
		Steps.Add(SetCVar(TEXT("AgentWingman.Provider"), Provider));
		TSharedRef<int32> TimeoutsInRow = MakeShared<int32>(0);
		for (const TCHAR* Command : { CompoundCommand, TEXT("1번 거점으로 가서 적한테 수류탄 던지고 나한테 돌아와"),
			TEXT("throw a grenade at the enemy, then go to point 2 and hold it") })
		{
			// 앞 명령의 수류탄에 적이 죽었으면 리스폰을 기다린다. 컨텍스트에 E1이 있어야 채점할 수 있다.
			Steps.Add(Until(TEXT("enemy and wingman alive"), 30.0, [](FContext& Context)
			{
				return GetPawnHealth(GetEnemyPawn(Context)) > 0.f && GetPawnHealth(GetWingmanPawn(Context)) > 0.f;
			}));
			Steps.Add(Wait(1.0));
			TSharedRef<int32> FirstLine = MakeShared<int32>(0);
			Steps.Add(Do(TEXT("remember log position"), [FirstLine](FContext& Context) { *FirstLine = Context.Log.GetLines().Num(); }));
			Steps.Add(Exec(FString(TEXT("AgentWingman.Command ")) + Command));
			Steps.Add(WaitLog(TEXT("Context \\d+: .* E1 Hash="), 1.0));
			Steps.Add(WaitMeasuredAnswer(TimeoutsInRow, 130.0));
			Steps.Add(KeepLastRecording(Round, FirstLine));
			Steps.Add(Wait(3.0));
		}
		RunInPIE(Test, MoveTemp(Steps), Options);
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentMeasureCompound1Test, "AgentWingman.Measure.Compound1",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAIAgentMeasureCompound1Test::RunTest(const FString& Parameters) { return AgentWingman::PIETests::RunCompoundMeasure(*this, 1); }

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentMeasureCompound2Test, "AgentWingman.Measure.Compound2",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAIAgentMeasureCompound2Test::RunTest(const FString& Parameters) { return AgentWingman::PIETests::RunCompoundMeasure(*this, 2); }

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentMeasureCompound3Test, "AgentWingman.Measure.Compound3",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAIAgentMeasureCompound3Test::RunTest(const FString& Parameters) { return AgentWingman::PIETests::RunCompoundMeasure(*this, 3); }

// M3.8 측정: 따라다니기, 말하지 않은 지키기 시간, 앞 세션 명령의 회귀. -AgentWingmanMeasureM38=<Gemini|Claude|OpenAI|vLLMColab|Local>이 있을 때만 돈다(모두 합쳐 30회, Local이 아니면 외부 API를 부른다).
// 규칙을 끄고 보낸다. 복합 명령은 큐가 끝날 때까지 실행을 본다. 채점은 로그의 "Request n plan"·"Plan adjusted"·"Queue n finished"로 한다.
namespace AgentWingman::PIETests
{
	struct FMeasuredCommand
	{
		const TCHAR* Text;
		int32 Count;
	};

	/** 응답 뒤 큐가 끝나거나 실행되지 않을 때까지 기다린다. 끝나지 않아도 나머지 호출은 계속한다(판정은 로그로). */
	FScriptStep WaitMeasuredQueue(double MaxSeconds)
	{
		TSharedRef<double> EndSeconds = MakeShared<double>(0.0);
		return { TEXT("measured queue"), [EndSeconds, MaxSeconds](FContext& Context)
		{
			const double Now = FPlatformTime::Seconds();
			if (*EndSeconds == 0.0)
			{
				*EndSeconds = Now + MaxSeconds;
				// 답이 계획이 아니면 큐가 없다.
				if (!Context.Log.GetLines()[Context.Cursor - 1].Text.Contains(TEXT("Result=Plan")))
				{
					return true;
				}
			}
			const TArray<FLogCapture::FLine> Lines = Context.Log.GetLines();
			for (; Context.Cursor < Lines.Num(); ++Context.Cursor)
			{
				if (FRegexMatcher(FRegexPattern(TEXT("^(Queue \\d+ finished|Plan rejected|Plan not executed|Plan has no steps)")), Lines[Context.Cursor].Text).FindNext())
				{
					Context.Test.AddInfo(TEXT("measured: ") + Lines[Context.Cursor].Text);
					++Context.Cursor;
					return true;
				}
			}
			if (Now >= *EndSeconds)
			{
				Context.Test.AddInfo(TEXT("measured: queue did not finish in time"));
				return true;
			}
			return false;
		}, MaxSeconds + 5.0 };
	}

	bool RunM38Measure(FAutomationTestBase& Test, const TArray<FMeasuredCommand>& Commands, bool bWithEnemy, bool bRunQueue)
	{
		FString Provider;
		if (!FParse::Value(FCommandLine::Get(), TEXT("AgentWingmanMeasureM38="), Provider))
		{
			Test.AddInfo(TEXT("SKIPPED: no -AgentWingmanMeasureM38=<provider>, no request was sent"));
			return true;
		}
		const bool bLocal = Provider == TEXT("Local");
		// vLLMColab: 직접 띄운 vLLM에 잠깐 붙일 때 쓰는 이 PC만의 프로필(Saved 설정). 저장소의 ini에는 없다.
		const bool bColab = Provider == TEXT("vLLMColab");
		if (!bLocal && Provider != TEXT("Gemini") && Provider != TEXT("Claude") && Provider != TEXT("OpenAI") && !bColab)
		{
			Test.AddError(TEXT("unknown provider for measurement: ") + Provider);
			return false;
		}

		FPIEOptions Options;
		Options.NumBots = bWithEnemy ? 1 : 0;
		Options.bBotsAttack = false;

		TArray<FScriptStep> Steps;
		if (bWithEnemy)
		{
			Steps.Append(StopEnemyAndMakeContext());
			Steps.Add(MakeEnemyImmune());
		}
		TSharedRef<FVector> Home = MakeShared<FVector>(FVector::ZeroVector);
		Steps.Append({
			Do(TEXT("remember the wingman's place"), [Home](FContext& Context)
			{
				const APawn* Wingman = GetWingmanPawn(Context);
				*Home = Wingman ? Wingman->GetActorLocation() : FVector::ZeroVector;
			}),
			SetCVar(TEXT("AgentWingman.Rules"), TEXT("0")),
			SetCVar(TEXT("AgentWingman.Record"), TEXT("1")),
			SetCVar(TEXT("AgentWingman.Provider"), Provider),
			// -AgentWingmanMeasureDryRun: 클라우드 차단을 켠 채 돌려, 요청 없이 멈추는지 본다. Local은 밖으로 나갈 일이 없어 늘 막아 둔다.
			SetCVar(TEXT("AgentWingman.AllowCloud"), bLocal || FParse::Param(FCommandLine::Get(), TEXT("AgentWingmanMeasureDryRun")) ? TEXT("0") : TEXT("1")),
		});
		// -AgentWingmanMeasureSkip=<n>: 묶음이 준비 단계에서 멈췄을 때, 이미 보낸 앞의 n번은 건너뛰고 나머지만 보낸다.
		int32 SkipCount = 0;
		FParse::Value(FCommandLine::Get(), TEXT("AgentWingmanMeasureSkip="), SkipCount);
		TSharedRef<int32> TimeoutsInRow = MakeShared<int32>(0);
		for (const FMeasuredCommand& Command : Commands)
		{
			for (int32 Round = 1; Round <= Command.Count; ++Round)
			{
				if (SkipCount-- > 0)
				{
					continue;
				}
				if (bWithEnemy)
				{
					Steps.Add(Do(TEXT("wingman back to its place"), [Home](FContext& Context)
					{
						if (APawn* Wingman = GetWingmanPawn(Context))
						{
							Wingman->SetActorLocation(*Home, false, nullptr, ETeleportType::TeleportPhysics);
						}
					}));
					Steps.Add(Wait(0.3));
					Steps.Add(PlaceInSight(TEXT("enemy"), GetEnemyPawn, 1700.0));
					Steps.Add(Wait(0.7));
				}
				TSharedRef<int32> FirstLine = MakeShared<int32>(0);
				// 준비 단계의 "Request 1 done"을 이 명령의 답으로 세지 않게 커서도 옮긴다.
				Steps.Add(Do(TEXT("remember log position"), [FirstLine](FContext& Context) { *FirstLine = Context.Cursor = Context.Log.GetLines().Num(); }));
				Steps.Add(Exec(FString(TEXT("AgentWingman.Command ")) + Command.Text));
				Steps.Add(WaitMeasuredAnswer(TimeoutsInRow, bLocal ? 130.0 : bColab ? 70.0 : 40.0)); // 프로필의 제한 시간은 Local 120초, vLLMColab 60초
				Steps.Add(KeepLastRecording(Round, FirstLine));
				if (bRunQueue)
				{
					Steps.Add(WaitMeasuredQueue(45.0));
				}
				// 무료 등급의 분당 한도와 수류탄 쿨다운(5초).
				Steps.Add(Wait(6.0));
			}
		}
		RunInPIE(Test, MoveTemp(Steps), Options);
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentMeasureM38FollowTest, "AgentWingman.Measure.M38.Follow",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAIAgentMeasureM38FollowTest::RunTest(const FString& Parameters)
{
	return AgentWingman::PIETests::RunM38Measure(*this, { { TEXT("나를 따라다녀"), 5 }, { TEXT("이쪽으로 좀 와 줘"), 2 } }, true, false);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentMeasureM38CompoundTest, "AgentWingman.Measure.M38.Compound",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAIAgentMeasureM38CompoundTest::RunTest(const FString& Parameters)
{
	return AgentWingman::PIETests::RunM38Measure(*this, { { AgentWingman::PIETests::CompoundCommand, 5 } }, true, true);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentMeasureM38HoldTest, "AgentWingman.Measure.M38.Hold",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAIAgentMeasureM38HoldTest::RunTest(const FString& Parameters)
{
	return AgentWingman::PIETests::RunM38Measure(*this, { { TEXT("1번 거점으로 가서 20초 동안 지켜"), 2 }, { TEXT("1번 거점에서 10초 지키고 나한테 돌아와"), 2 } }, true, false);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentMeasureM38EarlierTest, "AgentWingman.Measure.M38.Earlier",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAIAgentMeasureM38EarlierTest::RunTest(const FString& Parameters)
{
	return AgentWingman::PIETests::RunM38Measure(*this, { { TEXT("1번 거점으로 가서 적한테 수류탄 던지고 나한테 돌아와"), 2 },
		{ TEXT("throw a grenade at the enemy, then go to point 2 and hold it"), 2 },
		{ TEXT("2번 거점으로 가서 거기를 지켜"), 2 }, { TEXT("1번 거점에 갔다가 나한테 돌아와"), 2 }, { TEXT("여기서 10초만 기다렸다가 3번 거점으로 가"), 2 },
		{ TEXT("go to point 3, hold it for 10 seconds, then come back to me"), 2 }, { TEXT("제일 가까운 거점으로 가"), 2 } }, true, false);
}

// ---------------------------------------------------------------------------------------------------------------------
// M3.10 동료 색. 런타임 로그가 아니라 폰 메시의 재질 값(TeamColor)을 직접 읽어 판정한다. 화면에서 어떻게 보이는지는 사람이 본다.
// ---------------------------------------------------------------------------------------------------------------------
namespace AgentWingman::PIETests
{
	// Lyra TeamDA_*의 TeamColor(태그 속성).
	const FLinearColor TeamRed(0.925f, 0.034f, 0.022f);
	const FLinearColor TeamBlue(0.055f, 0.36f, 0.969f);
	const FLinearColor TeamGreen(0.021f, 0.88f, 0.047f);

	/** 폰과 외형 부품의 재질에서 읽은 TeamColor 전부. */
	TArray<FLinearColor> ReadTeamColors(const APawn* Pawn)
	{
		TArray<FLinearColor> Colors;
		if (Pawn)
		{
			TInlineComponentArray<UMeshComponent*> Meshes;
			Pawn->GetComponents(Meshes, true);
			for (const UMeshComponent* Mesh : Meshes)
			{
				for (int32 Index = 0; Index < Mesh->GetNumMaterials(); ++Index)
				{
					const UMaterialInterface* Material = Mesh->GetMaterial(Index);
					FLinearColor Color;
					if (Material && Material->GetVectorParameterValue(FName(TEXT("TeamColor")), Color))
					{
						Colors.Add(Color);
					}
				}
			}
		}
		return Colors;
	}

	/** 색이 있는 재질이 하나 이상이고 모두 이 색인지. */
	bool HasTeamColor(const APawn* Pawn, const FLinearColor& Expected)
	{
		const TArray<FLinearColor> Colors = ReadTeamColors(Pawn);
		return Colors.Num() > 0 && !Colors.ContainsByPredicate([&Expected](const FLinearColor& Color) { return !FVector(Color).Equals(FVector(Expected), 0.01); });
	}

	FScriptStep WaitTeamColor(const FString& Label, TFunction<APawn*(const FContext&)> GetPawn, const FLinearColor& Expected, double TimeoutSeconds)
	{
		return Until(Label, TimeoutSeconds, [Label, GetPawn, Expected](FContext& Context)
		{
			if (!HasTeamColor(GetPawn(Context), Expected))
			{
				return false;
			}
			const TArray<FLinearColor> Colors = ReadTeamColors(GetPawn(Context));
			Context.Test.AddInfo(FString::Printf(TEXT("%s: %s (%d materials)"), *Label, *Colors[0].ToString(), Colors.Num()));
			return true;
		});
	}

	int32 CountLog(const FContext& Context, const FString& Text)
	{
		int32 Count = 0;
		for (const FLogCapture::FLine& Line : Context.Log.GetLines())
		{
			Count += Line.Text.Contains(Text, ESearchCase::CaseSensitive) ? 1 : 0;
		}
		return Count;
	}

	/** Seconds 동안 색을 다시 입힌 로그가 늘지 않아야 한다(매 프레임 되풀이하지 않는지). */
	TArray<FScriptStep> ExpectTintSettled(double Seconds)
	{
		TSharedRef<int32> Before = MakeShared<int32>(0);
		return {
			Do(TEXT("count tint logs"), [Before](FContext& Context) { *Before = CountLog(Context, TEXT("Wingman tint applied")); }),
			Wait(Seconds),
			Do(TEXT("tint settled"), [Before](FContext& Context)
			{
				Context.Test.TestEqual(TEXT("tint log count"), CountLog(Context, TEXT("Wingman tint applied")), *Before);
			}),
		};
	}
}

// K1·K4: 동료만 초록이고 플레이어는 빨강, 적은 파랑이다. 팀은 그대로다. 한 번 입힌 뒤에는 되풀이하지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIETintTest, "AgentWingman.PIE.Tint",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIETintTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FPIEOptions Options;
	Options.NumBots = 1;
	Options.bBotsAttack = false;

	TArray<FScriptStep> Steps = {
		WaitTeamColor(TEXT("wingman is green"), GetWingmanPawn, TeamGreen, 15.0),
		WaitTeamColor(TEXT("player is red"), GetPlayerPawn, TeamRed, 15.0),
		WaitTeamColor(TEXT("enemy is blue"), GetEnemyPawn, TeamBlue, 15.0),
		Do(TEXT("teams unchanged"), [](FContext& Context)
		{
			const ULyraTeamSubsystem* Teams = Context.GetPlayWorld()->GetSubsystem<ULyraTeamSubsystem>();
			Context.Test.TestTrue(TEXT("wingman is on the player's team"),
				Teams && Teams->CompareTeams(GetWingmanPawn(Context), GetPlayerPawn(Context)) == ELyraTeamComparison::OnSameTeam);
			Context.Test.TestTrue(TEXT("enemy is on another team"),
				Teams && Teams->CompareTeams(GetWingmanPawn(Context), GetEnemyPawn(Context)) == ELyraTeamComparison::DifferentTeams);
		}),
	};
	Steps.Append(ExpectTintSettled(3.0));
	Steps.Append({
		ExpectNoLog(TEXT("Wingman tint has no effect")),
		WaitTeamColor(TEXT("wingman is still green"), GetWingmanPawn, TeamGreen, 0.0),
		WaitTeamColor(TEXT("player is still red"), GetPlayerPawn, TeamRed, 0.0),
	});
	RunInPIE(*this, MoveTemp(Steps), Options);
	return true;
}

// K2: 죽고 리스폰한 새 폰도 초록이다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIETintRespawnTest, "AgentWingman.PIE.TintRespawn",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIETintRespawnTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<TWeakObjectPtr<APawn>> OldPawn = MakeShared<TWeakObjectPtr<APawn>>();
	TArray<FScriptStep> Steps = {
		WaitTeamColor(TEXT("wingman is green"), GetWingmanPawn, TeamGreen, 15.0),
		Do(TEXT("remember pawn"), [OldPawn](FContext& Context) { *OldPawn = GetWingmanPawn(Context); }),
		Exec(TEXT("AgentWingman.Debug.KillWingman")),
		Until(TEXT("new pawn"), 30.0, [OldPawn](FContext& Context)
		{
			const APawn* Pawn = GetWingmanPawn(Context);
			return Pawn && Pawn != OldPawn->Get();
		}),
		WaitTeamColor(TEXT("respawned wingman is green"), GetWingmanPawn, TeamGreen, 5.0),
	};
	Steps.Append(ExpectTintSettled(3.0));
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// K3: Lyra가 팀 색을 다시 입혀도 초록으로 돌아온다. Lyra가 쓰는 ApplyToActor를 그대로 부른다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIETintRepaintTest, "AgentWingman.PIE.TintRepaint",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIETintRepaintTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TArray<FScriptStep> Steps = {
		WaitTeamColor(TEXT("wingman is green"), GetWingmanPawn, TeamGreen, 15.0),
		Wait(1.0),
		Do(TEXT("repaint red"), [](FContext& Context)
		{
			UObject* Red = LoadObject<UObject>(nullptr, TEXT("/Game/System/Teams/TeamDA_Red.TeamDA_Red"));
			UFunction* Apply = Red ? Red->FindFunction(TEXT("ApplyToActor")) : nullptr;
			if (!Apply)
			{
				Context.Fail(TEXT("condition not met: TeamDA_Red or ApplyToActor not found"));
				return;
			}
			struct { AActor* TargetActor; bool bIncludeChildActors; } Parameters{ GetWingmanPawn(Context), true };
			Red->ProcessEvent(Apply, &Parameters);
			// 정말 빨강이 됐는지 같은 틱에 확인한다. 아니면 이 시험은 아무것도 보지 않은 것이다.
			Context.Test.TestTrue(TEXT("wingman was repainted red"), HasTeamColor(GetWingmanPawn(Context), TeamRed));
		}),
		WaitTeamColor(TEXT("wingman is green again"), GetWingmanPawn, TeamGreen, 1.0),
	};
	Steps.Append(ExpectTintSettled(2.0));
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// K5: 설정을 비우면 팀 색(빨강) 그대로다. 위 시험들이 색을 정말 구별하는지 확인하는 대조군이기도 하다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIETintOffTest, "AgentWingman.PIE.TintOff",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIETintOffTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FPIEOptions Options;
	Options.bWingmanTint = false;

	RunInPIE(*this, {
		WaitTeamColor(TEXT("wingman keeps the team color"), GetWingmanPawn, TeamRed, 15.0),
		Wait(2.0),
		WaitTeamColor(TEXT("wingman still has the team color"), GetWingmanPawn, TeamRed, 0.0),
		Do(TEXT("tint is off"), [](FContext& Context) { Context.Test.TestEqual(TEXT("off log count"), CountLog(Context, TEXT("Wingman tint off: WingmanDisplayAsset not set")), 1); }),
		ExpectNoLog(TEXT("Wingman tint applied")),
	}, Options);
	return true;
}

namespace AgentWingman::PIETests
{
	/** 쓸 수 없는 색 에셋을 지정하면 경고 한 번을 남기고 팀 색 그대로 둔다. */
	void RunBadTintAsset(FAutomationTestBase& Test, const FString& AssetPath)
	{
		FPIEOptions Options;
		Options.bWingmanTint = false;
		Options.WingmanTintAsset = AssetPath;

		RunInPIE(Test, {
			WaitTeamColor(TEXT("wingman keeps the team color"), GetWingmanPawn, TeamRed, 15.0),
			Wait(2.0),
			WaitTeamColor(TEXT("wingman still has the team color"), GetWingmanPawn, TeamRed, 0.0),
			Do(TEXT("warned once"), [AssetPath](FContext& Context)
			{
				Context.Test.TestEqual(TEXT("warning count"), CountLog(Context, FString::Printf(TEXT("Wingman tint off: %s is not a usable team display asset"), *AssetPath)), 1);
			}),
			ExpectNoLog(TEXT("Wingman tint applied")),
		}, Options);
	}
}

// 색 에셋 경고: 팀 표시 에셋이 아닌 데이터 에셋.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIETintWrongAssetTest, "AgentWingman.PIE.TintWrongAsset",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIETintWrongAssetTest::RunTest(const FString& Parameters)
{
	AgentWingman::PIETests::RunBadTintAsset(*this, TEXT("/Game/Characters/Heroes/SimplePawnData/SimplePawnData.SimplePawnData"));
	return true;
}

// 색 에셋 경고: 없는 경로.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIETintMissingAssetTest, "AgentWingman.PIE.TintMissingAsset",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIETintMissingAssetTest::RunTest(const FString& Parameters)
{
	AgentWingman::PIETests::RunBadTintAsset(*this, TEXT("/Game/System/Teams/TeamDA_NoSuchAsset.TeamDA_NoSuchAsset"));
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// M3.11 이동 중 반격과 "탄약 없음". 쏜 것은 탄창이 줄어드는 것으로 센다. 적은 멈춰 세우고 쏘지 않는다.
// 확인용: 에디터를 AgentWingman.FightWhileMoving 0으로 띄우면 MoveFight.* 중 이동하며 쏘는지 보는 시험이 실패해야 한다(MoveFight.Compare는 스스로 0과 1을 바꾼다).
// ---------------------------------------------------------------------------------------------------------------------
namespace AgentWingman::PIETests
{
	/** 이동을 지켜본 결과. */
	struct FMoveWatch
	{
		int32 LastAmmo = -1;
		int32 ShotsMoving = 0;
		int32 ShotsStill = 0;
		/** 이동하며 처음 쏜 순간의 속도(cm/s). */
		double FirstShotSpeed = 0.0;
		/** 적에게 건 포커스가 풀려 있던 틱 수. */
		int32 TicksWithoutFocus = 0;
		int32 Ticks = 0;
		double StartSeconds = 0.0;
		double EndSeconds = 0.0;

		FString ToString() const
		{
			return FString::Printf(TEXT("shots moving=%d still=%d, first shot at %.0fcm/s, focus lost %d of %d ticks, %.2fs"),
				ShotsMoving, ShotsStill, FirstShotSpeed, TicksWithoutFocus, Ticks, EndSeconds - StartSeconds);
		}
	};

	bool IsFocusedOnEnemy(const FContext& Context)
	{
		const AAIController* Wingman = Context.FindWingman();
		const APawn* Enemy = GetEnemyPawn(Context);
		return Wingman && Enemy && Wingman->GetFocusActorForPriority(EAIFocusPriority::Gameplay) == Enemy;
	}

	/** 한 틱의 사격·속도·포커스를 더한다. */
	void SampleMove(const FContext& Context, FMoveWatch& Watch)
	{
		const AAIController* Wingman = Context.FindWingman();
		const APawn* Pawn = GetWingmanPawn(Context);
		const double Now = Context.GetPlayWorld() ? Context.GetPlayWorld()->GetTimeSeconds() : 0.0;
		if (Watch.Ticks++ == 0)
		{
			Watch.StartSeconds = Now;
		}
		Watch.EndSeconds = Now;
		Watch.TicksWithoutFocus += IsFocusedOnEnemy(Context) ? 0 : 1;
		const int32 Ammo = GetMagazineAmmo(Wingman);
		if (Pawn && Ammo >= 0 && Watch.LastAmmo > Ammo)
		{
			const double Speed = Pawn->GetVelocity().Size2D();
			const bool bMoving = Wingman->GetMoveStatus() == EPathFollowingStatus::Moving && Speed > 50.0;
			if (bMoving && Watch.ShotsMoving == 0)
			{
				Watch.FirstShotSpeed = Speed;
			}
			(bMoving ? Watch.ShotsMoving : Watch.ShotsStill) += Watch.LastAmmo - Ammo;
		}
		Watch.LastAmmo = Ammo;
	}

	/** 로그가 나올 때까지 지켜본다. */
	FScriptStep WatchUntilLog(TSharedRef<FMoveWatch> Watch, const FString& Pattern, double TimeoutSeconds)
	{
		FScriptStep Log = WaitLog(Pattern, TimeoutSeconds);
		return { TEXT("watch until ") + Log.Description, [Watch, Wait = Log.Update](FContext& Context)
		{
			SampleMove(Context, *Watch);
			return Wait(Context);
		}, TimeoutSeconds };
	}

	/** Seconds(월드 시간) 동안 지켜본다. */
	FScriptStep WatchFor(TSharedRef<FMoveWatch> Watch, double Seconds)
	{
		return { FString::Printf(TEXT("watch for %.1fs"), Seconds), [Watch, Seconds](FContext& Context)
		{
			SampleMove(Context, *Watch);
			return Watch->EndSeconds - Watch->StartSeconds >= Seconds;
		}, Seconds + 5.0 };
	}

	FScriptStep ExpectShotsWhileMoving(TSharedRef<FMoveWatch> Watch)
	{
		return Do(TEXT("shots while moving"), [Watch](FContext& Context)
		{
			Context.Test.AddInfo(Watch->ToString());
			Context.Test.TestTrue(TEXT("fired while moving: ") + Watch->ToString(), Watch->ShotsMoving > 0);
		});
	}

	FScriptStep WaitEngaged()
	{
		return Until(TEXT("wingman aims at the enemy"), 10.0, [](FContext& Context) { return IsFocusedOnEnemy(Context); });
	}

	void SetEnemyImmune(FContext& Context, bool bImmune)
	{
		UAbilitySystemComponent* AbilitySystem = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(GetEnemyPawn(Context));
		if (!AbilitySystem)
		{
			Context.Fail(TEXT("condition not met: enemy has no ability system (not a verdict)"));
			return;
		}
		AbilitySystem->SetLooseGameplayTagCount(FGameplayTag::RequestGameplayTag(TEXT("Gameplay.DamageImmunity")), bImmune ? 1 : 0);
	}

	/** 동료가 들고 있는 무기의 탄약 스택을 바꾼다. 비공개 Lyra 클래스라 리플렉션으로 부른다. */
	bool ChangeAmmo(const FContext& Context, const TCHAR* FunctionName, const TCHAR* StatName, int32 Count)
	{
		const AAIController* Wingman = Context.FindWingman();
		UClass* QuickBarClass = FindObject<UClass>(nullptr, TEXT("/Script/LyraGame.LyraQuickBarComponent"));
		UActorComponent* QuickBar = Wingman && QuickBarClass ? Wingman->FindComponentByClass(QuickBarClass) : nullptr;
		UFunction* GetItem = QuickBar ? QuickBar->FindFunction(TEXT("GetActiveSlotItem")) : nullptr;
		if (!GetItem)
		{
			return false;
		}
		struct { UObject* Item = nullptr; } ItemParameters;
		QuickBar->ProcessEvent(GetItem, &ItemParameters);
		UFunction* Change = ItemParameters.Item ? ItemParameters.Item->FindFunction(FunctionName) : nullptr;
		if (!Change)
		{
			return false;
		}
		struct { FGameplayTag Tag; int32 Count; } ChangeParameters{ FGameplayTag::RequestGameplayTag(*(FString(TEXT("Lyra.ShooterGame.Weapon.")) + StatName)), Count };
		ItemParameters.Item->ProcessEvent(Change, &ChangeParameters);
		return true;
	}

	FScriptStep AlterAmmo(const TCHAR* FunctionName, const TCHAR* StatName, int32 Count)
	{
		return Do(FString::Printf(TEXT("%s %s %d"), FunctionName, StatName, Count), [FunctionName, StatName, Count](FContext& Context)
		{
			if (!ChangeAmmo(Context, FunctionName, StatName, Count))
			{
				Context.Fail(TEXT("condition not met: wingman has no weapon (not a verdict)"));
				return;
			}
			Context.Test.AddInfo(DescribeCombat(Context.FindWingman(), nullptr));
		});
	}

	/** 적을 멈추고 피해 면역으로 만든 뒤, 동료 앞에 세워 교전을 시작한다. */
	TArray<FScriptStep> EngageEnemy(double Distance)
	{
		TArray<FScriptStep> Steps = StopEnemyAndMakeContext();
		Steps.Append({
			Do(TEXT("make enemy immune"), [](FContext& Context) { SetEnemyImmune(Context, true); }),
			PlaceInSight(TEXT("enemy"), GetEnemyPawn, Distance),
			FaceEnemy(),
			WaitEngaged(),
		});
		return Steps;
	}

	/** CP_1에서 12m 떨어진 곳에 동료를, 다른 쪽 6m에 적을 세운다. 적은 출발점과 거점 양쪽에서 보인다. */
	FScriptStep PlaceEnemyAcrossControlPoint()
	{
		return Do(TEXT("wingman 12m from CP_1, enemy in sight on the way and on arrival"), [](FContext& Context)
		{
			UWorld* World = Context.GetPlayWorld();
			ACharacter* Wingman = Cast<ACharacter>(GetWingmanPawn(Context));
			ACharacter* Enemy = Cast<ACharacter>(GetEnemyPawn(Context));
			const UNavigationSystemV1* NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
			AActor* Point = nullptr;
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				if (It->GetClass()->GetName() == TEXT("B_ControlPointVolume_C") && (!Point || It->GetName() < Point->GetName()))
				{
					Point = *It;
				}
			}
			FNavLocation Floor;
			if (!Wingman || !Enemy || !NavSys || !Point || !NavSys->ProjectPointToNavigation(Point->GetActorLocation(), Floor, FVector(100.0, 100.0, 500.0)))
			{
				Context.Fail(TEXT("condition not met: pawn, control point or its floor not found (not a verdict)"));
				return;
			}
			const FVector Up(0.0, 0.0, Wingman->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 3.0);
			FCollisionQueryParams Query;
			Query.AddIgnoredActor(Wingman);
			Query.AddIgnoredActor(Enemy);
			auto IsClear = [&](const FVector& From, const FVector& To)
			{
				return !World->SweepTestByChannel(From + Up, To + Up, FQuat::Identity, ECC_WorldDynamic, FCollisionShape::MakeSphere(30.f), Query);
			};
			for (int32 Try = 0; Try < 36; ++Try)
			{
				const double Yaw = Try * 10.0;
				FNavLocation From;
				if (!NavSys->ProjectPointToNavigation(Floor.Location + FRotator(0.0, Yaw, 0.0).Vector() * 1200.0, From, FVector(50.0, 50.0, 100.0)) || !IsClear(From.Location, Floor.Location))
				{
					continue;
				}
				for (int32 Side = 0; Side < 13; ++Side)
				{
					const double EnemyYaw = Yaw + 180.0 + ((Side + 1) / 2) * (Side % 2 == 0 ? -10.0 : 10.0);
					FNavLocation Stand;
					if (!NavSys->ProjectPointToNavigation(Floor.Location + FRotator(0.0, EnemyYaw, 0.0).Vector() * 600.0, Stand, FVector(50.0, 50.0, 100.0))
						|| !IsClear(From.Location, Stand.Location) || !IsClear(Floor.Location, Stand.Location))
					{
						continue;
					}
					Wingman->GetCharacterMovement()->StopMovementImmediately();
					Enemy->GetCharacterMovement()->StopMovementImmediately();
					Enemy->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
					Wingman->SetActorLocation(From.Location + Up, false, nullptr, ETeleportType::TeleportPhysics);
					Enemy->SetActorLocation(Stand.Location + Up, false, nullptr, ETeleportType::TeleportPhysics);
					return;
				}
			}
			Context.Fail(TEXT("condition not met: no spot around CP_1 (not a verdict)"));
		});
	}

	/**
	 * CP_1까지 가는 내내 적이 보이는 자리에서 교전을 시작하고 탄창을 채운다.
	 * 스폰 자리에서 바로 출발하면, 면역인 적에게 탄창을 다 쓴 채 0.5초 만에 벽 뒤로 들어가 한 발도 못 쏘는 일이 있었다.
	 */
	TArray<FScriptStep> EngageOnTheWay()
	{
		return {
			PlaceEnemyAcrossControlPoint(),
			FaceEnemy(),
			WaitEngaged(),
			Until(TEXT("wingman is not reloading"), 10.0, [](FContext& Context) { return GetMagazineAmmo(Context.FindWingman()) > 0; }),
			AlterAmmo(TEXT("AddStatTagStack"), TEXT("MagazineAmmo"), 60),
		};
	}

	FPIEOptions OneFightingBot()
	{
		FPIEOptions Options;
		Options.NumBots = 1;
		Options.bBotsAttack = true;
		return Options;
	}
}

// B1: 적과 싸우던 중 이동 명령을 받으면, 움직이면서 적 체력을 깎고 끝까지 간다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEMoveFightTest, "AgentWingman.PIE.MoveFight.Move",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEMoveFightTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<float> StartHealth = MakeShared<float>(0.f);
	TArray<FScriptStep> Steps = EngageEnemy(1000.0);
	Steps.Append(EngageOnTheWay());
	Steps.Append({
		ExecMovePlan({ TEXT("CP_1") }),
		WaitLog(TEXT("Move \\d+ started: Target=CP_1 .*Code=RequestSuccessful"), 2.0),
		WaitMoving(2.0),
		Do(TEXT("enemy can be hurt"), [StartHealth](FContext& Context)
		{
			SetEnemyImmune(Context, false);
			*StartHealth = GetPawnHealth(GetEnemyPawn(Context));
			Context.Test.TestTrue(TEXT("enemy is alive"), *StartHealth > 0.f);
		}),
		Until(TEXT("enemy loses health while the wingman moves"), 5.0, [StartHealth](FContext& Context)
		{
			const AAIController* Wingman = Context.FindWingman();
			const APawn* Pawn = GetWingmanPawn(Context);
			const double Speed = Pawn ? Pawn->GetVelocity().Size2D() : 0.0;
			const float Now = GetPawnHealth(GetEnemyPawn(Context));
			if (!Wingman || Now >= *StartHealth || Speed <= 50.0 || Wingman->GetMoveStatus() != EPathFollowingStatus::Moving)
			{
				return false;
			}
			Context.Test.AddInfo(FString::Printf(TEXT("enemy health %.0f -> %.0f at %.0fcm/s, yaw error to the enemy %.1f"), *StartHealth, Now, Speed, GetYawErrorTo(Context, GetEnemyPawn(Context))));
			return true;
		}),
		WaitLog(TEXT("Step \\d+/1 finished: Result=Success"), 35.0),
		ExpectNoLog(TEXT("Wingman BT stopped")),
	});
	RunInPIE(*this, MoveTemp(Steps), OneFightingBot());
	return true;
}

// B3: 조준하는 동안에는 쏘지 않고 투척 대상을 본다. 던진 뒤 이동하면서 다시 쏜다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEMoveFightCastTest, "AgentWingman.PIE.MoveFight.Cast",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEMoveFightCastTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FMoveWatch> Aim = MakeShared<FMoveWatch>();
	TSharedRef<FMoveWatch> Move = MakeShared<FMoveWatch>();
	TArray<FScriptStep> Steps = EngageEnemy(1200.0);
	Steps.Append(EngageOnTheWay());
	Steps.Append({
		SetCVar(TEXT("AgentWingman.Debug.AimHoldSeconds"), TEXT("2")),
		ExecPlan(CastJson(TEXT("E1")) + TEXT(",") + MoveJson(TEXT("CP_1"))),
		WaitLog(TEXT("Aim \\d+ started: Target=E1"), 1.0),
		Do(TEXT("no BT while aiming"), [](FContext& Context) { Context.Test.TestEqual(TEXT("running BT"), GetRunningTreeName(Context.FindWingman()), FString()); }),
		WatchFor(Aim, 1.5),
		ExpectFacing(GetEnemyPawn),
		Do(TEXT("no shots while aiming"), [Aim](FContext& Context)
		{
			Context.Test.AddInfo(Aim->ToString());
			Context.Test.TestEqual(TEXT("shots while aiming"), Aim->ShotsMoving + Aim->ShotsStill, 0);
		}),
		WaitLog(TEXT("Grenade launched: "), 3.0),
		WaitLog(TEXT("Step \\d+/2 started: MoveToTarget Target=CP_1"), 1.0),
		WatchUntilLog(Move, TEXT("Step \\d+/2 finished: Result=Success"), 35.0),
		ExpectShotsWhileMoving(Move),
	});
	RunInPIE(*this, MoveTemp(Steps), OneFightingBot());
	return true;
}

// B3: 투척 도중 이동 명령으로 바뀌어도 이동하면서 쏜다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEMoveFightCastReplaceTest, "AgentWingman.PIE.MoveFight.CastReplace",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEMoveFightCastReplaceTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FMoveWatch> Move = MakeShared<FMoveWatch>();
	TArray<FScriptStep> Steps = EngageEnemy(1200.0);
	Steps.Append(EngageOnTheWay());
	Steps.Append({
		SetCVar(TEXT("AgentWingman.Debug.AimHoldSeconds"), TEXT("5")),
		ExecPlan(CastJson(TEXT("E1"))),
		WaitLog(TEXT("Aim \\d+ started: Target=E1"), 1.0),
		Wait(0.5),
		ExecMovePlan({ TEXT("CP_1") }),
		WaitLog(TEXT("Queue \\d+ finished: Result=Replaced Step=1"), 1.0),
		WaitLog(TEXT("Step \\d+/1 started: MoveToTarget Target=CP_1"), 1.0),
		WatchUntilLog(Move, TEXT("Step \\d+/1 finished: Result=Success"), 35.0),
		ExpectShotsWhileMoving(Move),
		ExpectNothingThrown(),
	});
	RunInPIE(*this, MoveTemp(Steps), OneFightingBot());
	return true;
}

// B4: 따라가는 이동 중에도 쏜다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEMoveFightFollowTest, "AgentWingman.PIE.MoveFight.Follow",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEMoveFightFollowTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FMoveWatch> Move = MakeShared<FMoveWatch>();
	TArray<FScriptStep> Steps = EngageEnemy(1000.0);
	Steps.Append({
		PlacePlayer(1500.0),
		Until(TEXT("wingman is not reloading"), 10.0, [](FContext& Context) { return GetMagazineAmmo(Context.FindWingman()) > 0; }),
		AlterAmmo(TEXT("AddStatTagStack"), TEXT("MagazineAmmo"), 60),
		Exec(TEXT("AgentWingman.Command 따라다녀")),
		WaitLog(TEXT("Follow \\d+ moving: Distance="), 1.0),
		WatchUntilLog(Move, TEXT("Follow \\d+ standing: Distance="), 20.0),
		ExpectShotsWhileMoving(Move),
		ExpectNearPlayer(),
	});
	RunInPIE(*this, MoveTemp(Steps), OneFightingBot());
	return true;
}

// B7: 이동 중 싸우던 적이 사라지거나 죽으면 진행 방향을 보고 도착한다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEMoveFightEnemyGoneTest, "AgentWingman.PIE.MoveFight.EnemyGone",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEMoveFightEnemyGoneTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FScriptStep StillFighting = Do(TEXT("still aims at the enemy while moving"), [](FContext& Context)
	{
		Context.Test.TestTrue(TEXT("focused on the enemy"), IsFocusedOnEnemy(Context));
	});
	TArray<FScriptStep> Steps = EngageEnemy(1000.0);
	Steps.Append({
		ExecMovePlan({ TEXT("CP_1") }),
		WaitMoving(3.0),
		StillFighting,
		HideEnemy(),
		WaitFacingMove(),
		WaitLog(TEXT("Step \\d+/1 finished: Result=Success"), 35.0),
		Wait(1.0),
		PlaceInSight(TEXT("enemy"), GetEnemyPawn, 1000.0),
		FaceEnemy(),
		WaitEngaged(),
		ExecMovePlan({ TEXT("CP_3") }),
		WaitMoving(3.0),
		StillFighting,
		Do(TEXT("enemy can be hurt"), [](FContext& Context) { SetEnemyImmune(Context, false); }),
		Exec(TEXT("AgentWingman.Debug.KillTarget E1")),
		WaitFacingMove(),
		WaitLog(TEXT("Step \\d+/1 finished: Result=Success"), 35.0),
	});
	RunInPIE(*this, MoveTemp(Steps), OneFightingBot());
	return true;
}

// B8: 싸우며 도착해 지키기로 넘어가도 적에게 건 포커스가 한 틱도 풀리지 않고 계속 쏜다. BT도 다시 시작하지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEMoveFightHoldTest, "AgentWingman.PIE.MoveFight.Hold",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEMoveFightHoldTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TArray<FScriptStep> Steps = EngageEnemy(1000.0);
	// 시간을 정한 지키기와 시간 없는 지키기는 BT를 다루는 길이 다르다.
	for (const TCHAR* Plan : { TEXT("{\"action\":\"HoldPosition\",\"targetId\":\"CP_1\",\"durationSeconds\":4}"), TEXT("{\"action\":\"HoldPosition\",\"targetId\":\"CP_1\"}") })
	{
		TSharedRef<FMoveWatch> Move = MakeShared<FMoveWatch>();
		TSharedRef<FMoveWatch> Hold = MakeShared<FMoveWatch>();
		Steps.Append(EngageOnTheWay());
		Steps.Append({
			ExecPlan(Plan),
			WaitLog(TEXT("Move \\d+ started: Target=CP_1 .*Code=RequestSuccessful"), 1.0),
			WatchUntilLog(Move, TEXT("Step \\d+/1 (holding: |finished: Result=Holding)"), 15.0),
			WatchFor(Hold, 3.0),
			ExpectShotsWhileMoving(Move),
			Do(TEXT("no gap between moving and holding"), [Move, Hold](FContext& Context)
			{
				Context.Test.AddInfo(TEXT("holding: ") + Hold->ToString());
				Context.Test.TestEqual(TEXT("ticks without focus while moving"), Move->TicksWithoutFocus, 0);
				Context.Test.TestEqual(TEXT("ticks without focus while holding"), Hold->TicksWithoutFocus, 0);
				Context.Test.TestTrue(TEXT("keeps firing while holding"), Hold->ShotsStill > 0);
			}),
			Wait(2.0),
		});
	}
	Steps.Append({
		ExpectNoLog(TEXT("Wingman BT stopped")),
		ExpectNoLog(TEXT("Wingman BT restarted")),
		ExpectNoLog(TEXT("Wingman BT resumed")),
	});
	RunInPIE(*this, MoveTemp(Steps), OneFightingBot());
	return true;
}

// B6: 탄창만 비면 표시하지 않고, 예비 탄약까지 없으면 "탄약 없음"을 하는 일 옆에 보인다. 리스폰하면 사라진다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEStatusNoAmmoTest, "AgentWingman.PIE.StatusNoAmmo",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEStatusNoAmmoTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	RunInPIE(*this, {
		WaitStatusWidget(),
		Until(TEXT("wingman has a loaded weapon"), 10.0, [](FContext& Context) { return GetMagazineAmmo(Context.FindWingman()) > 0; }),
		AlterAmmo(TEXT("RemoveStatTagStack"), TEXT("MagazineAmmo"), 1000),
		Wait(1.0),
		ExpectNoLog(TEXT("탄약 없음")),
		AlterAmmo(TEXT("RemoveStatTagStack"), TEXT("SpareAmmo"), 1000),
		AlterAmmo(TEXT("RemoveStatTagStack"), TEXT("MagazineAmmo"), 1000), // 그 사이 재장전했을 수 있다
		WaitStatus(FString(), TEXT("대기 중, 탄약 없음"), 1.0),
		ExpectStatusLines(FString(), TEXT("대기 중, 탄약 없음")),
		ExecMovePlan({ TEXT("CP_1") }),
		WaitStatus(TEXT("시험 계획"), TEXT("이동 중: CP_1, 탄약 없음"), 1.0),
		ExpectStatusLines(TEXT("시험 계획"), TEXT("이동 중: CP_1, 탄약 없음")),
		Exec(TEXT("AgentWingman.Debug.KillWingman")),
		WaitStatus(FString(), TEXT("쓰러짐"), 2.0),
		WaitStatus(FString(), TEXT("대기 중"), 30.0),
		Until(TEXT("respawned with a loaded weapon"), 10.0, [](FContext& Context) { return GetMagazineAmmo(Context.FindWingman()) > 0; }),
		Wait(1.0),
		ExpectStatusLines(FString(), TEXT("대기 중")),
	});
	return true;
}

namespace AgentWingman::PIETests
{
	/** B2 측정의 공통 상태. 같은 자리에서 출발해 같은 적을 지나 같은 거점으로 간다. */
	struct FCompare
	{
		FVector Start = FVector::ZeroVector;
		FRotator Facing = FRotator::ZeroRotator;
		FVector EnemySpot = FVector::ZeroVector;
		TArray<double> Seconds[2];
	};

	/** CP_1까지의 길 가운데쯤, 길에서 3~6m 옆에 적이 설 자리를 고른다. 길 위의 앞쪽에서 보이는 곳이어야 한다. */
	FScriptStep PlanCompare(TSharedRef<FCompare> Compare)
	{
		return Do(TEXT("choose the enemy spot beside the path"), [Compare](FContext& Context)
		{
			UWorld* World = Context.GetPlayWorld();
			const APawn* Wingman = GetWingmanPawn(Context);
			const ACharacter* Enemy = Cast<ACharacter>(GetEnemyPawn(Context));
			UNavigationSystemV1* NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
			const AActor* Point = nullptr;
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				if (It->GetClass()->GetName() == TEXT("B_ControlPointVolume_C") && (!Point || It->GetName() < Point->GetName()))
				{
					Point = *It;
				}
			}
			UNavigationPath* Path = Wingman && Enemy && NavSys && Point
				? NavSys->FindPathToLocationSynchronously(World, Wingman->GetNavAgentLocation(), Point->GetActorLocation(), Context.FindWingman()) : nullptr;
			if (!Path || Path->PathPoints.Num() < 2)
			{
				Context.Fail(TEXT("condition not met: no path to CP_1 (not a verdict)"));
				return;
			}
			Compare->Start = Wingman->GetActorLocation();
			// 길을 1m 간격으로 나눈다.
			TArray<FVector> Samples;
			for (int32 Index = 1; Index < Path->PathPoints.Num(); ++Index)
			{
				const FVector A = Path->PathPoints[Index - 1];
				const FVector B = Path->PathPoints[Index];
				const int32 Count = FMath::Max(1, FMath::CeilToInt32(FVector::Dist(A, B) / 100.0));
				for (int32 Part = 0; Part < Count; ++Part)
				{
					Samples.Add(FMath::Lerp(A, B, static_cast<double>(Part) / Count));
				}
			}
			Compare->Facing = FRotator(0.0, (Samples[FMath::Min(3, Samples.Num() - 1)] - Samples[0]).Rotation().Yaw, 0.0);
			const FVector Up(0.0, 0.0, Enemy->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 3.0);
			FCollisionQueryParams Query;
			Query.AddIgnoredActor(Wingman);
			Query.AddIgnoredActor(Enemy);
			int32 BestSeen = 0;
			for (int32 Index = FMath::Max(1, Samples.Num() / 3); Index < Samples.Num() * 3 / 4; ++Index)
			{
				const FVector Side = FRotator(0.0, (Samples[Index] - Samples[Index - 1]).Rotation().Yaw + 90.0, 0.0).Vector();
				for (const double Offset : { 300.0, -300.0, 450.0, -450.0, 600.0, -600.0 })
				{
					FNavLocation Spot;
					if (!NavSys->ProjectPointToNavigation(Samples[Index] + Side * Offset, Spot, FVector(50.0, 50.0, 100.0)))
					{
						continue;
					}
					int32 Seen = 0;
					for (int32 Before = 0; Before < Index; ++Before)
					{
						Seen += World->LineTraceTestByChannel(Samples[Before] + Up, Spot.Location + Up, ECC_Visibility, Query) ? 0 : 1;
					}
					if (Seen > BestSeen)
					{
						BestSeen = Seen;
						Compare->EnemySpot = Spot.Location + Up;
					}
				}
			}
			Context.Test.AddInfo(FString::Printf(TEXT("path %dm, enemy visible from %d of the meters before it"), Samples.Num(), BestSeen));
			if (BestSeen < 5)
			{
				Context.Fail(TEXT("condition not met: no enemy spot beside the path (not a verdict)"));
			}
		});
	}

	TArray<FScriptStep> CompareRun(TSharedRef<FCompare> Compare, int32 Run, bool bFight)
	{
		TSharedRef<FMoveWatch> Watch = MakeShared<FMoveWatch>();
		return {
			SetCVar(TEXT("AgentWingman.FightWhileMoving"), bFight ? TEXT("1") : TEXT("0")),
			HideEnemy(),
			Do(TEXT("back to the start"), [Compare](FContext& Context)
			{
				ACharacter* Wingman = Cast<ACharacter>(GetWingmanPawn(Context));
				if (!Wingman)
				{
					Context.Fail(TEXT("condition not met: wingman is gone (not a verdict)"));
					return;
				}
				Wingman->GetCharacterMovement()->StopMovementImmediately();
				Wingman->SetActorLocation(Compare->Start, false, nullptr, ETeleportType::TeleportPhysics);
			}),
			Until(TEXT("wingman forgets the enemy"), 10.0, [](FContext& Context)
			{
				const UBlackboardComponent* Blackboard = Context.FindWingman() ? Context.FindWingman()->GetBlackboardComponent() : nullptr;
				return Blackboard && !Blackboard->GetValueAsObject(TEXT("TargetEnemy"));
			}),
			Wait(1.2), // 지각 기억(1초)
			AlterAmmo(TEXT("AddStatTagStack"), TEXT("SpareAmmo"), 100),
			Do(TEXT("face the path, put the enemy beside it"), [Compare](FContext& Context)
			{
				APawn* Wingman = GetWingmanPawn(Context);
				ACharacter* Enemy = Cast<ACharacter>(GetEnemyPawn(Context));
				if (!Wingman || !Wingman->GetController() || !Enemy)
				{
					Context.Fail(TEXT("condition not met: pawn is gone (not a verdict)"));
					return;
				}
				Wingman->SetActorRotation(Compare->Facing, ETeleportType::TeleportPhysics);
				Wingman->GetController()->SetControlRotation(Compare->Facing);
				Enemy->GetCharacterMovement()->StopMovementImmediately();
				Enemy->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
				Enemy->SetActorLocation(Compare->EnemySpot, false, nullptr, ETeleportType::TeleportPhysics);
			}),
			ExecMovePlan({ TEXT("CP_1") }),
			WaitLog(TEXT("Move \\d+ started: Target=CP_1 .*Code=RequestSuccessful"), 2.0),
			WatchUntilLog(Watch, TEXT("Step \\d+/1 finished: Result="), 35.0),
			Do(TEXT("record run"), [Compare, Watch, Run, bFight](FContext& Context)
			{
				const FString Line = Context.Log.GetLines()[Context.Cursor - 1].Text;
				Compare->Seconds[bFight ? 1 : 0].Add(Watch->EndSeconds - Watch->StartSeconds);
				Context.Test.AddInfo(FString::Printf(TEXT("compare run %d FightWhileMoving=%d: %s | %s"), Run, bFight ? 1 : 0, *Watch->ToString(), *Line));
				Context.Test.TestTrue(FString::Printf(TEXT("run %d arrives: %s"), Run, *Line), Line.EndsWith(TEXT("Result=Success")));
				if (bFight)
				{
					Context.Test.TestTrue(FString::Printf(TEXT("run %d fires while moving"), Run), Watch->ShotsMoving > 0);
				}
				else
				{
					Context.Test.TestEqual(FString::Printf(TEXT("run %d shots with FightWhileMoving 0"), Run), Watch->ShotsMoving, 0);
				}
			}),
		};
	}
}

// B2: 같은 길을 FightWhileMoving 0과 1로 번갈아 5번씩 간다. 0이면 이동 중에 쏘지 않고, 1이어도 모두 도착하며 시간 중앙값이 1.3배를 넘지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEMoveFightCompareTest, "AgentWingman.PIE.MoveFight.Compare",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEMoveFightCompareTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FCompare> Compare = MakeShared<FCompare>();
	TArray<FScriptStep> Steps = StopEnemyAndMakeContext();
	Steps.Append({
		Do(TEXT("make enemy immune"), [](FContext& Context) { SetEnemyImmune(Context, true); }),
		PlanCompare(Compare),
	});
	for (int32 Run = 0; Run < 10; ++Run)
	{
		Steps.Append(CompareRun(Compare, Run + 1, Run % 2 == 1));
	}
	Steps.Add(Do(TEXT("compare medians"), [Compare](FContext& Context)
	{
		for (TArray<double>& Seconds : Compare->Seconds)
		{
			Seconds.Sort();
		}
		const double Off = Compare->Seconds[0][2];
		const double On = Compare->Seconds[1][2];
		Context.Test.AddInfo(FString::Printf(TEXT("compare median: off=%.2fs on=%.2fs ratio=%.2f"), Off, On, On / Off));
		Context.Test.TestTrue(FString::Printf(TEXT("median ratio %.2f <= 1.3"), On / Off), On <= Off * 1.3);
	}));
	RunInPIE(*this, MoveTemp(Steps), OneFightingBot());
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// M3.13 음성 입력. 키는 플레이어 컨트롤러에 넣고, 마이크 대신 합성한 WAV를, 인식 서버 대신 이 프로세스의 가짜 서버를 쓴다.
// 실제 마이크와 사람 목소리는 쓰지 않는다. 화면 글자가 읽히는지는 사람이 본다.
// ---------------------------------------------------------------------------------------------------------------------
namespace AgentWingman::PIETests
{
	/** whisper-server처럼 /inference에 답하는 서버. 엔진 HTTPServer는 게임 스레드에서 처리한다. */
	class FFakeSpeechServer
	{
	public:
		FFakeSpeechServer()
		{
			// 에디터를 여럿 돌려도 겹치지 않게 프로세스마다 다른 포트를 쓴다.
			Port = 20000 + FPlatformProcess::GetCurrentProcessId() % 20000;
			Router = FHttpServerModule::Get().GetHttpRouter(Port, true);
			if (Router)
			{
				Route = Router->BindRoute(FHttpPath(TEXT("/inference")), EHttpServerRequestVerbs::VERB_POST,
					FHttpRequestHandler::CreateLambda([this](const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete)
					{
						++NumRequests;
						LastBody = Request.Body;
						Waiting.Add(OnComplete);
						// 다시 인식하는 요청은 힌트에 거점 문장이 없다.
						const FString Head = FString(StringCast<TCHAR>(reinterpret_cast<const UTF8CHAR*>(LastBody.GetData()), FMath::Min(LastBody.Num(), 1200)));
						const bool bRecheck = !Head.Contains(TEXT("거점"));
						NumRechecks += bRecheck;
						if (!bHold && !(bRecheck && bHoldRecheck))
						{
							Answer(bRecheck && !RecheckText.IsEmpty() ? RecheckText : Text);
						}
						return true;
					}));
				FHttpServerModule::Get().StartAllListeners();
			}
		}
		~FFakeSpeechServer()
		{
			if (Router && Route)
			{
				Router->UnbindRoute(Route);
			}
		}

		/** 기다리는 요청 중 가장 오래된 것에 답한다. */
		void Answer(const FString& Heard)
		{
			if (!Waiting.IsEmpty())
			{
				const FHttpResultCallback OnComplete = Waiting[0];
				Waiting.RemoveAt(0);
				OnComplete(FHttpServerResponse::Create(FString::Printf(TEXT("{\"text\":\" %s\\n\"}"), *Heard), TEXT("application/json")));
			}
		}

		/** 붙잡아 둔 요청을 모두 끝낸다. 남겨 두면 다음 답이 앞 요청으로 간다. */
		void AnswerAll()
		{
			while (!Waiting.IsEmpty())
			{
				Answer(FString());
			}
		}

		FString GetUrl() const { return FString::Printf(TEXT("http://127.0.0.1:%u"), Port); }
		bool IsReady() const { return Route.IsValid(); }

		/** 다음 요청에 줄 답. bHold면 Answer를 부를 때까지 답하지 않는다. */
		FString Text;
		bool bHold = false;
		int32 NumRequests = 0;
		/** 짧은 힌트로 다시 묻는 요청에 줄 답. 비우면 Text. */
		FString RecheckText;
		bool bHoldRecheck = false;
		int32 NumRechecks = 0;
		TArray<uint8> LastBody;

	private:
		uint32 Port = 0;
		TSharedPtr<IHttpRouter> Router;
		FHttpRouteHandle Route;
		TArray<FHttpResultCallback> Waiting;
	};

	/** Word는 1초 중 0.4초만 소리가 나는 짧은 말. */
	enum class ETestSound : uint8 { Voice, Silence, Short, Word };

	/** 합성한 소리를 WAV로 저장하고 경로를 준다. Voice는 150Hz의 배음이 섞인 소리(말의 모음 흉내), 48kHz 스테레오. */
	FString WriteTestSound(ETestSound Sound, int32 Seconds = 1)
	{
		constexpr int32 SampleRate = 48000;
		const int32 NumFrames = Sound == ETestSound::Short ? SampleRate / 10 : SampleRate * Seconds;
		TArray<uint8> Bytes;
		auto Append = [&Bytes](uint32 Value, int32 NumBytes)
		{
			for (int32 Index = 0; Index < NumBytes; ++Index)
			{
				Bytes.Add(static_cast<uint8>(Value >> (8 * Index)));
			}
		};
		auto AppendTag = [&Bytes](const char* Tag) { Bytes.Append(reinterpret_cast<const uint8*>(Tag), 4); };
		AppendTag("RIFF"); Append(36 + NumFrames * 4, 4); AppendTag("WAVE");
		AppendTag("fmt "); Append(16, 4); Append(1, 2); Append(2, 2); Append(SampleRate, 4); Append(SampleRate * 4, 4); Append(4, 2); Append(16, 2);
		AppendTag("data"); Append(NumFrames * 4, 4);
		for (int32 Frame = 0; Frame < NumFrames; ++Frame)
		{
			double Value = 0.0;
			const bool bQuiet = Sound == ETestSound::Silence || (Sound == ETestSound::Word && (Frame < SampleRate * 3 / 10 || Frame >= SampleRate * 7 / 10));
			for (int32 Harmonic = 1; Harmonic <= 5 && !bQuiet; ++Harmonic)
			{
				Value += 0.2 / Harmonic * FMath::Sin(UE_DOUBLE_TWO_PI * 150.0 * Harmonic * Frame / SampleRate);
			}
			const uint32 Sample = static_cast<uint32>(FMath::RoundToInt32(Value * 32767.0));
			Append(Sample, 2);
			Append(Sample, 2);
		}
		const TCHAR* const Name = Sound == ETestSound::Voice ? TEXT("voice") : Sound == ETestSound::Silence ? TEXT("silence") : Sound == ETestSound::Word ? TEXT("word") : TEXT("short");
		const FString Path = FPaths::ConvertRelativePathToFull(FPaths::AutomationTransientDir() / FString::Printf(TEXT("AgentWingman_%s_%u.wav"), Name, FPlatformProcess::GetCurrentProcessId()));
		FFileHelper::SaveArrayToFile(Bytes, *Path);
		return Path;
	}

	/** 마이크 대신 합성한 소리를 쓴다. 첫 시험이 시작될 때 자동화가 임시 폴더를 비우므로 쓰기 직전에 저장한다. */
	FScriptStep UseSound(ETestSound Sound)
	{
		return Do(TEXT("use a synthetic sound"), [Sound](FContext& Context) { Context.CVars.Set(TEXT("AgentWingman.Voice.File"), WriteTestSound(Sound)); });
	}

	/** 말하기 키를 누르거나 뗀다. 사용자가 누를 때와 같은 PlayerController::InputKey로 넣는다. */
	FScriptStep TalkKey(bool bDown)
	{
		return Do(bDown ? TEXT("press the talk key") : TEXT("release the talk key"), [bDown](FContext& Context)
		{
			APlayerController* Player = Context.GetPlayWorld() ? Context.GetPlayWorld()->GetFirstPlayerController() : nullptr;
			if (!Player)
			{
				Context.Fail(TEXT("no player controller"));
				return;
			}
			// 이 플레이어의 입력 장치가 아니면 컨트롤러가 거른다(bFilterInputByPlatformUser).
			const FInputDeviceId Device = IPlatformInputDeviceMapper::Get().GetPrimaryInputDeviceForUser(Player->GetPlatformUserId());
			Player->InputKey(FInputKeyEventArgs(nullptr, Device, EKeys::V, bDown ? IE_Pressed : IE_Released, FPlatformTime::Cycles64()));
		});
	}

	/** 키를 누르고 Sound를 말한 뒤 뗀다. */
	TArray<FScriptStep> Speak(ETestSound Sound)
	{
		return {
			// 앞 단계에서 뗀 키와 같은 프레임에 누르면 엔진이 뗀 것을 모른다.
			Wait(0.05),
			UseSound(Sound),
			TalkKey(true),
			WaitLog(TEXT("^Voice shown: Listening \\| 듣는 중\\.\\.\\.$"), 2.0),
			Wait(0.1),
			TalkKey(false),
		};
	}

	/** 인식 서버가 Heard라고 답하는 말하기. */
	TArray<FScriptStep> SpeakAs(TSharedRef<FFakeSpeechServer> Server, const FString& Heard)
	{
		TArray<FScriptStep> Steps = { Do(TEXT("server will hear: ") + Heard, [Server, Heard](FContext&) { Server->bHold = false; Server->Text = Heard; }) };
		Steps.Append(Speak(ETestSound::Voice));
		return Steps;
	}

	/** 가짜 서버를 켜고 그 주소를 쓰게 한다. */
	FScriptStep UseFakeServer(TSharedRef<FFakeSpeechServer> Server)
	{
		return Do(TEXT("use the fake speech server"), [Server](FContext& Context)
		{
			// 게임이 버린 요청에 늦게 답하면 엔진 HTTPServer가 내는 오류. 시험이 일부러 만드는 상황이다.
			Context.Test.AddExpectedErrorPlain(TEXT("socket_send_failure"), EAutomationExpectedErrorFlags::Contains, -1);
			if (!Server->IsReady() || !Context.CVars.Set(TEXT("AgentWingman.Voice.ServerUrl"), Server->GetUrl()))
			{
				Context.Fail(TEXT("condition not met: fake speech server did not start (not a verdict)"));
			}
		});
	}

	/** 음성이 Result로 끝나고 화면에 Message(정규식)가 보인다. */
	TArray<FScriptStep> ExpectVoiceEnd(const FString& Result, const FString& Message, double TimeoutSeconds = 3.0)
	{
		return {
			WaitLog(FString::Printf(TEXT("^Voice \\d+ finished: Result=%s "), *Result), TimeoutSeconds),
			WaitLog(FString::Printf(TEXT("^Voice shown: Idle \\| %s$"), *Message), 0.5),
			Do(TEXT("voice line on screen"), [Message](FContext& Context)
			{
				FString Shown;
				for (TObjectIterator<UUserWidget> It; It; ++It)
				{
					if (It->GetClass()->GetName() == TEXT("AIAgentVoiceWidget") && It->GetWorld() == Context.GetPlayWorld() && It->IsInViewport() && It->WidgetTree)
					{
						const UTextBlock* Line = Cast<UTextBlock>(It->WidgetTree->FindWidget(TEXT("VoiceLine")));
						Shown = Line && It->GetVisibility() != ESlateVisibility::Collapsed ? Line->GetText().ToString() : FString();
					}
				}
				Context.Test.TestTrue(FString::Printf(TEXT("widget shows \"%s\""), *Shown), FRegexMatcher(FRegexPattern(TEXT("^") + Message + TEXT("$")), Shown).FindNext());
			}),
		};
	}

	/** 음성 줄이 실제로 화면 안(아래 절반)에 그려졌다. 화면을 그리는 실행에서만 본다. */
	FScriptStep ExpectVoiceLineOnScreen(const TCHAR* LineName = TEXT("VoiceLine"))
	{
		return Do(FString(LineName) + TEXT(" is inside the screen"), [LineName](FContext& Context)
		{
			if (!IsHudPainted())
			{
				Context.Test.AddInfo(TEXT("no HUD painting, position not checked"));
				return;
			}
			bool bFound = false;
			for (TObjectIterator<UUserWidget> It; It; ++It)
			{
				if (It->GetClass()->GetName() == TEXT("AIAgentVoiceWidget") && It->GetWorld() == Context.GetPlayWorld() && It->IsInViewport())
				{
					bFound = true;
					const FSlateRect Line = It->WidgetTree->FindWidget(LineName)->GetCachedGeometry().GetLayoutBoundingRect();
					const FSlateRect Screen = UWidgetLayoutLibrary::GetViewportWidgetGeometry(Context.GetPlayWorld()).GetLayoutBoundingRect();
					const FString Where = FString::Printf(TEXT("line %s in screen %s"), *Line.ToString(), *Screen.ToString());
					Context.Test.AddInfo(Where);
					Context.Test.TestTrue(Where, Line.GetSize().X > 10.f && FSlateRect::IsRectangleContained(Screen, Line) && Line.Top > Screen.GetCenter().Y);
				}
			}
			Context.Test.TestTrue(TEXT("voice widget exists"), bFound);
		});
	}

	/** 음성 때문에 유료 LLM 요청이 나가면 안 된다. */
	FScriptStep ExpectNoLlmRequest()
	{
		return Do(TEXT("no LLM request"), [](FContext& Context)
		{
			for (const FLogCapture::FLine& Line : Context.Log.GetLines())
			{
				if (FRegexMatcher(FRegexPattern(TEXT("^Request \\d+ started: Profile=")), Line.Text).FindNext())
				{
					Context.Test.AddError(TEXT("LLM request: ") + Line.Text);
				}
			}
		});
	}

	/** 번호를 뺀 명령·계획·단계 시작 로그. 글 명령과 음성 명령을 비교한다. */
	TArray<FString> GetCommandLines(const FContext& Context, int32 First)
	{
		TArray<FString> Out;
		const TArray<FLogCapture::FLine> Lines = Context.Log.GetLines();
		for (int32 Index = First; Index < Lines.Num(); ++Index)
		{
			FRegexMatcher Matcher(FRegexPattern(TEXT("^(Command received: .*|(?:Queue|Step) )(\\d+(/\\d+)? started: .*)?$")), Lines[Index].Text);
			if (Matcher.FindNext())
			{
				FString Rest = Matcher.GetCaptureGroup(2);
				int32 Digits = 0;
				while (Digits < Rest.Len() && FChar::IsDigit(Rest[Digits]))
				{
					++Digits;
				}
				Out.Add(Matcher.GetCaptureGroup(1) + Rest.Mid(Digits));
			}
		}
		return Out;
	}
}

// O1: 말로 한 규칙 명령이 글로 친 것과 같은 명령·계획·단계가 되고 끝까지 실행된다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEVoiceCommandTest, "AgentWingman.PIE.Voice.Command",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEVoiceCommandTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FFakeSpeechServer> Server = MakeShared<FFakeSpeechServer>();
	TSharedRef<int32> First = MakeShared<int32>(0);
	TSharedRef<TArray<FString>> Typed = MakeShared<TArray<FString>>();
	auto Remember = [First]() { return Do(TEXT("remember log position"), [First](FContext& Context) { *First = Context.Log.GetLines().Num(); }); };

	TArray<FScriptStep> Steps = {
		UseFakeServer(Server),
		Remember(),
		Exec(TEXT("AgentWingman.Command 2번 거점으로 가")),
		WaitLog(TEXT("Step \\d+/1 started: MoveToTarget Target=CP_2"), 2.0),
		Do(TEXT("remember typed command"), [First, Typed](FContext& Context) { *Typed = GetCommandLines(Context, *First); }),
		Exec(TEXT("AgentWingman.Command 멈춰")),
		Wait(0.5),
		Remember(),
	};
	Steps.Append(SpeakAs(Server, TEXT("2번 거점으로 가.")));
	Steps.Append({
		WaitLog(TEXT("^Voice shown: Recognizing \\| 인식 중\\.\\.\\.$"), 1.0),
		WaitLog(TEXT("Step \\d+/1 started: MoveToTarget Target=CP_2"), 3.0),
		Do(TEXT("same as typed"), [First, Typed](FContext& Context)
		{
			const FString Spoken = FString::Join(GetCommandLines(Context, *First), TEXT(" | "));
			Context.Test.AddInfo(TEXT("spoken: ") + Spoken);
			Context.Test.TestEqual(TEXT("command, queue and step lines"), Spoken, FString::Join(*Typed, TEXT(" | ")));
			Context.Test.TestEqual(TEXT("three lines"), Typed->Num(), 3);
		}),
	});
	Steps.Append(ExpectVoiceEnd(TEXT("Accepted"), TEXT("나: 2번 거점으로 가")));
	Steps.Append({
		Do(TEXT("request body"), [Server](FContext& Context)
		{
			const FString Body = FString(StringCast<TCHAR>(reinterpret_cast<const UTF8CHAR*>(Server->LastBody.GetData()), FMath::Min(Server->LastBody.Num(), 1200)));
			Context.Test.TestTrue(TEXT("language, audio_ctx, prompt and wav are sent"), Body.Contains(TEXT("\r\n\r\nko\r\n")) && Body.Contains(TEXT("\r\n\r\n768\r\n"))
				&& Body.Contains(TEXT("3번 거점으로 가서 지켜")) && Body.Contains(TEXT("RIFF")));
			// 16kHz 모노 16비트 1초 = 32000바이트.
			Context.Test.TestTrue(FString::Printf(TEXT("about 1s of 16 kHz mono (%d bytes)"), Server->LastBody.Num()), FMath::Abs(Server->LastBody.Num() - 33200) < 1000);
		}),
		// 이동이 끝나는 것과 결과 글자가 사라지는 것(4초)은 어느 쪽이 먼저일지 정해져 있지 않다.
		Until(TEXT("move succeeded and the voice line is gone"), 35.0, [](FContext& Context)
		{
			bool bMoved = false;
			FString Shown;
			for (const FLogCapture::FLine& Line : Context.Log.GetLines())
			{
				bMoved |= Line.Text.StartsWith(TEXT("Queue 3 finished: Result=Success Step=1"));
				if (Line.Text.StartsWith(TEXT("Voice shown: ")))
				{
					Shown = Line.Text;
				}
			}
			return bMoved && Shown == TEXT("Voice shown: Idle | ");
		}),
	});
	// 4번 거점은 없다: 1번으로 고치고 알린다.
	Steps.Append(SpeakAs(Server, TEXT("4번 거점으로 가.")));
	Steps.Append(ExpectVoiceEnd(TEXT("Accepted"), TEXT("나: 1번 거점으로 가 \\(4번을 1번으로 고침\\)")));
	Steps.Append({ Wait(0.3), ExpectVoiceLineOnScreen(), WaitMoving(3.0) });
	// 자음 하나가 다르게 들린 짧은 명령은 규칙 명령으로 고쳐 바로 실행한다.
	Steps.Append(SpeakAs(Server, TEXT("따라봐.")));
	Steps.Add(WaitLog(TEXT("Step \\d+/1 started: MoveToTarget Target=P1"), 3.0));
	Steps.Append(ExpectVoiceEnd(TEXT("Accepted"), TEXT("나: 따라와 \\('따라봐'에서 고침\\)")));
	Steps.Append({ ExpectNoLlmRequest() });
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// 짧은 말에 긴 거점 문장이 나오면 짧은 힌트로 다시 묻는다. 짧은 규칙 명령이 나오면 그것을, 아니면(답이 없어도) 처음 글을 쓴다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEVoiceRecheckTest, "AgentWingman.PIE.Voice.Recheck",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEVoiceRecheckTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FFakeSpeechServer> Server = MakeShared<FFakeSpeechServer>();
	auto Hear = [Server](const TCHAR* First, const TCHAR* Second, bool bHoldSecond)
	{
		return Do(FString::Printf(TEXT("server hears %s, then %s"), First, Second), [Server, First = FString(First), Second = FString(Second), bHoldSecond](FContext&)
		{
			Server->AnswerAll();
			Server->Text = First;
			Server->RecheckText = Second;
			Server->bHoldRecheck = bHoldSecond;
			Server->NumRequests = Server->NumRechecks = 0;
		});
	};
	auto ExpectRequests = [Server](int32 Total, int32 Rechecks)
	{
		return Do(TEXT("count requests"), [Server, Total, Rechecks](FContext& Context)
		{
			Context.Test.TestEqual(TEXT("requests to the speech server"), Server->NumRequests, Total);
			Context.Test.TestEqual(TEXT("requests with the short prompt"), Server->NumRechecks, Rechecks);
		});
	};

	TArray<FScriptStep> Steps = { UseFakeServer(Server), Hear(TEXT("2번 거점으로 가."), TEXT("따라와."), false) };
	Steps.Append(Speak(ETestSound::Word));
	Steps.Add(WaitLog(TEXT("Step \\d+/1 started: MoveToTarget Target=P1"), 3.0));
	Steps.Append(ExpectVoiceEnd(TEXT("Accepted"), TEXT("나: 따라와")));
	Steps.Append({ ExpectRequests(2, 1), ExpectNoLog(TEXT("MoveToTarget Target=CP_")), Hear(TEXT("2번 거점으로 가."), TEXT("이번 것들어가."), false) });
	Steps.Append(Speak(ETestSound::Word));
	Steps.Append(ExpectVoiceEnd(TEXT("Accepted"), TEXT("나: 2번 거점으로 가")));
	Steps.Append({ ExpectRequests(2, 1), Hear(TEXT("3번 거점으로 가."), TEXT("따라와."), true) });
	Steps.Append(Speak(ETestSound::Word));
	Steps.Append(ExpectVoiceEnd(TEXT("Accepted"), TEXT("나: 3번 거점으로 가"), 8.0));
	// 다시 물은 답을 읽지 못해도(따옴표가 JSON을 깨뜨린다) 처음 글을 쓴다.
	Steps.Append({ ExpectRequests(2, 1), Hear(TEXT("2번 거점으로 가."), TEXT("\""), false) });
	Steps.Append(Speak(ETestSound::Word));
	Steps.Append(ExpectVoiceEnd(TEXT("Accepted"), TEXT("나: 2번 거점으로 가")));
	// 지어낸 글은 다시 묻지 않고 버린다.
	Steps.Append({ ExpectRequests(2, 1), Hear(TEXT("- 2번 거점으로 가."), TEXT("따라와."), false) });
	Steps.Append(Speak(ETestSound::Word));
	Steps.Append({ WaitLog(TEXT("^Voice \\d+ finished: Result=Invented "), 3.0), ExpectRequests(1, 0) });
	// 말한 길이가 충분하면 다시 묻지 않는다.
	Steps.Append({ Hear(TEXT("1번 거점으로 가."), TEXT("따라와."), false) });
	Steps.Append(Speak(ETestSound::Voice));
	Steps.Append(ExpectVoiceEnd(TEXT("Accepted"), TEXT("나: 1번 거점으로 가")));
	Steps.Append({ ExpectRequests(1, 0), ExpectNoLlmRequest() });
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// O1: 말로 한 복합 명령이 글로 친 것과 같은 저장된 답을 재생한다(단계 확인은 CompoundReplay와 같다).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEVoiceCompoundTest, "AgentWingman.PIE.Voice.Compound",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEVoiceCompoundTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FFakeSpeechServer> Server = MakeShared<FFakeSpeechServer>();
	TArray<FScriptStep> Command = { UseFakeServer(Server) };
	Command.Append(SpeakAs(Server, FString(CompoundCommand) + TEXT(".")));
	return RunCompoundReplay(*this, FString(), MoveTemp(Command));
}

// O2: 음성이 어떤 이유로 실패해도 이유가 보이고, 하던 행동은 그대로이며, 글 명령은 계속 된다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEVoiceFailuresTest, "AgentWingman.PIE.Voice.Failures",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEVoiceFailuresTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FFakeSpeechServer> Server = MakeShared<FFakeSpeechServer>();
	TArray<FScriptStep> Steps = {
		UseFakeServer(Server),
		ExecMovePlan({ TEXT("CP_3") }),
		WaitMoving(5.0),
	};
	// 이동 중: 말소리 없음, 너무 짧음, 마이크 실패. 서버까지 가지 않는다.
	Steps.Append(Speak(ETestSound::Silence));
	Steps.Append(ExpectVoiceEnd(TEXT("NoVoice"), TEXT("말소리가 없음")));
	Steps.Append(Speak(ETestSound::Short));
	Steps.Append(ExpectVoiceEnd(TEXT("TooShort"), TEXT("너무 짧음: .*")));
	Steps.Append({ SetCVar(TEXT("AgentWingman.Voice.File"), TEXT("Z:/no/such/file.wav")), TalkKey(true) });
	Steps.Append(ExpectVoiceEnd(TEXT("MicFailed"), TEXT("마이크를 열 수 없음")));
	Steps.Append({
		TalkKey(false),
		ExpectMoving(),
		Do(TEXT("nothing sent"), [Server](FContext& Context) { Context.Test.TestEqual(TEXT("requests to the speech server"), Server->NumRequests, 0); }),
		// 나머지는 따라다니는 동안 본다(새 명령이 올 때까지 끝나지 않는다).
		Exec(TEXT("AgentWingman.Command 따라다녀")),
		WaitLog(TEXT("Step \\d+/1 started: FollowTarget"), 2.0),
	});
	TSharedRef<int32> First = MakeShared<int32>(0);
	Steps.Add(Do(TEXT("remember log position"), [First](FContext& Context) { *First = Context.Log.GetLines().Num(); }));

	struct FHeardCase
	{
		const TCHAR* Raw;
		const TCHAR* Result;
		const TCHAR* Message;
	};
	const FHeardCase Heard[] = {
		{ TEXT(""), TEXT("Empty"), TEXT("알아듣지 못함") },
		{ TEXT("-너한테 돌아와.\\n-너한테 돌아와."), TEXT("Invented"), TEXT("알아듣지 못함") },
		{ TEXT("시청해 주셔서 감사합니다."), TEXT("NotCommand"), TEXT("명령으로 알아듣지 못함: \"시청해 주셔서 감사합니다\"") },
		{ TEXT("5번 거점으로 가."), TEXT("UnknownPoint:5"), TEXT("5번 거점은 없음: \"5번 거점으로 가\"") },
	};
	for (const FHeardCase& Case : Heard)
	{
		Steps.Append(SpeakAs(Server, Case.Raw));
		Steps.Append(ExpectVoiceEnd(Case.Result, Case.Message));
	}
	// 답이 오지 않는 서버
	Steps.Add(Do(TEXT("server stops answering"), [Server](FContext&) { Server->bHold = true; }));
	Steps.Append(Speak(ETestSound::Voice));
	Steps.Append(ExpectVoiceEnd(TEXT("TimedOut"), TEXT("음성 인식이 너무 오래 걸림"), 8.0));
	// 꺼진 서버(아무도 듣지 않는 포트)
	Steps.Add(SetCVar(TEXT("AgentWingman.Voice.ServerUrl"), TEXT("http://127.0.0.1:9")));
	Steps.Append(Speak(ETestSound::Voice));
	Steps.Append(ExpectVoiceEnd(TEXT("ServerOff"), TEXT("음성 인식 꺼짐: .*"), 6.0));
	Steps.Append({
		Do(TEXT("the queue was left alone"), [First](FContext& Context)
		{
			const TArray<FLogCapture::FLine> Lines = Context.Log.GetLines();
			for (int32 Index = *First; Index < Lines.Num(); ++Index)
			{
				if (FRegexMatcher(FRegexPattern(TEXT("^(Command received|Queue \\d+|Step \\d+/\\d+ (started|finished))")), Lines[Index].Text).FindNext())
				{
					Context.Test.AddError(TEXT("voice failure changed the queue: ") + Lines[Index].Text);
				}
			}
		}),
		ExpectNoLlmRequest(),
		// 서버가 꺼져 있어도 글 명령은 된다.
		Exec(TEXT("AgentWingman.Command 1번 거점으로 가")),
		WaitLog(TEXT("Step \\d+/1 started: MoveToTarget Target=CP_1"), 2.0),
	});
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// O3: 이 PC가 아닌 주소로는 AllowCloud를 켜도 보내지 않는다. 주소는 없는 도메인이라 검사가 뚫려도 실제로 나가는 곳은 없다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEVoiceLocalOnlyTest, "AgentWingman.PIE.Voice.LocalOnly",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEVoiceLocalOnlyTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TArray<FScriptStep> Steps = { SetCVar(TEXT("AgentWingman.AllowCloud"), TEXT("1")) };
	for (const TCHAR* Url : { TEXT("https://speech.example.invalid"), TEXT("http://127.0.0.1:80@speech.example.invalid"), TEXT("http://localhost.example.invalid:8178") })
	{
		Steps.Add(SetCVar(TEXT("AgentWingman.Voice.ServerUrl"), Url));
		Steps.Append(Speak(ETestSound::Voice));
		Steps.Append(ExpectVoiceEnd(TEXT("NotLocal"), TEXT("인식 서버 주소가 이 PC가 아님")));
	}
	Steps.Append({
		Do(TEXT("nothing sent"), [](FContext& Context)
		{
			for (const FLogCapture::FLine& Line : Context.Log.GetLines())
			{
				if (FRegexMatcher(FRegexPattern(TEXT("^Voice \\d+ sent")), Line.Text).FindNext())
				{
					Context.Test.AddError(TEXT("voice was sent: ") + Line.Text);
				}
			}
		}),
		ExpectNoLlmRequest(),
	});
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// O5: 인식 중에 다시 말하면 앞 답은 실행되지 않는다. 창 포커스를 잃거나 플레이어가 죽어도 이어진다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEVoiceInterruptTest, "AgentWingman.PIE.Voice.Interrupt",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEVoiceInterruptTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FFakeSpeechServer> Server = MakeShared<FFakeSpeechServer>();
	auto WaitRequests = [Server](int32 Count) { return Until(FString::Printf(TEXT("%d requests at the server"), Count), 3.0, [Server, Count](FContext&) { return Server->NumRequests >= Count; }); };

	TArray<FScriptStep> Steps = { UseFakeServer(Server), Do(TEXT("server holds answers"), [Server](FContext&) { Server->bHold = true; }) };
	// 다시 말하기
	Steps.Append(Speak(ETestSound::Voice));
	Steps.Add(WaitRequests(1));
	Steps.Append(Speak(ETestSound::Voice));
	Steps.Add(WaitRequests(2));
	Steps.Add(Do(TEXT("answer both"), [Server](FContext&)
	{
		Server->Answer(TEXT("3번 거점으로 가."));
		Server->Answer(TEXT("1번 거점으로 가."));
	}));
	Steps.Append(ExpectVoiceEnd(TEXT("Accepted"), TEXT("나: 1번 거점으로 가")));
	Steps.Append({
		Wait(1.0),
		Do(TEXT("first voice was replaced"), [](FContext& Context)
		{
			const TArray<FLogCapture::FLine> Lines = Context.Log.GetLines();
			Context.Test.TestTrue(TEXT("voice 1 is Replaced"), Lines.ContainsByPredicate([](const FLogCapture::FLine& Line) { return Line.Text.StartsWith(TEXT("Voice 1 finished: Result=Replaced")); }));
		}),
		ExpectNoLog(TEXT("Command received: Text=\"3번 거점으로 가\"")),
		// 녹음 중 포커스 상실: 엔진이 키를 비우면 뗀 것과 같다.
		UseSound(ETestSound::Voice),
		Do(TEXT("server answers"), [Server](FContext&) { Server->bHold = false; Server->Text = TEXT("2번 거점으로 가."); }),
		TalkKey(true),
		WaitLog(TEXT("^Voice shown: Listening"), 1.0),
		Do(TEXT("lose focus"), [](FContext& Context) { Context.GetPlayWorld()->GetFirstPlayerController()->FlushPressedKeys(); }),
	});
	Steps.Append(ExpectVoiceEnd(TEXT("Accepted"), TEXT("나: 2번 거점으로 가")));
	// 녹음 중에 플레이어가 죽고, 죽은 채로 떼어 인식까지 간다.
	Steps.Append({
		TalkKey(true),
		WaitLog(TEXT("^Voice shown: Listening"), 1.0),
		Exec(TEXT("AgentWingman.Debug.KillTarget P1")),
		Until(TEXT("player is dead"), 3.0, [](FContext& Context)
		{
			const ULyraHealthComponent* Health = ULyraHealthComponent::FindHealthComponent(GetPlayerPawn(Context));
			return !Health || Health->IsDeadOrDying();
		}),
		Do(TEXT("server will hear: stop"), [Server](FContext&) { Server->Text = TEXT("멈춰."); }),
		TalkKey(false),
	});
	Steps.Append(ExpectVoiceEnd(TEXT("Accepted"), TEXT("나: 멈춰")));
	Steps.Add(ExpectNoLlmRequest());
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

namespace AgentWingman::PIETests
{
	/** 음성이 진행 중일 때 PIE를 끝낸다. 늦은 답이 와도 죽지 않아야 한다. */
	bool RunVoiceEndPIE(FAutomationTestBase& Test, bool bRecognizing)
	{
		TSharedRef<FFakeSpeechServer> Server = MakeShared<FFakeSpeechServer>();
		TArray<FScriptStep> Steps = {
			UseFakeServer(Server),
			Do(TEXT("server holds answers"), [Server](FContext&) { Server->bHold = true; }),
			UseSound(ETestSound::Voice),
			TalkKey(true),
			WaitLog(TEXT("^Voice shown: Listening"), 1.0),
		};
		if (bRecognizing)
		{
			Steps.Append({ TalkKey(false), Until(TEXT("request at the server"), 3.0, [Server](FContext&) { return Server->NumRequests == 1; }) });
		}
		Steps.Append({
			Do(TEXT("end PIE"), [](FContext&) { GEditor->RequestEndPlayMap(); }),
			WaitLog(TEXT("^Voice 1 finished: Result=Ended"), 10.0),
			Until(TEXT("PIE world gone"), 20.0, [](FContext& Context) { return Context.GetPlayWorld() == nullptr; }),
			Do(TEXT("late answer"), [Server](FContext&) { Server->Answer(TEXT("멈춰.")); }),
			Wait(1.0),
			ExpectNoLog(TEXT("Command received")),
		});
		RunInPIE(Test, MoveTemp(Steps));
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEVoiceEndListeningTest, "AgentWingman.PIE.Voice.EndWhileListening",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAIAgentPIEVoiceEndListeningTest::RunTest(const FString& Parameters) { return AgentWingman::PIETests::RunVoiceEndPIE(*this, false); }

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEVoiceEndRecognizingTest, "AgentWingman.PIE.Voice.EndWhileRecognizing",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAIAgentPIEVoiceEndRecognizingTest::RunTest(const FString& Parameters) { return AgentWingman::PIETests::RunVoiceEndPIE(*this, true); }

// O6: 키를 떼지 않아도 10초에 끊고 인식한다. 계속 누르고 있어도 다시 듣지 않고, 뗐다가 누르면 다시 듣는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEVoiceMaxLengthTest, "AgentWingman.PIE.Voice.MaxLength",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEVoiceMaxLengthTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FFakeSpeechServer> Server = MakeShared<FFakeSpeechServer>();
	TSharedRef<double> StartSeconds = MakeShared<double>(0.0);
	TArray<FScriptStep> Steps = {
		UseFakeServer(Server),
		Do(TEXT("server answers"), [Server](FContext&) { Server->Text = TEXT("멈춰."); }),
		UseSound(ETestSound::Voice),
		TalkKey(true),
		WaitLog(TEXT("^Voice shown: Listening"), 1.0),
		Do(TEXT("remember start"), [StartSeconds](FContext& Context) { *StartSeconds = Context.LastMatchSeconds; }),
		WaitLog(TEXT("^Voice shown: Recognizing"), 25.0),
		Do(TEXT("cut at 10s"), [StartSeconds](FContext& Context)
		{
			const double Elapsed = Context.LastMatchSeconds - *StartSeconds;
			Context.Test.TestTrue(FString::Printf(TEXT("cut after %.2fs, expected about 10s"), Elapsed), FMath::IsNearlyEqual(Elapsed, 10.0, 0.5));
		}),
	};
	Steps.Append(ExpectVoiceEnd(TEXT("Accepted"), TEXT("나: 멈춰")));
	Steps.Append({ Wait(1.5), ExpectNoLog(TEXT("Voice 2 ")), TalkKey(false), Wait(0.2) });
	Steps.Append(Speak(ETestSound::Voice));
	Steps.Append(ExpectVoiceEnd(TEXT("Accepted"), TEXT("나: 멈춰")));
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

namespace AgentWingman::PIETests
{
	/** 게임이 HTTP로 부르는 가짜 음성 합성 서버. 어떤 글이든 1초짜리 같은 소리를 준다. */
	class FFakeReplyServer
	{
	public:
		FFakeReplyServer()
		{
			Port = 20000 + FPlatformProcess::GetCurrentProcessId() % 20000;
			Router = FHttpServerModule::Get().GetHttpRouter(Port, true);
			if (Router)
			{
				Route = Router->BindRoute(FHttpPath(TEXT("/v1/audio/speech")), EHttpServerRequestVerbs::VERB_POST,
					FHttpRequestHandler::CreateLambda([this](const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete)
					{
						++NumRequests;
						LastBody = FString(StringCast<TCHAR>(reinterpret_cast<const UTF8CHAR*>(Request.Body.GetData()), Request.Body.Num()));
						Waiting.Add(OnComplete);
						if (!bHold)
						{
							AnswerAll();
						}
						return true;
					}));
				FHttpServerModule::Get().StartAllListeners();
			}
		}
		~FFakeReplyServer()
		{
			if (Router && Route)
			{
				Router->UnbindRoute(Route);
			}
		}

		void AnswerAll()
		{
			for (const FHttpResultCallback& OnComplete : Waiting)
			{
				TUniquePtr<FHttpServerResponse> Response = FHttpServerResponse::Create(TArray<uint8>(Audio), TEXT("audio/wav"));
				Response->Code = Code;
				OnComplete(MoveTemp(Response));
			}
			Waiting.Reset();
		}

		FString GetUrl() const { return FString::Printf(TEXT("http://127.0.0.1:%u"), Port); }
		bool IsReady() const { return Route.IsValid(); }

		TArray<uint8> Audio;
		EHttpServerResponseCodes Code = EHttpServerResponseCodes::Ok;
		/** true면 AnswerAll을 부를 때까지 답하지 않는다. */
		bool bHold = false;
		int32 NumRequests = 0;
		FString LastBody;

	private:
		uint32 Port = 0;
		TSharedPtr<IHttpRouter> Router;
		FHttpRouteHandle Route;
		TArray<FHttpResultCallback> Waiting;
	};

	/** 음성 대답을 켜고 가짜 합성 서버를 쓰게 한다. */
	FScriptStep UseFakeReplyServer(TSharedRef<FFakeReplyServer> Server)
	{
		return Do(TEXT("use the fake reply voice server"), [Server](FContext& Context)
		{
			Context.Test.AddExpectedErrorPlain(TEXT("socket_send_failure"), EAutomationExpectedErrorFlags::Contains, -1);
			const bool bLoaded = FFileHelper::LoadFileToArray(Server->Audio, *WriteTestSound(ETestSound::Voice));
			if (!bLoaded || !Server->IsReady() || !Context.CVars.Set(TEXT("AgentWingman.Voice.ReplyServerUrl"), Server->GetUrl()) || !Context.CVars.Set(TEXT("AgentWingman.Voice.Reply"), TEXT("1")))
			{
				Context.Fail(TEXT("condition not met: fake reply voice server did not start (not a verdict)"));
			}
		});
	}

	FScriptStep HoldReplies(TSharedRef<FFakeReplyServer> Server, bool bHold)
	{
		return Do(bHold ? TEXT("reply server holds answers") : TEXT("reply server answers"), [Server, bHold](FContext&) { Server->bHold = bHold; });
	}

	/** 동료가 소리를 내고 있다(오디오 렌더 스레드가 첫 소리를 가져갔다). */
	FScriptStep WaitSpeaking() { return WaitLog(TEXT("^Speech \\d+ started: FirstSoundMs="), 3.0); }

	FScriptStep WaitSpeechEnd(const FString& Result, double TimeoutSeconds = 3.0)
	{
		return WaitLog(FString::Printf(TEXT("^Speech \\d+ finished: Result=%s "), *Result), TimeoutSeconds);
	}

	/** 멈추라고 한 뒤 0.1초 안에 렌더 스레드가 소리를 더 가져가지 않게 됐다. */
	TArray<FScriptStep> ExpectSilentSoon()
	{
		return {
			WaitLog(TEXT("^Speech \\d+ silent: LastSoundAfterStopMs="), 2.0),
			Do(TEXT("silent within 100 ms"), [](FContext& Context)
			{
				const FString Line = Context.Log.GetLines()[Context.Cursor - 1].Text;
				const double Ms = FCString::Atod(*Line.RightChop(Line.Find(TEXT("LastSoundAfterStopMs=")) + 21));
				Context.Test.TestTrue(Line, Ms <= 100.0);
			}),
		};
	}

	FScriptStep ExpectSpokenBody(TSharedRef<FFakeReplyServer> Server, const FString& Text)
	{
		return Do(TEXT("server was asked to say: ") + Text, [Server, Text](FContext& Context)
		{
			Context.Test.TestTrue(FString::Printf(TEXT("request %s says \"%s\""), *Server->LastBody, *Text), Server->LastBody.Contains(FString::Printf(TEXT("\"input\":\"%s\""), *Text)) && Server->LastBody.Contains(TEXT("\"lang\":\"ko\"")));
		});
	}

	/** 화면 아래 자막의 동료 줄. 보이지 않으면 빈 글. */
	FString GetWingmanLine(const FContext& Context, bool* bOutProblem = nullptr)
	{
		for (TObjectIterator<UUserWidget> It; It; ++It)
		{
			if (It->GetClass()->GetName() == TEXT("AIAgentVoiceWidget") && It->GetWorld() == Context.GetPlayWorld() && It->IsInViewport() && It->WidgetTree)
			{
				const UTextBlock* Line = Cast<UTextBlock>(It->WidgetTree->FindWidget(TEXT("WingmanLine")));
				if (Line && It->IsVisible() && Line->GetVisibility() != ESlateVisibility::Collapsed)
				{
					if (bOutProblem)
					{
						const FLinearColor Color = Line->GetColorAndOpacity().GetSpecifiedColor();
						*bOutProblem = Color.R > Color.G;
					}
					return Line->GetText().ToString();
				}
			}
		}
		return FString();
	}

	FScriptStep ExpectWingmanLine(const FString& Text, bool bProblem = false)
	{
		return Do(TEXT("wingman line: ") + Text, [Text, bProblem](FContext& Context)
		{
			bool bShownProblem = false;
			Context.Test.TestEqual(TEXT("wingman line on screen"), GetWingmanLine(Context, &bShownProblem), Text.IsEmpty() ? FString() : TEXT("동료: ") + Text);
			Context.Test.TestEqual(TEXT("shown as a problem"), bShownProblem, bProblem);
		});
	}

	FScriptStep WaitWingmanLineGone(double TimeoutSeconds)
	{
		return Until(TEXT("wingman line is gone"), TimeoutSeconds, [](FContext& Context) { return GetWingmanLine(Context).IsEmpty(); });
	}

	/** 화면 글자에 동료의 말이 있다. */
	FScriptStep ExpectReplyOnScreen(const FString& Text)
	{
		// 말하기는 글을 띄운 바로 뒤, 같은 호출 안에서 끝날 수도 있다. 커서를 옮기지 않고 마지막 글을 본다.
		return Do(TEXT("reply text on screen: ") + Text, [Text](FContext& Context)
		{
			const TArray<FLogCapture::FLine> Lines = Context.Log.GetLines();
			const int32 Last = Lines.FindLastByPredicate([](const FLogCapture::FLine& Line) { return Line.Text.StartsWith(TEXT("Screen text: ")); });
			Context.Test.TestEqual(TEXT("last screen text"), Last == INDEX_NONE ? FString() : Lines[Last].Text, TEXT("Screen text: ") + Text);
		});
	}

	/** First 뒤로 나온 "Speech ... Text" 로그 줄의 수. */
	FScriptStep ExpectSpeechLines(const FString& Pattern, int32 Count)
	{
		return Do(FString::Printf(TEXT("%d lines of /%s/"), Count, *Pattern), [Pattern, Count](FContext& Context)
		{
			int32 Found = 0;
			for (const FLogCapture::FLine& Line : Context.Log.GetLines())
			{
				Found += FRegexMatcher(FRegexPattern(Pattern), Line.Text).FindNext();
			}
			Context.Test.TestEqual(TEXT("lines of ") + Pattern, Found, Count);
		});
	}
}

// 글·음성 규칙 명령, 시작하자마자 실패, 거절의 대답을 끝까지 말한다. 실행 도중의 실패는 말하지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEReplySpeakTest, "AgentWingman.PIE.Reply.Speak",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEReplySpeakTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FFakeSpeechServer> Ears = MakeShared<FFakeSpeechServer>();
	TSharedRef<FFakeReplyServer> Server = MakeShared<FFakeReplyServer>();
	TArray<FScriptStep> Steps = {
		UseFakeServer(Ears),
		UseFakeReplyServer(Server),
		Exec(TEXT("AgentWingman.Command 2번 거점으로 가")),
		// 움직임은 소리를 기다리지 않는다.
		WaitLog(TEXT("Step \\d+/1 started: MoveToTarget Target=CP_2"), 0.5),
		ExpectReplyOnScreen(TEXT("2번 거점으로 갈게.")),
		WaitSpeaking(),
		ExpectSpokenBody(Server, TEXT("이번 거점으로 갈게.")),
		WaitSpeechEnd(TEXT("Spoken")),
		Do(TEXT("whole sound was played"), [](FContext& Context)
		{
			const TArray<FLogCapture::FLine> Lines = Context.Log.GetLines();
			const int32 Started = Lines.FindLastByPredicate([](const FLogCapture::FLine& Line) { return Line.Text.Contains(TEXT(" started: FirstSoundMs=")); });
			const double Seconds = Started == INDEX_NONE ? 0.0 : Context.LastMatchSeconds - Lines[Started].Seconds;
			Context.Test.TestTrue(FString::Printf(TEXT("1s of sound ended after %.2fs"), Seconds), Seconds > 0.9 && Seconds < 1.8);
		}),
	};
	// 말로 한 규칙 명령: 대답이 음성 인식이 끝나기 전, 같은 호출 안에서 온다.
	Steps.Append(SpeakAs(Ears, TEXT("멈춰.")));
	Steps.Append({
		WaitLog(TEXT("^Voice \\d+ finished: Result=Accepted "), 3.0),
		WaitSpeechEnd(TEXT("Spoken")),
		ExpectSpokenBody(Server, TEXT("멈출게.")),
		// 실행 전 거절
		Exec(TEXT("AgentWingman.Debug.Plan {\"reply\":\"ok\",\"steps\":[{\"action\":\"MoveToTarget\",\"targetId\":\"CP_9\"}]}")),
		WaitLog(TEXT("Plan rejected: Reason=UnknownTarget"), 1.0),
		WaitSpeechEnd(TEXT("Spoken")),
		ExpectSpokenBody(Server, TEXT("그건 안 되겠어. 누구한테, 어디로인지 모르겠어.")),
		// 실행 도중의 실패는 화면에만
		SetCVar(TEXT("AgentWingman.Debug.StepMaxSeconds"), TEXT("3")),
		ExecPlan(TEXT("{\"action\":\"MoveToTarget\",\"targetId\":\"CP_3\"}")),
		WaitSpeechEnd(TEXT("Spoken")),
		WaitLog(TEXT("Queue \\d+ finished: Result=Failed"), 6.0),
		Wait(0.5),
		ExpectSpeechLines(TEXT("^Speech \\d+ requested: "), 4),
		ExpectSpeechLines(TEXT("^Speech \\d+ finished: Result=Spoken "), 4),
		ExpectNoLlmRequest(),
	});
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// M3.14 잡담. LLM 대신 이 프로세스의 가짜 서버를 쓴다. 실제 모델의 말투와 내용은 여기서 보지 않는다.
// ---------------------------------------------------------------------------------------------------------------------
namespace AgentWingman::PIETests
{
	/** 플러그인 설정의 메모리 값만 바꾸고 소멸할 때 되돌린다(SaveConfig를 부르지 않는다). 런타임 모듈을 링크하지 않아 이름으로 찾는다. */
	class FScopedPluginSettings
	{
	public:
		~FScopedPluginSettings()
		{
			if (UObjectInitialized())
			{
				for (const TPair<FString, FString>& Pair : Originals)
				{
					Import(Pair.Key, Pair.Value);
				}
			}
		}

		FString Get(const FString& Name) const
		{
			FString Value;
			UObject* Settings = Find();
			if (const FProperty* Property = Settings ? Settings->GetClass()->FindPropertyByName(*Name) : nullptr)
			{
				Property->ExportText_InContainer(0, Value, Settings, nullptr, Settings, PPF_None);
			}
			return Value;
		}

		bool Set(const FString& Name, const FString& Value)
		{
			if (!Originals.Contains(Name))
			{
				Originals.Add(Name, Get(Name));
			}
			return Import(Name, Value);
		}

	private:
		static UObject* Find()
		{
			const UClass* Class = FindObject<UClass>(nullptr, TEXT("/Script/AgentWingmanRuntime.AIAgentSettings"));
			return Class ? Class->GetDefaultObject() : nullptr;
		}

		static bool Import(const FString& Name, const FString& Value)
		{
			UObject* Settings = Find();
			const FProperty* Property = Settings ? Settings->GetClass()->FindPropertyByName(*Name) : nullptr;
			return Property && Property->ImportText_InContainer(*Value, Settings, Settings, PPF_None) != nullptr;
		}

		TMap<FString, FString> Originals;
	};

	/** Chat Completions에 답하는 가짜 LLM. 이 서버를 가리키는 프로필을 메모리에만 넣고, 사라질 때 설정을 되돌린다. */
	class FFakeChatServer
	{
	public:
		FFakeChatServer()
		{
			const uint32 Port = 20000 + FPlatformProcess::GetCurrentProcessId() % 20000;
			Router = FHttpServerModule::Get().GetHttpRouter(Port, true);
			if (Router)
			{
				Route = Router->BindRoute(FHttpPath(TEXT("/llm/chat/completions")), EHttpServerRequestVerbs::VERB_POST,
					FHttpRequestHandler::CreateLambda([this](const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete)
					{
						Bodies.Add(FString(StringCast<TCHAR>(reinterpret_cast<const UTF8CHAR*>(Request.Body.GetData()), Request.Body.Num())));
						Waiting.Add(OnComplete);
						if (!bHold)
						{
							AnswerLast();
						}
						return true;
					}));
				FHttpServerModule::Get().StartAllListeners();
			}

			// 원래 목록 "((...),(...))"의 끝에 둘을 더한다. FakeCloud는 없는 도메인이라 AllowCloud 검사가 뚫려도 실제로 나가는 곳은 없다.
			const FString Old = Settings.Get(TEXT("Profiles"));
			bProfilesSet = Old.EndsWith(TEXT("))")) && Settings.Set(TEXT("Profiles"), Old.LeftChop(1) + FString::Printf(
				TEXT(",(Name=\"FakeChat\",BaseUrl=\"http://127.0.0.1:%u/llm\",Model=\"fake\"),(Name=\"FakeCloud\",BaseUrl=\"https://agentwingman.invalid/v1\",Model=\"fake\"))"), Port));
		}
		~FFakeChatServer()
		{
			if (Router && Route)
			{
				Router->UnbindRoute(Route);
			}
		}

		bool IsReady() const { return Route.IsValid() && bProfilesSet; }

		/** 기다리는 요청 중 가장 나중 것에 답한다. */
		void AnswerLast()
		{
			if (!Waiting.IsEmpty())
			{
				TUniquePtr<FHttpServerResponse> Response = FHttpServerResponse::Create(FString::Printf(TEXT("{\"choices\":[{\"message\":%s}]}"), *Message), TEXT("application/json"));
				Response->Code = Code;
				Waiting.Pop()(MoveTemp(Response));
			}
		}

		FScopedPluginSettings Settings;
		/** true면 AnswerLast를 부를 때까지 답하지 않는다. */
		bool bHold = false;
		/** 답의 message 객체(JSON). */
		FString Message;
		EHttpServerResponseCodes Code = EHttpServerResponseCodes::Ok;
		TArray<FString> Bodies;

	private:
		TSharedPtr<IHttpRouter> Router;
		FHttpRouteHandle Route;
		TArray<FHttpResultCallback> Waiting;
		bool bProfilesSet = false;
	};

	FScriptStep UseFakeChatServer(TSharedRef<FFakeChatServer> Server)
	{
		return Do(TEXT("use the fake LLM"), [Server](FContext& Context)
		{
			if (!Server->IsReady() || !Context.CVars.Set(TEXT("AgentWingman.Provider"), TEXT("FakeChat")))
			{
				Context.Fail(TEXT("condition not met: fake LLM did not start (not a verdict)"));
			}
		});
	}

	FScriptStep AnswerChat(TSharedRef<FFakeChatServer> Server, const FString& Message, EHttpServerResponseCodes Code = EHttpServerResponseCodes::Ok)
	{
		return Do(TEXT("the LLM will answer: ") + Message, [Server, Message, Code](FContext&)
		{
			Server->Message = Message;
			Server->Code = Code;
		});
	}

	FString TextMessage(const FString& Text) { return FString::Printf(TEXT("{\"role\":\"assistant\",\"content\":\"%s\"}"), *Text); }

	FScriptStep ExpectChatRequests(TSharedRef<FFakeChatServer> Server, int32 Count)
	{
		return Do(FString::Printf(TEXT("%d LLM requests"), Count), [Server, Count](FContext& Context) { Context.Test.TestEqual(TEXT("LLM requests"), Server->Bodies.Num(), Count); });
	}

	/** First 뒤로 명령·큐·단계가 바뀌지 않았다. */
	FScriptStep ExpectQueueUntouched(TSharedRef<int32> First)
	{
		return Do(TEXT("chat left the queue alone"), [First](FContext& Context)
		{
			const TArray<FLogCapture::FLine> Lines = Context.Log.GetLines();
			for (int32 Index = *First; Index < Lines.Num(); ++Index)
			{
				if (FRegexMatcher(FRegexPattern(TEXT("^(Command received|Queue \\d+|Step \\d+/\\d+ (started|finished))")), Lines[Index].Text).FindNext())
				{
					Context.Test.AddError(TEXT("chat changed the queue: ") + Lines[Index].Text);
				}
			}
		});
	}
}

// 명령 낱말이 없는 말은 행동 도구 없이 묻고 대답만 한다. LLM이 계획을 돌려줘도 움직이지 않는다. 하던 따라다니기는 그대로다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEChatTalkTest, "AgentWingman.PIE.Chat.Talk",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEChatTalkTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FFakeSpeechServer> Ears = MakeShared<FFakeSpeechServer>();
	TSharedRef<FFakeReplyServer> Voice = MakeShared<FFakeReplyServer>();
	TSharedRef<FFakeChatServer> Llm = MakeShared<FFakeChatServer>();
	TSharedRef<int32> First = MakeShared<int32>(0);
	TArray<FScriptStep> Steps = {
		UseFakeServer(Ears),
		UseFakeReplyServer(Voice),
		UseFakeChatServer(Llm),
		Exec(TEXT("AgentWingman.Command 따라다녀")),
		WaitLog(TEXT("Step \\d+/1 started: FollowTarget"), 2.0),
		WaitSpeechEnd(TEXT("Spoken")),
		Do(TEXT("remember log position"), [First](FContext& Context) { *First = Context.Log.GetLines().Num(); }),
		AnswerChat(Llm, TextMessage(TEXT("좋아,\\n뒤는 나한테 맡겨."))),
	};
	Steps.Append(SpeakAs(Ears, TEXT("오늘 잘하자. 날씨는 어때?")));
	Steps.Append(ExpectVoiceEnd(TEXT("Chat"), TEXT("나: 오늘 잘하자 날씨는 어때")));
	Steps.Append({
		WaitSpeechEnd(TEXT("Spoken")),
		ExpectReplyOnScreen(TEXT("좋아, 뒤는 나한테 맡겨.")),
		ExpectSpokenBody(Voice, TEXT("좋아, 뒤는 나한테 맡겨.")),
		Do(TEXT("request has no action tool"), [Llm](FContext& Context)
		{
			const FString Body = Llm->Bodies.IsEmpty() ? FString() : Llm->Bodies.Last();
			Context.Test.TestTrue(TEXT("sends what was heard"), Body.Contains(TEXT("Player says: 오늘 잘하자 날씨는 어때")));
			Context.Test.TestTrue(TEXT("sends the world context"), Body.Contains(TEXT("CP_1")));
			Context.Test.TestFalse(TEXT("no tools"), Body.Contains(TEXT("submit_plan")) || Body.Contains(TEXT("\"tools\"")));
		}),
		// 도구를 주지 않았는데 계획이 온 경우: 말만 쓴다.
		AnswerChat(Llm, TEXT("{\"role\":\"assistant\",\"tool_calls\":[{\"id\":\"1\",\"type\":\"function\",\"function\":{\"name\":\"submit_plan\",\"arguments\":\"{\\\"reply\\\":\\\"응, 듣고 있어.\\\",\\\"steps\\\":[{\\\"action\\\":\\\"MoveToTarget\\\",\\\"targetId\\\":\\\"CP_3\\\"}]}\"}}]}")),
		Exec(TEXT("AgentWingman.Chat 심심하다")),
		WaitLog(TEXT("^Chat plan ignored: Steps=1 "), 3.0),
		WaitSpeechEnd(TEXT("Spoken")),
		ExpectReplyOnScreen(TEXT("응, 듣고 있어.")),
		// 긴 대답은 문장 끝에서 자른다(기본 80자).
		AnswerChat(Llm, TextMessage(TEXT("첫 문장은 여기까지야. ") + FString::ChrN(90, TEXT('가')))),
		Exec(TEXT("AgentWingman.Chat 심심하다")),
		WaitSpeechEnd(TEXT("Spoken")),
		ExpectReplyOnScreen(TEXT("첫 문장은 여기까지야.")),
		// 서버 오류
		AnswerChat(Llm, TextMessage(TEXT("x")), EHttpServerResponseCodes::ServerError),
		Exec(TEXT("AgentWingman.Chat 심심하다")),
		WaitLog(TEXT("^Request \\d+ failed: Provider=FakeChat Reason=HttpStatus Status=500"), 3.0),
		WaitSpeechEnd(TEXT("Spoken")),
		ExpectReplyOnScreen(TEXT("지금은 대답하기 어려워. Reason=HttpStatus")),
		ExpectSpokenBody(Voice, TEXT("지금은 대답하기 어려워.")),
		// 머리 위에는 하던 행동이 그대로 보인다.
		ExpectSpeechLines(TEXT("^Status shown: .*실패"), 0),
		ExpectChatRequests(Llm, 4),
		// 잡담에는 "라져!"를 띄우지 않는다. 하나는 처음의 "따라다녀".
		ExpectSpeechLines(TEXT("^Screen text: 라져!"), 1),
		ExpectQueueUntouched(First),
	});
	// 명령 낱말이 있으면 지금처럼 명령으로 보낸다(도구 있음).
	Steps.Add(AnswerChat(Llm, TextMessage(TEXT("거기는 몰라."))));
	Steps.Append(SpeakAs(Ears, TEXT("저기 지켜.")));
	Steps.Append(ExpectVoiceEnd(TEXT("Accepted"), TEXT("나: 저기 지켜")));
	Steps.Append({
		WaitSpeechEnd(TEXT("Spoken")),
		Do(TEXT("command request has the tool"), [Llm](FContext& Context) { Context.Test.TestTrue(TEXT("submit_plan is sent"), Llm->Bodies.Num() == 5 && Llm->Bodies.Last().Contains(TEXT("submit_plan"))); }),
		// 명령의 답을 기다리는 중에 잡담을 해도 두 대답을 모두 말한다.
		Do(TEXT("the LLM holds answers"), [Llm](FContext&) { Llm->bHold = true; }),
		Exec(TEXT("AgentWingman.Command 저기 지켜")),
		Exec(TEXT("AgentWingman.Chat 심심하다")),
		Until(TEXT("both requests arrived"), 3.0, [Llm](FContext&) { return Llm->Bodies.Num() == 7; }),
		AnswerChat(Llm, TextMessage(TEXT("나도 그래."))),
		Do(TEXT("answer the chat"), [Llm](FContext&) { Llm->AnswerLast(); }),
		WaitSpeechEnd(TEXT("Spoken")),
		ExpectSpokenBody(Voice, TEXT("나도 그래.")),
		AnswerChat(Llm, TextMessage(TEXT("어디 말이야?"))),
		Do(TEXT("answer the command"), [Llm](FContext&) { Llm->AnswerLast(); }),
		WaitSpeechEnd(TEXT("Spoken")),
		ExpectSpokenBody(Voice, TEXT("어디 말이야?")),
	});
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// 최근 3번 나눈 잡담을 다음 잡담에 함께 보낸다. 대답하지 못한 말과 명령은 넣지 않고, 0이면 끈다. 녹화는 앞의 말까지 같을 때만 재생한다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEChatMemoryTest, "AgentWingman.PIE.Chat.Memory",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEChatMemoryTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FFakeChatServer> Llm = MakeShared<FFakeChatServer>();
	// 이 시험이 저장한 녹화만 끝날 때 지운다.
	struct FRecordedFile
	{
		FString Path;
		~FRecordedFile() { if (!Path.IsEmpty()) { IFileManager::Get().Delete(*Path); } }
	};
	TSharedRef<FRecordedFile> Recorded = MakeShared<FRecordedFile>();
	TArray<FScriptStep> Steps = { UseFakeChatServer(Llm) };
	// 말하고 답을 기다린 뒤, 요청에 든 앞의 말을 순서대로 비교한다.
	auto Talk = [&Steps, Llm](const FString& Command, const FString& Text, const FString& Answer, const FString& Expected, EHttpServerResponseCodes Code = EHttpServerResponseCodes::Ok)
	{
		Steps.Append({
			AnswerChat(Llm, TextMessage(Answer), Code),
			Exec(Command + TEXT(" ") + Text),
			WaitLog(TEXT("^Request \\d+ (done|failed): Provider=FakeChat"), 3.0),
			Do(TEXT("memory sent with: ") + Text, [Llm, Text, Expected](FContext& Context)
			{
				FString Sent;
				FRegexMatcher Matcher(FRegexPattern(TEXT("\"content\":\\s*\"(?:Player says: )?([QA]\\d)\"")), Llm->Bodies.IsEmpty() ? FString() : Llm->Bodies.Last());
				while (Matcher.FindNext())
				{
					Sent += Matcher.GetCaptureGroup(1);
				}
				Context.Test.TestEqual(TEXT("memory sent with ") + Text, Sent, Expected);
			}),
		});
	};
	const FString Chat = TEXT("AgentWingman.Chat");
	Talk(Chat, TEXT("Q1"), TEXT("A1"), TEXT(""));
	Talk(Chat, TEXT("Q2"), TEXT("A2"), TEXT("Q1A1"));
	Talk(Chat, TEXT("Q3"), TEXT("A3"), TEXT("Q1A1Q2A2"));
	Talk(Chat, TEXT("Q4"), TEXT("A4"), TEXT("Q1A1Q2A2Q3A3"));
	// 네 번째부터 가장 오래된 말이 빠진다. 실패한 Q5는 남지 않는다.
	Talk(Chat, TEXT("Q5"), TEXT("A5"), TEXT("Q2A2Q3A3Q4A4"), EHttpServerResponseCodes::ServerError);
	Talk(TEXT("AgentWingman.Command"), TEXT("저기 지켜"), TEXT("A6"), TEXT(""));
	Talk(Chat, TEXT("Q7"), TEXT("A7"), TEXT("Q2A2Q3A3Q4A4"));

	auto Remember = [Llm](int32 Turns)
	{
		return Do(FString::Printf(TEXT("ChatMemoryTurns=%d"), Turns), [Llm, Turns](FContext& Context)
		{
			if (!Llm->Settings.Set(TEXT("ChatMemoryTurns"), FString::FromInt(Turns)))
			{
				Context.Fail(TEXT("condition not met: cannot change ChatMemoryTurns (not a verdict)"));
			}
		});
	};
	// 끄면 바로 다음 말부터 보내지 않는다.
	Steps.Add(Remember(0));
	Talk(Chat, TEXT("Q8"), TEXT("A8"), TEXT(""));
	Talk(Chat, TEXT("Q9"), TEXT("A9"), TEXT(""));

	// 녹화와 재생: 앞의 말이 Q1인 Q2만 저장했으므로, 같은 순서로 말하면 재생되고 다르면 없다.
	Steps.Append({ Remember(1), SetCVar(TEXT("AgentWingman.Replay.PluginOnly"), TEXT("0")), SetCVar(TEXT("AgentWingman.Record"), TEXT("0")) });
	Talk(Chat, TEXT("Q1"), TEXT("A1"), TEXT(""));
	Steps.Add(SetCVar(TEXT("AgentWingman.Record"), TEXT("1")));
	Talk(Chat, TEXT("Q2"), TEXT("A2"), TEXT("Q1A1"));
	Steps.Append({
		SetCVar(TEXT("AgentWingman.Record"), TEXT("0")),
		Do(TEXT("find the recording"), [Recorded](FContext& Context)
		{
			for (const FLogCapture::FLine& Line : Context.Log.GetLines())
			{
				FRegexMatcher Matcher(FRegexPattern(TEXT("^Recorded chat_\\w+ -> (.*\\.json) \\(")), Line.Text);
				if (Matcher.FindNext())
				{
					Recorded->Path = Matcher.GetCaptureGroup(1);
				}
			}
			Context.Test.TestFalse(TEXT("chat was recorded"), Recorded->Path.IsEmpty());
		}),
	});
	Talk(Chat, TEXT("Q1"), TEXT("A1"), TEXT("Q2A2"));
	Steps.Append({
		SetCVar(TEXT("AgentWingman.Provider"), TEXT("Mock")),
		Exec(Chat + TEXT(" Q2")),
		WaitLog(TEXT("^Request \\d+ done: Provider=Mock Result=TextOnly .*Text=\"A2\""), 3.0),
		Exec(Chat + TEXT(" Q2")),
		WaitLog(TEXT("^Request \\d+ failed: Provider=Mock Reason=NoRecording"), 3.0),
	});

	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// 실제 모델의 잡담을 읽어 보는 측정. 적이 없는 맵에서 정해진 10마디를 한 번씩 보낸다. 외부 API를 부르므로 -AgentWingmanMeasureChat=<프로필>이 있을 때만 돈다.
// 말투와 없는 적을 지어냈는지는 로그의 "Request n done"을 사람이 읽고 판단한다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentMeasureChatTest, "AgentWingman.Measure.Chat",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentMeasureChatTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FString Provider;
	if (!FParse::Value(FCommandLine::Get(), TEXT("AgentWingmanMeasureChat="), Provider))
	{
		AddInfo(TEXT("SKIPPED: no -AgentWingmanMeasureChat=<provider>, no request was sent"));
		return true;
	}
	TArray<FScriptStep> Steps = {
		SetCVar(TEXT("AgentWingman.Record"), TEXT("0")),
		SetCVar(TEXT("AgentWingman.Provider"), Provider),
		SetCVar(TEXT("AgentWingman.AllowCloud"), FParse::Param(FCommandLine::Get(), TEXT("AgentWingmanMeasureDryRun")) ? TEXT("0") : TEXT("1")),
	};
	TSharedRef<int32> TimeoutsInRow = MakeShared<int32>(0);
	for (const TCHAR* Text : { TEXT("너 고양이 어디야"), TEXT("왜 긴장해"), TEXT("고의향 어디냐고"), TEXT("고향 어디냐고"), TEXT("거기 뭐가 맛있는데"),
		TEXT("너 사람이야"), TEXT("나 방금 죽을 뻔했어"), TEXT("멍멍"), TEXT("지금 주변에 적 있어"), TEXT("오늘 잘하자") })
	{
		Steps.Append({ Exec(FString(TEXT("AgentWingman.Chat ")) + Text), WaitMeasuredAnswer(TimeoutsInRow), Wait(4.0) });
	}
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// 상용에서 조일 때 쓰는 제한: 간격, 끄기, 지어낸 자막 문장 거르기, 외부 전송 허용. 명령에는 간격 제한이 걸리지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEChatLimitsTest, "AgentWingman.PIE.Chat.Limits",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEChatLimitsTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FFakeSpeechServer> Ears = MakeShared<FFakeSpeechServer>();
	TSharedRef<FFakeChatServer> Llm = MakeShared<FFakeChatServer>();
	auto Limit = [Llm](bool bEnabled, float Interval)
	{
		return Do(FString::Printf(TEXT("chat enabled=%d interval=%.1f"), bEnabled, Interval), [Llm, bEnabled, Interval](FContext& Context)
		{
			if (!Llm->Settings.Set(TEXT("bChatEnabled"), bEnabled ? TEXT("True") : TEXT("False")) || !Llm->Settings.Set(TEXT("ChatMinIntervalSeconds"), FString::SanitizeFloat(Interval)))
			{
				Context.Fail(TEXT("condition not met: cannot change the chat settings (not a verdict)"));
			}
		});
	};
	TArray<FScriptStep> Steps = { UseFakeServer(Ears), UseFakeChatServer(Llm), AnswerChat(Llm, TextMessage(TEXT("그래."))), Limit(true, 0.f) };
	// 제한이 없으면 연달아 보내도 모두 간다.
	Steps.Append({ Exec(TEXT("AgentWingman.Chat 하나")), Exec(TEXT("AgentWingman.Chat 둘")), Wait(1.0), ExpectChatRequests(Llm, 2) });
	// 간격 제한
	Steps.Append({ Limit(true, 4.f), Wait(4.0), Exec(TEXT("AgentWingman.Chat 셋")) });
	Steps.Append(SpeakAs(Ears, TEXT("오늘 잘하자.")));
	Steps.Append(ExpectVoiceEnd(TEXT("ChatTooSoon"), TEXT("조금 있다가 다시 말해 줘")));
	Steps.Append(SpeakAs(Ears, TEXT("따라와.")));
	Steps.Append(ExpectVoiceEnd(TEXT("Accepted"), TEXT("나: 따라와")));
	Steps.Append({ ExpectChatRequests(Llm, 3), Wait(4.0) });
	Steps.Append(SpeakAs(Ears, TEXT("오늘 잘하자.")));
	Steps.Append(ExpectVoiceEnd(TEXT("Chat"), TEXT("나: 오늘 잘하자")));
	Steps.Append({ WaitLog(TEXT("^Request \\d+ done: Provider=FakeChat Result=TextOnly"), 3.0), ExpectChatRequests(Llm, 4), Limit(true, 0.f) });
	// 지어낸 자막 문장
	Steps.Append(SpeakAs(Ears, TEXT("시청해 주셔서 감사합니다.")));
	Steps.Append(ExpectVoiceEnd(TEXT("NotCommand"), TEXT("명령으로 알아듣지 못함: \"시청해 주셔서 감사합니다\"")));
	// 끔
	Steps.Add(Limit(false, 0.f));
	Steps.Append(SpeakAs(Ears, TEXT("오늘 잘하자.")));
	Steps.Append(ExpectVoiceEnd(TEXT("NotCommand"), TEXT("명령으로 알아듣지 못함: \"오늘 잘하자\"")));
	Steps.Append({
		Exec(TEXT("AgentWingman.Chat 안녕")),
		WaitLog(TEXT("^Chat ignored: Reason=Disabled"), 1.0),
		// 외부 공급자는 잡담도 AllowCloud를 켜야 나간다.
		Limit(true, 0.f),
		SetCVar(TEXT("AgentWingman.Provider"), TEXT("FakeCloud")),
		SetCVar(TEXT("AgentWingman.AllowCloud"), TEXT("0")),
		Exec(TEXT("AgentWingman.Chat 안녕")),
		WaitLog(TEXT("^Request \\d+ failed: Provider=FakeCloud Reason=CloudBlocked"), 1.0),
		ExpectChatRequests(Llm, 4),
	});
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// V1: 말하는 중에 V를 누르거나 새 명령을 넣으면 0.1초 안에 멈춘다. 끊긴 대답과 듣는 중에 온 대답은 뒤늦게 나오지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEReplyInterruptTest, "AgentWingman.PIE.Reply.Interrupt",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEReplyInterruptTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FFakeReplyServer> Server = MakeShared<FFakeReplyServer>();
	TArray<FScriptStep> Steps = {
		UseFakeReplyServer(Server),
		UseSound(ETestSound::Silence),
		// 1) 재생 중 V. 소리를 멈춘 뒤에 마이크를 연다.
		Exec(TEXT("AgentWingman.Command 2번 거점으로 가")),
		WaitSpeaking(),
		Wait(0.3),
		TalkKey(true),
		WaitSpeechEnd(TEXT("PlayerTalking"), 0.5),
		WaitLog(TEXT("^Voice shown: Listening"), 0.5),
	};
	Steps.Append(ExpectSilentSoon());
	Steps.Append({
		// 2) 듣는 중에 온 대답은 말하지 않는다(글은 나온다).
		Exec(TEXT("AgentWingman.Command 3번 거점으로 가")),
		WaitSpeechEnd(TEXT("PlayerTalking"), 0.5),
		ExpectReplyOnScreen(TEXT("3번 거점으로 갈게.")),
		TalkKey(false),
		WaitLog(TEXT("^Voice \\d+ finished: Result=NoVoice"), 3.0),
		// 3) 재생 중 새 명령
		Exec(TEXT("AgentWingman.Command 1번 거점으로 가")),
		WaitSpeaking(),
		Wait(0.3),
		Exec(TEXT("AgentWingman.Command 멈춰")),
		WaitSpeechEnd(TEXT("NewCommand"), 0.5),
	});
	Steps.Append(ExpectSilentSoon());
	Steps.Append({
		WaitSpeechEnd(TEXT("Spoken")),
		ExpectSpokenBody(Server, TEXT("멈출게.")),
		// 4) 합성을 기다리는 중에 V를 누르고, 뗀 뒤에 답이 와도 나오지 않는다.
		HoldReplies(Server, true),
		Exec(TEXT("AgentWingman.Command 2번 거점으로 가")),
		Until(TEXT("request at the server"), 2.0, [Server](FContext&) { return Server->LastBody.Contains(TEXT("이번 거점")); }),
		TalkKey(true),
		WaitSpeechEnd(TEXT("PlayerTalking"), 0.5),
		Wait(0.4),
		TalkKey(false),
		WaitLog(TEXT("^Voice \\d+ finished: Result=NoVoice"), 3.0),
		Do(TEXT("late answer"), [Server](FContext&) { Server->AnswerAll(); }),
		Wait(1.0),
		// 5) 합성을 기다리는 중에 새 명령: 앞 답은 버리고 새 답만 말한다.
		Exec(TEXT("AgentWingman.Command 3번 거점으로 가")),
		Until(TEXT("request at the server"), 2.0, [Server](FContext&) { return Server->LastBody.Contains(TEXT("삼번 거점")); }),
		Exec(TEXT("AgentWingman.Command 따라와")),
		WaitSpeechEnd(TEXT("NewCommand"), 0.5),
		Until(TEXT("second request at the server"), 2.0, [Server](FContext&) { return Server->LastBody.Contains(TEXT("지금 갈게")); }),
		Do(TEXT("answer both"), [Server](FContext&) { Server->AnswerAll(); }),
		WaitLog(TEXT("^Speech \\d+ finished: Result=Spoken .*Text=\"지금 갈게\\.\""), 3.0),
		Wait(0.5),
		// 소리가 난 것: 1), 3)의 앞뒤, 5)의 새 답.
		ExpectSpeechLines(TEXT("^Speech \\d+ started: "), 4),
		ExpectNoLlmRequest(),
	});
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// 긴 대답은 토막으로 나눠 말한다. 다음 토막이 늦으면 쉬었다 잇고, 실패하면 만들어 둔 데까지만 말하고, 새 명령이 오면 남은 토막을 버린다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEReplyPartsTest, "AgentWingman.PIE.Reply.Parts",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEReplyPartsTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FFakeReplyServer> Server = MakeShared<FFakeReplyServer>();
	auto Answer = [Server](EHttpServerResponseCodes Code)
	{
		return Do(TEXT("answer"), [Server, Code](FContext&) { Server->Code = Code; Server->AnswerAll(); });
	};
	auto WaitAsked = [Server](const FString& Text)
	{
		return Until(TEXT("server is asked: ") + Text, 0.9, [Server, Text](FContext&) { return Server->LastBody.Contains(FString::Printf(TEXT("\"input\":\"%s\""), *Text)); });
	};
	// 끝난 줄의 값이 범위 안에 있다.
	auto ExpectValue = [](const FString& Key, double Min, double Max)
	{
		return Do(Key, [Key, Min, Max](FContext& Context)
		{
			const FString Line = Context.Log.GetLines()[Context.Cursor - 1].Text;
			FRegexMatcher Matcher(FRegexPattern(TEXT(" ") + Key + TEXT("=([-0-9.]+)")), Line);
			const double Value = Matcher.FindNext() ? FCString::Atod(*Matcher.GetCaptureGroup(1)) : -1000.0;
			Context.Test.TestTrue(FString::Printf(TEXT("%.0f <= %s <= %.0f: %s"), Min, *Key, Max, *Line), Value >= Min && Value <= Max);
		});
	};
	TArray<FScriptStep> Steps = { UseFakeReplyServer(Server), HoldReplies(Server, true) };
	auto SayTwoParts = [&]()
	{
		Steps.Append({
			Exec(TEXT("AgentWingman.Debug.Plan {\"reply\":\"알겠어, 적한테 수류탄 던지고 2번 거점으로 가서 지키고 있을 테니까 조심해.\",\"steps\":[{\"action\":\"MoveToTarget\",\"targetId\":\"CP_2\"}]}")),
			WaitAsked(TEXT("알겠어, 적한테 수류탄 던지고")),
			Answer(EHttpServerResponseCodes::Ok),
			WaitSpeaking(),
			// 앞 토막(1초)을 말하는 동안 다음 토막을 부탁한다.
			WaitAsked(TEXT("이번 거점으로 가서 지키고 있을 테니까 조심해.")),
		});
	};
	// 1) 제때 온 토막: 끊김 없이 이어진다.
	SayTwoParts();
	Steps.Append({ Answer(EHttpServerResponseCodes::Ok), WaitSpeechEnd(TEXT("Spoken"), 4.0), ExpectValue(TEXT("AudioMs"), 1800.0, 2100.0), ExpectValue(TEXT("GapMs"), 0.0, 0.0) });
	// 2) 늦은 토막: 쉬었다가 마저 말한다.
	SayTwoParts();
	Steps.Append({ Wait(1.5), Answer(EHttpServerResponseCodes::Ok), WaitSpeechEnd(TEXT("Spoken"), 4.0), ExpectValue(TEXT("AudioMs"), 1800.0, 2100.0), ExpectValue(TEXT("GapMs"), 200.0, 1000.0) });
	// 3) 실패한 토막: 앞 토막은 끝까지 말한다.
	SayTwoParts();
	Steps.Append({
		Answer(EHttpServerResponseCodes::ServerError),
		WaitSpeechEnd(TEXT("BadResponse"), 3.0),
		Do(TEXT("first part was played to the end"), [](FContext& Context)
		{
			const TArray<FLogCapture::FLine> Lines = Context.Log.GetLines();
			const int32 Started = Lines.FindLastByPredicate([](const FLogCapture::FLine& Line) { return Line.Text.Contains(TEXT(" started: FirstSoundMs=")); });
			const double Seconds = Started == INDEX_NONE ? 0.0 : Context.LastMatchSeconds - Lines[Started].Seconds;
			Context.Test.TestTrue(FString::Printf(TEXT("1s of sound ended after %.2fs"), Seconds), Seconds > 0.9 && Seconds < 1.8);
		}),
	});
	// 토막마다 늦어 끊긴 시간이 합쳐 5초를 넘어도 마지막 토막까지 말한다.
	Steps.Add(Exec(TEXT("AgentWingman.Debug.Plan {\"reply\":\"먼저 적한테 수류탄 던지고, 바로 거점으로 달려가고, 거기서 자리를 지키고, 적이 여러 명 오면 싸우고, 끝나면 너한테 돌아갈게.\",\"steps\":[{\"action\":\"MoveToTarget\",\"targetId\":\"CP_2\"}]}")));
	for (const TCHAR* const Part : { TEXT("먼저 적한테 수류탄 던지고,"), TEXT("바로 거점으로 달려가고,"), TEXT("거기서 자리를 지키고,"), TEXT("적이 여러 명 오면 싸우고,"), TEXT("끝나면 너한테 돌아갈게.") })
	{
		Steps.Append({ WaitAsked(Part), Wait(2.6), Answer(EHttpServerResponseCodes::Ok) });
	}
	Steps.Append({ WaitSpeechEnd(TEXT("Spoken"), 4.0), ExpectValue(TEXT("AudioMs"), 4500.0, 5200.0), ExpectValue(TEXT("GapMs"), 5000.0, 9000.0) });
	// 4) 다음 토막을 기다리는 중의 새 명령: 남은 말은 나오지 않는다.
	SayTwoParts();
	Steps.Append({ Exec(TEXT("AgentWingman.Command 멈춰")), WaitSpeechEnd(TEXT("NewCommand"), 0.5) });
	Steps.Append(ExpectSilentSoon());
	Steps.Append({
		WaitAsked(TEXT("멈출게.")),
		Answer(EHttpServerResponseCodes::Ok),
		WaitSpeechEnd(TEXT("Spoken")),
		ExpectValue(TEXT("AudioMs"), 900.0, 1050.0),
		Do(TEXT("requests"), [Server](FContext& Context) { Context.Test.TestEqual(TEXT("requests at the server"), Server->NumRequests, 14); }),
		ExpectSpeechLines(TEXT("^Speech \\d+ started: "), 6),
		ExpectNoLlmRequest(),
	});
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// V2: 합성이 어떤 이유로 실패해도 글과 이동은 그대로다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEReplyFailuresTest, "AgentWingman.PIE.Reply.Failures",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEReplyFailuresTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FFakeReplyServer> Server = MakeShared<FFakeReplyServer>();
	TArray<FScriptStep> Steps = { UseFakeReplyServer(Server) };
	int32 Point = 1;
	auto Expect = [&Steps, &Point](const TCHAR* Result, double TimeoutSeconds)
	{
		Point = Point % 3 + 1;
		Steps.Append({
			Exec(FString::Printf(TEXT("AgentWingman.Command %d번 거점으로 가"), Point)),
			WaitLog(FString::Printf(TEXT("Step \\d+/1 started: MoveToTarget Target=CP_%d"), Point), 0.5),
			ExpectReplyOnScreen(FString::Printf(TEXT("%d번 거점으로 갈게."), Point)),
		});
		if (Result)
		{
			Steps.Add(WaitSpeechEnd(Result, TimeoutSeconds));
		}
		Steps.Append({ WaitMoving(3.0), ExpectNoLog(TEXT(" started: FirstSoundMs=")) });
	};

	Steps.Add(Do(TEXT("server answers 500"), [Server](FContext&) { Server->Code = EHttpServerResponseCodes::ServerError; }));
	Expect(TEXT("BadResponse"), 2.0);
	Steps.Add(Do(TEXT("server answers a broken wav"), [Server](FContext&) { Server->Code = EHttpServerResponseCodes::Ok; Server->Audio.SetNum(20); }));
	Expect(TEXT("BadResponse"), 2.0);
	Steps.Add(Do(TEXT("server answers nothing"), [Server](FContext&) { Server->Audio.Empty(); }));
	Expect(TEXT("BadResponse"), 2.0);
	Steps.Add(HoldReplies(Server, true));
	Expect(TEXT("TimedOut"), 5.0);
	Steps.Add(SetCVar(TEXT("AgentWingman.Voice.ReplyServerUrl"), TEXT("http://127.0.0.1:9")));
	Expect(TEXT("ServerOff"), 5.0);
	// 없는 도메인이라 검사가 뚫려도 실제로 나가는 곳은 없다.
	Steps.Append({ SetCVar(TEXT("AgentWingman.AllowCloud"), TEXT("1")), SetCVar(TEXT("AgentWingman.Voice.ReplyServerUrl"), TEXT("http://127.0.0.1:80@speech.example.invalid")) });
	Expect(TEXT("NotLocal"), 0.5);
	Steps.Add(SetCVar(TEXT("AgentWingman.Voice.Reply"), TEXT("0")));
	Expect(nullptr, 0.0);
	// 끈 것은 줄도 남기지 않는다. 서버로 보낸 것은 앞의 다섯 번뿐이다(이 PC가 아닌 주소로는 요청을 만들지 않음).
	Steps.Append({ ExpectSpeechLines(TEXT("^Speech \\d+ finished: "), 6), ExpectSpeechLines(TEXT("^Speech \\d+ requested: "), 5), ExpectNoLlmRequest() });
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// 자막: 동료의 말이 화면 아래 가운데에 내 말과 함께 나오고, 말하는 동안 남는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEReplySubtitleTest, "AgentWingman.PIE.Reply.Subtitle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEReplySubtitleTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FFakeSpeechServer> Ears = MakeShared<FFakeSpeechServer>();
	TSharedRef<FFakeReplyServer> Voice = MakeShared<FFakeReplyServer>();
	TSharedRef<FFakeChatServer> Llm = MakeShared<FFakeChatServer>();
	const FString LongReply = TEXT("부산하면 역시 돼지국밥이지, 내가 끓인 건 절대 먹지 말고 꼭 식당에 가서 먹어야 한다. 바다도 좋고 사람도 좋고 다 좋은데 언덕이 많아서 행군할 때는 정말 힘들었어.");
	TArray<FScriptStep> Steps = {
		UseFakeServer(Ears),
		UseFakeReplyServer(Voice),
		UseFakeChatServer(Llm),
		Do(TEXT("the reply is 8 s long"), [Voice](FContext&) { FFileHelper::LoadFileToArray(Voice->Audio, *WriteTestSound(ETestSound::Voice, 8)); }),
		AnswerChat(Llm, TextMessage(TEXT("부산이야."))),
	};
	Steps.Append(SpeakAs(Ears, TEXT("고향 어디야?")));
	Steps.Append(ExpectVoiceEnd(TEXT("Chat"), TEXT("나: 고향 어디야")));
	Steps.Append({
		WaitSpeaking(),
		ExpectWingmanLine(TEXT("부산이야.")),
		// 글자만이라면 6초에 사라진다. 소리가 8초이므로 7초에도 두 줄이 모두 있어야 한다.
		Wait(7.0),
		ExpectSpeechLines(TEXT("^Speech \\d+ finished: "), 0),
		ExpectWingmanLine(TEXT("부산이야.")),
		ExpectSpeechLines(TEXT("^Voice shown: Idle \\| $"), 0),
		WaitSpeechEnd(TEXT("Spoken")),
		WaitWingmanLineGone(0.5),
		WaitLog(TEXT("^Voice shown: Idle \\| $"), 0.5),
		// 소리를 꺼도 글자는 6초 보인다. 글로 친 말도 같다.
		SetCVar(TEXT("AgentWingman.Voice.Reply"), TEXT("0")),
		AnswerChat(Llm, TextMessage(LongReply)),
		Exec(TEXT("AgentWingman.Command 저기 지켜")),
		ExpectWingmanLine(TEXT("라져!")),
		WaitLog(TEXT("^Screen text: 부산하면"), 3.0),
		Wait(0.5),
		ExpectWingmanLine(LongReply),
		ExpectVoiceLineOnScreen(TEXT("WingmanLine")),
		Wait(4.5),
		ExpectWingmanLine(LongReply),
		WaitWingmanLineGone(2.0),
		// 실패는 주황색이고 이유 코드는 보이지 않는다.
		Exec(TEXT("AgentWingman.Debug.Plan {\"reply\":\"x\",\"steps\":[{\"action\":\"MoveToTarget\",\"targetId\":\"E9\"}]}")),
		WaitLog(TEXT("^Screen text: .* Reason=UnknownTarget"), 2.0),
		ExpectWingmanLine(TEXT("그건 안 되겠어. 누구한테, 어디로인지 모르겠어."), true),
		// 새로 말하면 앞의 대답은 답이 오기 전에 지운다.
		Do(TEXT("the LLM holds answers"), [Llm](FContext&) { Llm->bHold = true; }),
		Exec(TEXT("AgentWingman.Chat 심심하다")),
		ExpectWingmanLine(FString()),
		Until(TEXT("the request arrived"), 3.0, [Llm](FContext&) { return Llm->Bodies.Num() == 3; }),
		AnswerChat(Llm, TextMessage(TEXT("나도 그래."))),
		Do(TEXT("answer the chat"), [Llm](FContext&) { Llm->AnswerLast(); }),
		WaitLog(TEXT("^Screen text: 나도 그래"), 3.0),
		ExpectWingmanLine(TEXT("나도 그래.")),
	});
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

// V2: 소리를 낼 수 없는 게임. -nosound로 돌리면 실제로 소리 장치가 없다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEReplyNoSoundTest, "AgentWingman.PIE.Reply.NoSoundDevice",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEReplyNoSoundTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FFakeReplyServer> Server = MakeShared<FFakeReplyServer>();
	RunInPIE(*this, {
		UseFakeReplyServer(Server),
		Do(TEXT("world cannot play sounds"), [](FContext& Context) { Context.GetPlayWorld()->bAllowAudioPlayback = false; }),
		Exec(TEXT("AgentWingman.Command 2번 거점으로 가")),
		WaitLog(TEXT("Step \\d+/1 started: MoveToTarget Target=CP_2"), 0.5),
		ExpectReplyOnScreen(TEXT("2번 거점으로 갈게.")),
		WaitSpeechEnd(TEXT("NoAudioDevice")),
		WaitMoving(3.0),
	});
	return true;
}

// 말하는 중에 동료가 쓰러지면 멈추고, 쓰러져 있는 동안은 말하지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEReplyDeathTest, "AgentWingman.PIE.Reply.WingmanDeath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEReplyDeathTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FFakeReplyServer> Server = MakeShared<FFakeReplyServer>();
	TArray<FScriptStep> Steps = {
		UseFakeReplyServer(Server),
		Exec(TEXT("AgentWingman.Command 2번 거점으로 가")),
		WaitSpeaking(),
		Wait(0.3),
		Exec(TEXT("AgentWingman.Debug.KillTarget W1")),
		WaitSpeechEnd(TEXT("WingmanDead"), 0.5),
	};
	Steps.Append(ExpectSilentSoon());
	Steps.Append({
		Exec(TEXT("AgentWingman.Command 3번 거점으로 가")),
		WaitLog(TEXT("Plan (not executed|rejected): Reason="), 1.0),
		Wait(0.5),
		ExpectSpeechLines(TEXT("^Speech \\d+ requested: "), 1),
	});
	RunInPIE(*this, MoveTemp(Steps));
	return true;
}

namespace AgentWingman::PIETests
{
	/** 말하는 중이나 합성을 기다리는 중에 PIE를 끝낸다. 늦은 답이 와도 죽지 않아야 한다. */
	bool RunReplyEndPIE(FAutomationTestBase& Test, bool bSpeaking)
	{
		TSharedRef<FFakeReplyServer> Server = MakeShared<FFakeReplyServer>();
		TArray<FScriptStep> Steps = {
			UseFakeReplyServer(Server),
			HoldReplies(Server, !bSpeaking),
			Exec(TEXT("AgentWingman.Command 2번 거점으로 가")),
			bSpeaking ? WaitSpeaking() : Until(TEXT("request at the server"), 3.0, [Server](FContext&) { return Server->NumRequests == 1; }),
			Do(TEXT("end PIE"), [](FContext&) { GEditor->RequestEndPlayMap(); }),
			WaitSpeechEnd(TEXT("Ended"), 10.0),
			Until(TEXT("PIE world gone"), 20.0, [](FContext& Context) { return Context.GetPlayWorld() == nullptr; }),
			Do(TEXT("late answer"), [Server](FContext&) { Server->AnswerAll(); }),
			Wait(1.0),
			ExpectSpeechLines(TEXT("^Speech \\d+ started: "), bSpeaking ? 1 : 0),
		};
		RunInPIE(Test, MoveTemp(Steps));
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEReplyEndSpeakingTest, "AgentWingman.PIE.Reply.EndWhileSpeaking",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAIAgentPIEReplyEndSpeakingTest::RunTest(const FString& Parameters) { return AgentWingman::PIETests::RunReplyEndPIE(*this, true); }

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEReplyEndRequestingTest, "AgentWingman.PIE.Reply.EndWhileRequesting",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAIAgentPIEReplyEndRequestingTest::RunTest(const FString& Parameters) { return AgentWingman::PIETests::RunReplyEndPIE(*this, false); }

// M3.14 측정: -AgentWingmanReplyWav=<말한 명령 WAV>가 있을 때만 돈다. 실제 합성 서버와 인식 서버(설정의 주소)를 쓴다.
// 합성 서버는 -NoCache로 켠다(같은 문장도 다시 만들게). 결과는 Saved/AgentWingman/Measure/reply_<시각>.csv. LLM은 부르지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentMeasureReplyTest, "AgentWingman.Measure.Reply",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentMeasureReplyTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FString Wav;
	if (!FParse::Value(FCommandLine::Get(), TEXT("AgentWingmanReplyWav="), Wav))
	{
		AddInfo(TEXT("skipped: no -AgentWingmanReplyWav"));
		return true;
	}

	TSharedRef<FString> Csv = MakeShared<FString>(TEXT("section,name,ms\n"));
	auto Record = [Csv](const FString& Section, const FString& Key)
	{
		// 마지막으로 찾은 로그 줄에서 Key=<숫자>를 적는다.
		return Do(TEXT("record ") + Key, [Csv, Section, Key](FContext& Context)
		{
			FRegexMatcher Matcher(FRegexPattern(Key + TEXT("=([-0-9.]+)")), Context.Log.GetLines()[Context.Cursor - 1].Text);
			*Csv += FString::Printf(TEXT("%s,%s,%s\n"), *Section, *Key, Matcher.FindNext() ? *Matcher.GetCaptureGroup(1) : TEXT("missing"));
		});
	};
	// 소리가 시작될 때까지(또는 Seconds 동안) 프레임 시간을 모은다.
	auto SampleFrames = [Csv](const FString& Section, double Seconds)
	{
		TSharedRef<TPair<double, int32>> State = MakeShared<TPair<double, int32>>(0.0, 0);
		return FScriptStep{ TEXT("sample frames"), [Csv, Section, Seconds, State](FContext&)
		{
			if (State->Key == 0.0)
			{
				State->Key = FPlatformTime::Seconds();
				return false;
			}
			*Csv += FString::Printf(TEXT("%s,frame,%.3f\n"), *Section, FApp::GetDeltaTime() * 1000.0);
			return FPlatformTime::Seconds() - State->Key >= Seconds;
		}, Seconds + 5.0 };
	};
	// 앞 말이 실제로 멈추고 서버가 쉴 때까지 조금 기다린다.
	const TCHAR* const Commands[] = { TEXT("1번 거점으로 가"), TEXT("2번 거점으로 가"), TEXT("3번 거점으로 가"), TEXT("따라와"), TEXT("여기 지켜"), TEXT("멈춰") };
	const FString Reply45 = TEXT("알겠어, 적한테 수류탄 던지고 2번 거점으로 가서 지키고 있을 테니까 조심해.");
	const FString Reply80 = TEXT("알겠어. 먼저 적한테 수류탄을 던지고, 3번 거점으로 가서 지키다가, 끝나면 너한테 바로 돌아가서 계속 따라다닐게. 조심해.");
	auto SayPlan = [](const FString& Reply)
	{
		return Exec(FString::Printf(TEXT("AgentWingman.Debug.Plan {\"reply\":\"%s\",\"steps\":[{\"action\":\"MoveToTarget\",\"targetId\":\"CP_2\"}]}"), *Reply));
	};

	TArray<FScriptStep> Steps = {
		SetCVar(TEXT("AgentWingman.AllowCloud"), TEXT("0")),
		SetCVar(TEXT("AgentWingman.Voice.Reply"), TEXT("1")),
		SetCVar(TEXT("AgentWingman.Voice.File"), Wav),
		SetCVar(TEXT("t.MaxFPS"), TEXT("0")),
		Wait(5.0),
		SayPlan(Reply45),
		WaitLog(TEXT("^Speech \\d+ started: "), 6.0),
		// 인식 서버 예열
		TalkKey(true), Wait(0.1), TalkKey(false),
		WaitLog(TEXT("^Voice \\d+ finished: "), 10.0),
		Wait(1.0),
	};
	for (int32 Index = 0; Index < 12; ++Index)
	{
		Steps.Append({ Exec(FString(TEXT("AgentWingman.Command ")) + Commands[Index % 6]), WaitLog(TEXT("^Speech \\d+ started: "), 5.0), Record(TEXT("rule"), TEXT("FirstSoundMs")), Wait(0.4) });
	}
	for (int32 Index = 0; Index < 7; ++Index)
	{
		Steps.Append({ SayPlan(Reply45), WaitLog(TEXT("^Speech \\d+ started: "), 5.0), Record(TEXT("reply45"), TEXT("ReplyToSoundMs")), Wait(0.4) });
	}
	// 긴 대답을 끝까지: 토막 사이가 끊긴 시간
	for (const FString& Reply : { Reply45, Reply80, Reply45, Reply80 })
	{
		Steps.Append({ SayPlan(Reply), WaitLog(TEXT("^Speech \\d+ finished: Result=Spoken "), 20.0), Record(TEXT("whole"), TEXT("GapMs")), Wait(0.4) });
	}
	// 음성 켬·끔을 번갈아: 첫 행동까지의 시간(명령 접수 -> 이동 시작)과 프레임 시간
	for (int32 Index = 0; Index < 16; ++Index)
	{
		const bool bOn = Index % 2 == 0;
		const FString Section = bOn ? TEXT("on") : TEXT("off");
		TSharedRef<double> Received = MakeShared<double>(0.0);
		Steps.Append({
			SetCVar(TEXT("AgentWingman.Voice.Reply"), bOn ? TEXT("1") : TEXT("0")),
			Exec(FString(TEXT("AgentWingman.Command ")) + Commands[Index / 2 % 3]),
			WaitLog(TEXT("^Command received: "), 1.0),
			Do(TEXT("remember"), [Received](FContext& Context) { *Received = Context.LastMatchSeconds; }),
			WaitLog(TEXT("^Move \\d+ started: "), 3.0),
			Do(TEXT("first action"), [Csv, Section, Received](FContext& Context) { *Csv += FString::Printf(TEXT("%s,firstAction,%.2f\n"), *Section, (Context.LastMatchSeconds - *Received) * 1000.0); }),
			SampleFrames(Section, 0.4),
			Wait(1.5),
		});
	}
	Steps.Add(SetCVar(TEXT("AgentWingman.Voice.Reply"), TEXT("1")));
	// 긴 대답을 만드는 도중의 새 명령
	for (int32 Index = 0; Index < 5; ++Index)
	{
		Steps.Append({
			SayPlan(Reply80), Wait(0.2),
			Exec(FString(TEXT("AgentWingman.Command ")) + Commands[Index % 3]),
			WaitLog(TEXT("^Speech \\d+ started: "), 6.0), Record(TEXT("afterLong"), TEXT("FirstSoundMs")), Wait(0.5),
		});
	}
	// 음성 인식을 혼자(Alone), 합성과 겹쳐서(Busy: 녹음 파일을 순간에 넣어 반드시 겹친다), 합성이 시작될 때부터 실제로 말하는 만큼 누르고(Held).
	auto Hear = [&](const FString& Section, double HoldSeconds)
	{
		Steps.Append({ TalkKey(true), Wait(HoldSeconds), TalkKey(false), WaitLog(TEXT("^Voice \\d+ finished: "), 10.0), Record(Section, TEXT("TextMs")), Wait(1.5) });
	};
	for (int32 Index = 0; Index < 8; ++Index)
	{
		Hear(TEXT("hearAlone"), 0.1);
		Steps.Append({ SayPlan(Reply80), Wait(0.05) });
		Hear(TEXT("hearBusy"), 0.1);
		Steps.Append({ SayPlan(Reply80), Wait(0.05) });
		Hear(TEXT("hearHeld"), 1.6);
	}
	Steps.Append({
		Do(TEXT("save"), [Csv](FContext& Context)
		{
			const FString Path = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("AgentWingman/Measure") / FString::Printf(TEXT("reply_%s.csv"), *FDateTime::Now().ToString()));
			Context.Test.TestTrue(TEXT("saved ") + Path, FFileHelper::SaveStringToFile(*Csv, *Path, FFileHelper::EEncodingOptions::ForceUTF8));
		}),
		ExpectNoLlmRequest(),
	});
	FPIEOptions Options;
	Options.NumBots = 1;
	Options.bBotsAttack = false;
	RunInPIE(*this, MoveTemp(Steps), Options);
	return true;
}

// O4 측정: -AgentWingmanVoiceSet=<WAV 폴더>가 있을 때만 돈다. 실제 인식 서버(설정의 주소)에 폴더의 WAV를 차례로 말한다.
// 결과는 Saved/AgentWingman/Measure/voice_<시각>.csv에 쓰고 채점은 밖에서 한다. LLM은 Mock이라 부르지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentMeasureVoiceTest, "AgentWingman.Measure.Voice",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentMeasureVoiceTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	FString Folder;
	if (!FParse::Value(FCommandLine::Get(), TEXT("AgentWingmanVoiceSet="), Folder))
	{
		AddInfo(TEXT("skipped: no -AgentWingmanVoiceSet"));
		return true;
	}
	TArray<FString> Files;
	IFileManager::Get().FindFiles(Files, *(Folder / TEXT("*.wav")), true, false);
	Files.Sort();
	if (!TestTrue(TEXT("wav files"), Files.Num() > 0))
	{
		return false;
	}

	FPIEOptions Options;
	Options.NumBots = 1;
	TSharedRef<FString> Csv = MakeShared<FString>(TEXT("file\topenMs\trecordMs\ttextMs\tresult\traw\n"));
	TArray<FScriptStep> Steps = { SetCVar(TEXT("AgentWingman.AllowCloud"), TEXT("0")) };
	// 첫 파일은 예열로 한 번 더 말한다(세지 않음).
	for (int32 Index = -1; Index < Files.Num(); ++Index)
	{
		const FString File = Files[FMath::Max(0, Index)];
		Steps.Append({
			SetCVar(TEXT("AgentWingman.Voice.File"), Folder / File),
			TalkKey(true),
			WaitLog(TEXT("^Voice shown: Listening"), 2.0),
			Wait(0.1),
			TalkKey(false),
			WaitLog(TEXT("^Voice \\d+ finished: "), 10.0),
			Do(TEXT("record ") + File, [Csv, File, Index](FContext& Context)
			{
				FRegexMatcher Matcher(FRegexPattern(TEXT("Result=(\\S+) .*OpenMs=(\\S+) .*RecordMs=(\\S+) TextMs=(\\S+) Raw=\"([\\s\\S]*)\" Text=")), Context.Log.GetLines()[Context.Cursor - 1].Text);
				if (Index >= 0 && Matcher.FindNext())
				{
					*Csv += FString::Printf(TEXT("%s\t%s\t%s\t%s\t%s\t%s\n"), *File, *Matcher.GetCaptureGroup(2), *Matcher.GetCaptureGroup(3), *Matcher.GetCaptureGroup(4),
						*Matcher.GetCaptureGroup(1), *Matcher.GetCaptureGroup(5).TrimStartAndEnd().Replace(TEXT("\n"), TEXT(" ")));
				}
			}),
			Wait(0.2),
		});
	}
	Steps.Append({
		Do(TEXT("save"), [Csv](FContext& Context)
		{
			const FString Path = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("AgentWingman/Measure") / FString::Printf(TEXT("voice_%s.csv"), *FDateTime::Now().ToString()));
			Context.Test.TestTrue(TEXT("saved ") + Path, FFileHelper::SaveStringToFile(*Csv, *Path, FFileHelper::EEncodingOptions::ForceUTF8));
		}),
		ExpectNoLlmRequest(),
	});
	RunInPIE(*this, MoveTemp(Steps), Options);
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// M3.15 다가가서 던지기. 시간이 다 되어 포기하는 것은 PIE.CastRejects가 본다.
// ---------------------------------------------------------------------------------------------------------------------
namespace AgentWingman::PIETests
{
	/** 벽 뒤, 지붕 아래의 바닥에 적을 옮긴다: 낮은 궤적도 높은 궤적도 막히고, 걸어서 40m 안에 갈 수 있다. */
	FScriptStep PlaceEnemyHidden()
	{
		return Do(TEXT("place enemy behind walls and under a roof"), [](FContext& Context)
		{
			UWorld* World = Context.GetPlayWorld();
			ACharacter* Enemy = Cast<ACharacter>(GetEnemyPawn(Context));
			APawn* Wingman = GetWingmanPawn(Context);
			UNavigationSystemV1* NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
			if (!Enemy || !Wingman || !NavSys)
			{
				Context.Fail(TEXT("condition not met: pawn is gone (not a verdict)"));
				return;
			}
			const FVector Up(0.0, 0.0, Enemy->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 3.0);
			const FVector From = Wingman->GetNavAgentLocation();
			FCollisionQueryParams Query;
			Query.AddIgnoredActor(Wingman);
			Query.AddIgnoredActor(Enemy);
			for (double Distance = 2000.0; Distance <= 3000.0; Distance += 250.0)
			{
				for (int32 Yaw = 0; Yaw < 360; Yaw += 10)
				{
					FNavLocation Spot;
					if (!NavSys->ProjectPointToNavigation(From + FRotator(0.0, Yaw, 0.0).Vector() * Distance, Spot, FVector(50.0, 50.0, 200.0))
						|| !World->LineTraceTestByChannel(From + Up, Spot.Location + Up, ECC_WorldStatic, Query)
						|| !World->LineTraceTestByChannel(Spot.Location + Up, Spot.Location + FVector(0.0, 0.0, 500.0), ECC_WorldStatic, Query))
					{
						continue;
					}
					const UNavigationPath* Path = UNavigationSystemV1::FindPathToLocationSynchronously(World, From, Spot.Location, Wingman);
					if (!Path || !Path->IsValid() || Path->IsPartial() || Path->GetPathLength() > 4000.0)
					{
						continue;
					}
					// 하한(6m)보다 넉넉히 먼 곳에서 시야가 열려야 한다. 아니면 TooClose가 맞는 답이다.
					bool bOpensEarly = false;
					for (int32 Index = 1; Index < Path->PathPoints.Num() && !bOpensEarly; ++Index)
					{
						const FVector Corner = Path->PathPoints[Index];
						bOpensEarly = FVector::Dist(Corner, Spot.Location) > 900.0
							&& !World->SweepTestByChannel(Corner + Up, Spot.Location + Up, FQuat::Identity, ECC_WorldDynamic, FCollisionShape::MakeSphere(30.f), Query);
					}
					if (!bOpensEarly)
					{
						continue;
					}
					SetEnemyImmune(Context, true); // 다가가는 동안 총에 죽으면 TargetLost가 된다.
					Enemy->GetCharacterMovement()->StopMovementImmediately();
					Enemy->SetActorLocation(Spot.Location + Up, false, nullptr, ETeleportType::TeleportPhysics);
					Context.Test.AddInfo(FString::Printf(TEXT("enemy hidden %.0fcm away, path %.0fcm"), Distance, Path->GetPathLength()));
					return;
				}
			}
			Context.Fail(TEXT("condition not met: no hidden spot (not a verdict)"));
		});
	}

	/** 발사 속도 상한을 10m/s로 낮춰, 적이 보이는 25m에서도 사거리(약 10m) 밖이 되게 한다. */
	TArray<FScriptStep> StartFarFromEnemy(TSharedRef<FScopedPluginSettings> Settings, const FString& PlanTail)
	{
		TArray<FScriptStep> Steps = EngageEnemy(2500.0);
		Steps.Append({
			Do(TEXT("short throwing range"), [Settings](FContext& Context)
			{
				if (!Settings->Set(TEXT("GrenadeMaxSpeed"), TEXT("1000")))
				{
					Context.Fail(TEXT("setting not found: GrenadeMaxSpeed"));
				}
			}),
			AlterAmmo(TEXT("AddStatTagStack"), TEXT("MagazineAmmo"), 60),
			ExecPlan(CastJson(TEXT("E1")) + PlanTail),
			WaitLog(TEXT("Approach \\d+ started: Target=E1 Reason=OutOfRange"), 3.0),
			WaitMoving(2.0),
		});
		return Steps;
	}
}

// 사거리 밖의 보이는 적: 다가가며 쏘고, 사거리에 들면 멈춰 던지고, 다음 단계로 넘어간다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEApproachRangeTest, "AgentWingman.PIE.Approach.Range",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEApproachRangeTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FScopedPluginSettings> Settings = MakeShared<FScopedPluginSettings>();
	TSharedRef<FMoveWatch> Move = MakeShared<FMoveWatch>();
	TSharedRef<FGrenadeWatch> Watch = MakeShared<FGrenadeWatch>();
	TArray<FScriptStep> Steps = StartFarFromEnemy(Settings, TEXT(",") + MoveJson(TEXT("CP_1")));
	Steps.Append({
		ExpectDefending(),
		WatchUntilLog(Move, TEXT("Approach \\d+ done: "), 8.0),
		ExpectShotsWhileMoving(Move),
		WaitLog(TEXT("Aim \\d+ started: Target=E1"), 1.0),
		Do(TEXT("no BT while aiming"), [](FContext& Context) { Context.Test.TestEqual(TEXT("running BT"), GetRunningTreeName(Context.FindWingman()), FString()); }),
		WaitLog(TEXT("Grenade launched: "), 2.0),
		WatchGrenade(Watch),
		WaitLog(TEXT("Grenade exploded: "), 1.0),
		ExpectExplodedNear(Watch, GetEnemyPawn),
		WaitLog(TEXT("Step \\d+/2 finished: Result=(Success|AlreadyAtGoal)"), 35.0),
		ExpectLogCount(TEXT("/1 finished: Result=Success"), 1),
		ExpectLogCount(TEXT("Grenade launched: "), 1),
	});
	RunInPIE(*this, MoveTemp(Steps), OneFightingBot());
	return true;
}

// 벽 뒤의 안 보이는 적: 설정을 바꾸지 않은 실제 조건에서 다가가 던진다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEApproachHiddenTest, "AgentWingman.PIE.Approach.Hidden",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEApproachHiddenTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FGrenadeWatch> Watch = MakeShared<FGrenadeWatch>();
	TArray<FScriptStep> Steps = StopEnemyAndMakeContext();
	Steps.Append({
		PlaceEnemyHidden(),
		Wait(0.5),
		ExecPlan(CastJson(TEXT("E1"))),
		WaitLog(TEXT("Approach \\d+ started: Target=E1 Reason=(OutOfRange|PathBlocked)"), 3.0),
		WaitLog(TEXT("Grenade launched: "), 12.0),
		WatchGrenade(Watch),
		WaitLog(TEXT("Grenade exploded: "), 1.0),
		ExpectExplodedNear(Watch, GetEnemyPawn),
	});
	RunInPIE(*this, MoveTemp(Steps), OneFightingBot());
	return true;
}

// 길이 막혔다가 열리면 그때 던진다. 이동 중에 싸우지 않게 꺼도(FightWhileMoving 0) 된다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEApproachOpensTest, "AgentWingman.PIE.Approach.Opens",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEApproachOpensTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FBoxes> Boxes = MakeShared<FBoxes>();
	RunInPIE(*this, {
		SetCVar(TEXT("AgentWingman.FightWhileMoving"), TEXT("0")),
		PlaceInSight(TEXT("player"), GetPlayerPawn, 1500.0),
		Wait(0.5),
		BuildWall(Boxes, 1000.0, 800.0, /*bCeiling=*/false),
		Wait(0.2),
		ExecPlan(CastJson(TEXT("P1"))),
		WaitLog(TEXT("Approach \\d+ started: Target=P1 Reason=PathBlocked"), 2.0),
		Wait(3.0),
		ExpectNothingThrown(),
		ExpectNoLog(TEXT(" done: Distance=")),
		Do(TEXT("BT stays stopped"), [](FContext& Context) { Context.Test.TestEqual(TEXT("running BT"), GetRunningTreeName(Context.FindWingman()), FString()); }),
		RemoveWalls(Boxes),
		WaitLog(TEXT("Approach \\d+ done: "), 1.0),
		WaitLog(TEXT("Grenade launched: "), 2.0),
		ExpectFacing(GetPlayerPawn),
		WaitLog(TEXT("Queue \\d+ finished: Result=Success Step=1"), 1.0),
		WaitDefending(),
	});
	return true;
}

// 다가가는 중 적이 죽으면 멈추고 던지지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEApproachTargetLostTest, "AgentWingman.PIE.Approach.TargetLost",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEApproachTargetLostTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FScopedPluginSettings> Settings = MakeShared<FScopedPluginSettings>();
	TArray<FScriptStep> Steps = StartFarFromEnemy(Settings, TEXT(",") + MoveJson(TEXT("CP_1")));
	Steps.Append({
		Do(TEXT("enemy can be killed"), [](FContext& Context) { SetEnemyImmune(Context, false); }),
		Exec(TEXT("AgentWingman.Debug.KillTarget E1")),
		WaitLog(TEXT("Step \\d+/1 finished: Result=TargetLost"), 1.0),
		WaitLog(TEXT("Queue \\d+ finished: Result=Failed Step=1"), 1.0),
		Wait(1.0),
		ExpectStaysFor(2.0),
		ExpectNothingThrown(),
		ExpectDefending(),
		ExpectNoLog(TEXT(" done: Distance=")),
		ExpectNoLog(TEXT("/2 started")),
	});
	RunInPIE(*this, MoveTemp(Steps), OneFightingBot());
	return true;
}

// 다가가는 중 새 명령이 오면 새 이동만 남고, 뒤늦게 던지지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEApproachReplaceTest, "AgentWingman.PIE.Approach.Replace",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEApproachReplaceTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FScopedPluginSettings> Settings = MakeShared<FScopedPluginSettings>();
	TArray<FScriptStep> Steps = StartFarFromEnemy(Settings, FString());
	Steps.Append({
		ExecMovePlan({ TEXT("CP_1") }),
		WaitLog(TEXT("Queue \\d+ finished: Result=Replaced Step=1"), 1.0),
		WaitLog(TEXT("Step \\d+/1 finished: Result=(Success|AlreadyAtGoal)"), 35.0),
		Wait(1.0),
		ExpectNothingThrown(),
		ExpectNoLog(TEXT("Grenade launched")),
		ExpectLogCount(TEXT("Approach "), 1),
	});
	RunInPIE(*this, MoveTemp(Steps), OneFightingBot());
	return true;
}

// 다가가는 중 동료가 죽으면 WingmanDied로 끝나고, 리스폰 뒤에도 던지지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentPIEApproachDeathTest, "AgentWingman.PIE.Approach.WingmanDeath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAIAgentPIEApproachDeathTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::PIETests;

	TSharedRef<FScopedPluginSettings> Settings = MakeShared<FScopedPluginSettings>();
	TSharedRef<TWeakObjectPtr<APawn>> DeadPawn = MakeShared<TWeakObjectPtr<APawn>>();
	TArray<FScriptStep> Steps = StartFarFromEnemy(Settings, TEXT(",") + MoveJson(TEXT("CP_1")));
	Steps.Append({
		Do(TEXT("remember pawn"), [DeadPawn](FContext& Context) { *DeadPawn = GetWingmanPawn(Context); }),
		Exec(TEXT("AgentWingman.Debug.KillWingman")),
		WaitLog(TEXT("Queue \\d+ finished: Result=WingmanDied Step=1"), 2.0),
		Until(TEXT("wingman respawn with running BT"), 30.0, [DeadPawn](FContext& Context)
		{
			const APawn* Pawn = GetWingmanPawn(Context);
			return Pawn && Pawn != DeadPawn->Get() && GetRunningTreeName(Context.FindWingman()) == DefenseTreeName;
		}),
		Wait(1.0),
		ExpectAimFocusCleared(TEXT("after respawn")),
		ExpectNothingThrown(),
		ExpectNoLog(TEXT("Grenade launched")),
		ExpectNoLog(TEXT("/2 started")),
		ExpectLogCount(TEXT("Approach "), 1),
	});
	RunInPIE(*this, MoveTemp(Steps), OneFightingBot());
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// 싸우는 적에게 "수류탄 던지고 2번 거점으로 가서 지켜"를 늦게(적이 보인 뒤 5초, 말하기·인식·LLM 흉내) 내렸을 때 끝까지 되는 비율.
// 2번 거점 방에서 다가가기를 끄고 켠 채 잰다. LLM은 부르지 않는다. 결과는 로그의 "approach measure" 줄을 센다(합격 기준 없음).
// ---------------------------------------------------------------------------------------------------------------------
namespace AgentWingman::PIETests
{
	/** 한 번: 자리 잡기 -> 적 다시 태어나게 하기 -> 적이 보이면 5초 뒤 계획 -> 큐가 끝날 때까지. 동료가 먼저 죽으면 그렇다고 적고 넘어간다. */
	FScriptStep MeasureLateThrow(const FString& Label)
	{
		struct FState
		{
			int32 Phase = 0;
			double PhaseSeconds = 0.0;
			int32 LogStart = 0;
			TWeakObjectPtr<APawn> OldEnemy;
			TWeakObjectPtr<APawn> Wingman;
		};
		TSharedRef<FState> State = MakeShared<FState>();
		return { TEXT("late throw, ") + Label, [State, Label](FContext& Context)
		{
			UWorld* World = Context.GetPlayWorld();
			ACharacter* Player = Cast<ACharacter>(GetPlayerPawn(Context));
			ACharacter* Wingman = Cast<ACharacter>(GetWingmanPawn(Context));
			APawn* Enemy = GetEnemyPawn(Context);
			const double Now = World ? World->GetTimeSeconds() : 0.0;
			auto Next = [&State, Now]() { ++State->Phase; State->PhaseSeconds = Now; };
			auto Finish = [&Context, &Label](const FString& Result)
			{
				Context.Test.AddInfo(FString::Printf(TEXT("approach measure: %s Result=%s"), *Label, *Result));
				return true;
			};
			if (State->Phase >= 2 && (!Wingman || Wingman != State->Wingman.Get() || GetPawnHealth(Wingman) <= 0.f) && State->Phase < 4)
			{
				return Finish(TEXT("Skipped(wingman died before the command)"));
			}

			switch (State->Phase)
			{
			case 0:
				if (!Player || !Wingman || !Enemy || GetPawnHealth(Wingman) <= 0.f || GetPawnHealth(Enemy) <= 0.f || IsWingmanOnGrenadeCooldown(Context))
				{
					return false;
				}
				if (UAbilitySystemComponent* AbilitySystem = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Player))
				{
					AbilitySystem->SetLooseGameplayTagCount(FGameplayTag::RequestGameplayTag(TEXT("Gameplay.DamageImmunity")), 1);
				}
				// 녹화 연습과 같은 자리.
				Player->SetActorLocation(FVector(3559.0, 1997.0, 160.0), false, nullptr, ETeleportType::TeleportPhysics);
				Player->GetController()->SetControlRotation(FRotator(0.0, -156.0, 0.0));
				Wingman->SetActorLocation(FVector(3559.0, 1997.0, 160.0) + FRotator(0.0, -156.0, 0.0).Vector() * 190.0, false, nullptr, ETeleportType::TeleportPhysics);
				Wingman->GetController()->SetControlRotation(FRotator(0.0, -156.0, 0.0));
				State->Wingman = Wingman;
				State->OldEnemy = Enemy;
				GEngine->Exec(World, TEXT("AgentWingman.Debug.Plan {\"reply\":\"ok\",\"steps\":[]}"));
				Next();
				return false;
			case 1:
				if (Now - State->PhaseSeconds < 0.5)
				{
					return false;
				}
				GEngine->Exec(World, TEXT("AgentWingman.Debug.KillTarget E1"));
				Next();
				return false;
			case 2:
				if (Now - State->PhaseSeconds > 45.0)
				{
					return Finish(TEXT("Skipped(enemy did not come)"));
				}
				if (Enemy && Enemy != State->OldEnemy.Get() && IsFocusedOnEnemy(Context))
				{
					Next();
				}
				return false;
			case 3:
				if (Now - State->PhaseSeconds < 5.0)
				{
					return false;
				}
				if (!Enemy || GetPawnHealth(Enemy) <= 0.f)
				{
					return Finish(TEXT("Skipped(enemy died before the command)"));
				}
				State->LogStart = Context.Log.GetLines().Num();
				GEngine->Exec(World, *FString::Printf(TEXT("AgentWingman.Debug.Plan {\"reply\":\"ok\",\"steps\":[%s,%s,{\"action\":\"HoldPosition\"}]}"), *CastJson(TEXT("E1")), *MoveJson(TEXT("CP_2"))));
				Next();
				return false;
			default:
				break;
			}

			const TArray<FLogCapture::FLine> Lines = Context.Log.GetLines();
			FString Cast = TEXT("-");
			int32 Approaches = 0;
			for (int32 Index = State->LogStart; Index < Lines.Num(); ++Index)
			{
				const FString& Text = Lines[Index].Text;
				Approaches += Text.StartsWith(TEXT("Approach ")) && Text.Contains(TEXT(" started: ")) ? 1 : 0;
				if (Text.Contains(TEXT("/1 finished: Result=")))
				{
					Text.Split(TEXT("Result="), nullptr, &Cast);
				}
				FString Queue;
				if (Text.StartsWith(TEXT("Queue ")) && Text.Split(TEXT(" finished: "), nullptr, &Queue))
				{
					return Finish(FString::Printf(TEXT("%s Throw=%s Approaches=%d Seconds=%.1f"), *Queue.Replace(TEXT("Result="), TEXT("")), *Cast, Approaches, Now - State->PhaseSeconds));
				}
			}
			return false;
		}, 120.0 };
	}

	bool RunApproachMeasure(FAutomationTestBase& Test, const TCHAR* ApproachSeconds)
	{
		TSharedRef<FScopedPluginSettings> Settings = MakeShared<FScopedPluginSettings>();
		TArray<FScriptStep> Steps;
		Steps.Add(Do(TEXT("approach seconds"), [Settings, ApproachSeconds](FContext&) { Settings->Set(TEXT("GrenadeApproachSeconds"), ApproachSeconds); }));
		Steps.Add(Until(TEXT("enemy pawn"), 30.0, [](FContext& Context) { return GetEnemyPawn(Context) != nullptr; }));
		Steps.Add(Wait(3.0));
		// 더 오래 하면 점령 점수로 경기가 끝나 맵을 다시 여는데, 그때 PIE가 Lyra 코드에서 죽는다(2026-12-28 헤드리스 로그). 한 번에 40~50초.
		for (int32 Try = 0; Try < 3; ++Try)
		{
			Steps.Add(MeasureLateThrow(FString::Printf(TEXT("Approach=%ss"), ApproachSeconds)));
		}
		RunInPIE(Test, MoveTemp(Steps), OneFightingBot());
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentMeasureApproachOffTest, "AgentWingman.Measure.Approach.Off",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAIAgentMeasureApproachOffTest::RunTest(const FString& Parameters) { return AgentWingman::PIETests::RunApproachMeasure(*this, TEXT("0")); }

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentMeasureApproachOnTest, "AgentWingman.Measure.Approach.On",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAIAgentMeasureApproachOnTest::RunTest(const FString& Parameters) { return AgentWingman::PIETests::RunApproachMeasure(*this, TEXT("8")); }

#endif // WITH_DEV_AUTOMATION_TESTS

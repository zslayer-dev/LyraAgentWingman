#include "AIAgentReplayProvider.h"

#include "AIAgentRecording.h"
#include "AgentWingmanLog.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"

// 녹화 당시 지연 재현. 0이면 다음 틱에 돌려준다.
static TAutoConsoleVariable<int32> CVarAgentWingmanReplayDelay(
	TEXT("AgentWingman.Replay.Delay"),
	0,
	TEXT("1이면 재생 결과를 녹화 당시 경과 시간 뒤에 돌려준다. 0이면 다음 틱."));

FAIAgentReplayProvider::~FAIAgentReplayProvider()
{
	CancelAll();
}

FString FAIAgentReplayProvider::Describe() const
{
	return TEXT("Mock");
}

bool FAIAgentReplayProvider::StartRequest(int32 RequestId, const FAIAgentProviderRequest& Request,
	FAIAgentProviderCompleteDelegate OnComplete, FAIAgentProviderResult& OutImmediateFailure)
{
	check(IsInGameThread());
	using namespace AgentWingman::Recording;

	OutImmediateFailure = FAIAgentProviderResult();
	OutImmediateFailure.RequestId = RequestId;

	const FString ScenarioId = MakeScenarioId(Request.CommandText, Request.bChat, Request.ChatHistory);

	FString Path;
	FString Source;
	if (!FindRecordingFile(ScenarioId, Path, Source))
	{
		OutImmediateFailure.Failure = EAIAgentRequestFailure::NoRecording;
		const FString SetName = GetReplaySet();
		OutImmediateFailure.FailureDetail = SetName.IsEmpty() ? ScenarioId
			: FString::Printf(TEXT("%s Set=%s%s"), *ScenarioId, *SetName, IsValidReplaySet(SetName) ? TEXT("") : TEXT(" (invalid name)"));
		return false;
	}

	FString Json;
	FRecording Recording;
	FString Error;
	if (!FFileHelper::LoadFileToString(Json, *Path) || !FromJsonString(Json, Recording, Error))
	{
		OutImmediateFailure.Failure = EAIAgentRequestFailure::Other;
		OutImmediateFailure.FailureDetail = FString::Printf(TEXT("RecordingInvalid:%s:%s"), *ScenarioId, Error.IsEmpty() ? TEXT("ReadFailed") : *Error);
		return false;
	}

	FAIAgentProviderResult Result;
	if (!BuildResultFromRecording(Recording, RequestId, Result, Error))
	{
		OutImmediateFailure.Failure = EAIAgentRequestFailure::Other;
		OutImmediateFailure.FailureDetail = FString::Printf(TEXT("RecordingInvalid:%s:%s"), *ScenarioId, *Error);
		return false;
	}

	const FString CurrentSchemaHash = GetSchemaHash(Request.bChat);
	if (!Recording.SchemaHash.IsEmpty() && Recording.SchemaHash != CurrentSchemaHash)
	{
		// 스키마가 바뀐 뒤의 녹화다. 그대로 재생하되 알린다(재녹화 판단은 사람이).
		UE_LOG(LogAgentWingman, Warning, TEXT("Replay %s: SchemaHash mismatch (recorded=%s current=%s)"),
			*ScenarioId, *Recording.SchemaHash, *CurrentSchemaHash);
	}

	// 시스템 지시가 바뀐 뒤의 녹화(M2.2). 스키마와 같은 방식으로 알리기만 한다.
	const FString CurrentPromptHash = GetPromptHash(Request.bChat);
	if (!Recording.PromptHash.IsEmpty() && Recording.PromptHash != CurrentPromptHash)
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Replay %s: PromptHash mismatch (recorded=%s current=%s)"),
			*ScenarioId, *Recording.PromptHash, *CurrentPromptHash);
	}

	// 월드의 ID·종류 집합이 녹화 때와 다르다(M2 결정: 경고만, 재생은 계속). 없는 대상은 실행 전 대상 검증이 막는다.
	if (IsContextHashMismatch(Recording, Request.ContextHash))
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Replay context mismatch: %s (recorded=%s current=%s)"),
			*ScenarioId, *Recording.ContextHash, *Request.ContextHash);
	}

	const float Delay = CVarAgentWingmanReplayDelay.GetValueOnGameThread() != 0 ? FMath::Max(Recording.ElapsedSeconds, 0.f) : 0.f;
	Result.ElapsedSeconds = Delay;

	UE_LOG(LogAgentWingman, Log, TEXT("Replay %s: Request %d Source=%s Delay=%.2f (recorded %.2f) Model=%s"),
		*ScenarioId, RequestId, *Source, Delay, Recording.ElapsedSeconds, *Recording.Model);

	const TWeakPtr<FAIAgentReplayProvider> WeakThis = SharedThis(this);
	const FTSTicker::FDelegateHandle Handle = FTSTicker::GetCoreTicker().AddTicker(TEXT("AgentWingmanReplay"), Delay,
		[WeakThis, RequestId](float)
		{
			if (!IsInGameThread())
			{
				UE_LOG(LogAgentWingman, Warning, TEXT("Request %d discarded: off game thread"), RequestId);
				return false;
			}
			if (const TSharedPtr<FAIAgentReplayProvider> PinnedThis = WeakThis.Pin())
			{
				PinnedThis->HandleTick(RequestId);
			}
			return false; // 한 번만
		});

	Pending.Add(RequestId, FPendingReplay{ Handle, MoveTemp(Result), MoveTemp(OnComplete) });
	return true;
}

void FAIAgentReplayProvider::HandleTick(int32 RequestId)
{
	FPendingReplay Entry;
	if (!Pending.RemoveAndCopyValue(RequestId, Entry))
	{
		return;
	}
	// 실행 중인 티커는 false를 돌려 스스로 지워지므로 RemoveTicker를 부르지 않는다.
	Entry.OnComplete.ExecuteIfBound(Entry.Result);
}

void FAIAgentReplayProvider::CancelAll()
{
	TMap<int32, FPendingReplay> ToCancel = MoveTemp(Pending);
	Pending.Reset();

	for (TPair<int32, FPendingReplay>& Pair : ToCancel)
	{
		FTSTicker::RemoveTicker(Pair.Value.TickerHandle);
	}
}

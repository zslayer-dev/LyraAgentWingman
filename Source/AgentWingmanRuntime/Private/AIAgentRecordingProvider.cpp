#include "AIAgentRecordingProvider.h"

#include "AIAgentRecording.h"
#include "AgentWingmanLog.h"

FAIAgentRecordingProvider::FAIAgentRecordingProvider(const TSharedRef<IAIAgentProvider>& InInner, const FString& InProfileName, const FString& InWireFormat)
	: Inner(InInner)
	, ProfileName(InProfileName)
	, WireFormat(InWireFormat)
{
}

FAIAgentRecordingProvider::~FAIAgentRecordingProvider()
{
	CancelAll();
}

FString FAIAgentRecordingProvider::Describe() const
{
	return Inner->Describe() + TEXT(" Record=1");
}

bool FAIAgentRecordingProvider::StartRequest(int32 RequestId, const FAIAgentProviderRequest& Request,
	FAIAgentProviderCompleteDelegate OnComplete, FAIAgentProviderResult& OutImmediateFailure)
{
	// 값만 잡는다: 기록기가 먼저 사라져도 람다는 안전하다. 바깥 OnComplete는 서브시스템의 약참조 델리게이트.
	FAIAgentProviderCompleteDelegate Wrapped = FAIAgentProviderCompleteDelegate::CreateLambda(
		[OnComplete, CommandText = Request.CommandText, ContextHash = Request.ContextHash, bChat = Request.bChat, ChatHistory = Request.ChatHistory, ProfileName = ProfileName, WireFormat = WireFormat](const FAIAgentProviderResult& Result)
		{
			if (Result.HttpStatus > 0 && !Result.ResponseBody.IsEmpty())
			{
				const AgentWingman::Recording::FRecording Recording =
					AgentWingman::Recording::MakeRecording(CommandText, ProfileName, WireFormat, Result, ContextHash, bChat, ChatHistory);
				// 헤더·키 흔적 검사는 SaveRecording 안에서 한다.
				FString Path;
				FString Error;
				if (AgentWingman::Recording::SaveRecording(Recording, Path, Error))
				{
					UE_LOG(LogAgentWingman, Log, TEXT("Recorded %s -> %s (Request %d Status=%d Kind=%s)"),
						*Recording.ScenarioId, *Path, Result.RequestId, Result.HttpStatus, *Recording.ExpectKind);
				}
				else
				{
					UE_LOG(LogAgentWingman, Warning, TEXT("Record skipped %s: %s (Request %d)"), *Recording.ScenarioId, *Error, Result.RequestId);
				}
			}
			else
			{
				UE_LOG(LogAgentWingman, Log, TEXT("Record skipped: no response body (Request %d Reason=%s)"),
					Result.RequestId, LexToString(Result.Failure));
			}

			OnComplete.ExecuteIfBound(Result);
		});

	return Inner->StartRequest(RequestId, Request, MoveTemp(Wrapped), OutImmediateFailure);
}

void FAIAgentRecordingProvider::CancelAll()
{
	Inner->CancelAll();
}

#include "AIAgentMetrics.h"

#include "AIAgentPlanSchema.h"
#include "AIAgentRecording.h"
#include "AgentWingmanLog.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

static TAutoConsoleVariable<bool> CVarAgentWingmanMetrics(
	TEXT("AgentWingman.Metrics"),
	true,
	TEXT("1이면 요청·이동·큐 단계·음성 입력·음성 대답 결과마다 Saved/AgentWingman/Metrics/metrics_<날짜>.jsonl에 한 줄을 붙인다."));

namespace AgentWingman::Metrics
{
	bool IsEnabled()
	{
		return CVarAgentWingmanMetrics.GetValueOnGameThread();
	}

	FString GetMetricsDir()
	{
		return FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("AgentWingman") / TEXT("Metrics"));
	}

	void ReadUsage(const FString& ResponseBody, int32& OutPromptTokens, int32& OutCompletionTokens, int32& OutCachedTokens)
	{
		OutPromptTokens = OutCompletionTokens = OutCachedTokens = -1;
		if (ResponseBody.IsEmpty())
		{
			return;
		}

		TSharedPtr<FJsonObject> Root;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(ResponseBody);
		if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
		{
			return;
		}

		const TSharedPtr<FJsonObject>* Usage = nullptr;
		if (!Root->TryGetObjectField(TEXT("usage"), Usage) || !Usage || !Usage->IsValid())
		{
			return;
		}
		(*Usage)->TryGetNumberField(TEXT("prompt_tokens"), OutPromptTokens);
		(*Usage)->TryGetNumberField(TEXT("completion_tokens"), OutCompletionTokens);

		const TSharedPtr<FJsonObject>* Details = nullptr;
		if ((*Usage)->TryGetObjectField(TEXT("prompt_tokens_details"), Details) && Details && Details->IsValid())
		{
			(*Details)->TryGetNumberField(TEXT("cached_tokens"), OutCachedTokens);
		}
	}

	void SetProvider(FEntry& Entry, const FString& Label, const FString& ProfileModel, const FString& ProfileReasoningEffort)
	{
		// 공급자를 부르지 않는 경로.
		const bool bLocal = Label == RuleProviderName || Label == DebugProviderName;
		Entry.Provider = Label;
		Entry.Profile = (bLocal || Label == MockProviderName) ? FString() : Label;
		Entry.FallbackModel = bLocal ? FString() : ProfileModel;
		Entry.FallbackReasoningEffort = bLocal ? FString() : ProfileReasoningEffort;
	}

	FString MakeLine(const FEntry& Entry, const FAIAgentProviderResult& Result)
	{
		int32 PromptTokens = -1;
		int32 CompletionTokens = -1;
		int32 CachedTokens = -1;
		ReadUsage(Result.ResponseBody, PromptTokens, CompletionTokens, CachedTokens);

		const TSharedRef<FJsonObject> Line = MakeShared<FJsonObject>();
		Line->SetStringField(TEXT("tsUtc"), FDateTime::UtcNow().ToIso8601());
		Line->SetNumberField(TEXT("requestId"), Entry.RequestId);
		Line->SetStringField(TEXT("provider"), Entry.Provider);
		Line->SetStringField(TEXT("profile"), Entry.Profile);
		Line->SetStringField(TEXT("model"), Result.Model.IsEmpty() ? Entry.FallbackModel : Result.Model);
		Line->SetStringField(TEXT("reasoningEffort"), Result.Model.IsEmpty() ? Entry.FallbackReasoningEffort : Result.ReasoningEffort);
		Line->SetBoolField(TEXT("cold"), Entry.bColdGuess);
		Line->SetNumberField(TEXT("elapsedSeconds"), Result.ElapsedSeconds);
		Line->SetNumberField(TEXT("wallSeconds"), Entry.WallSeconds);
		Line->SetNumberField(TEXT("ackMs"), Entry.AckMs);
		Line->SetStringField(TEXT("result"), AgentWingman::Recording::DescribeResultKind(Result));
		Line->SetStringField(TEXT("detail"), Result.FailureDetail);
		Line->SetNumberField(TEXT("steps"), (Result.IsSuccess() && Result.ParseResult.IsPlan()) ? Result.ParseResult.Plan.Steps.Num() : 0);
		Line->SetNumberField(TEXT("httpStatus"), Result.HttpStatus);
		Line->SetStringField(TEXT("scenarioId"), Entry.ScenarioId);
		Line->SetStringField(TEXT("schemaHash"), AgentWingman::Recording::GetSchemaHash());
		Line->SetNumberField(TEXT("promptTokens"), PromptTokens);
		Line->SetNumberField(TEXT("completionTokens"), CompletionTokens);
		Line->SetNumberField(TEXT("cachedTokens"), CachedTokens);
		Line->SetStringField(TEXT("commandText"), Entry.CommandText);

		// 한 줄 JSON(압축 출력은 줄바꿈이 없다). 문자열 안의 줄바꿈은 \n으로 이스케이프된다.
		return AgentWingman::PlanSchema::JsonObjectToCondensedString(Line);
	}

	FString MakeMoveLine(const FMoveEntry& Entry)
	{
		const TSharedRef<FJsonObject> Line = MakeShared<FJsonObject>();
		Line->SetStringField(TEXT("tsUtc"), FDateTime::UtcNow().ToIso8601());
		Line->SetStringField(TEXT("event"), TEXT("move"));
		Line->SetNumberField(TEXT("requestId"), Entry.RequestId);
		Line->SetStringField(TEXT("targetId"), Entry.TargetId);
		Line->SetNumberField(TEXT("moveStartMs"), Entry.MoveStartMs);
		Line->SetNumberField(TEXT("moveEndMs"), Entry.MoveEndMs);
		Line->SetStringField(TEXT("result"), Entry.Result);
		return AgentWingman::PlanSchema::JsonObjectToCondensedString(Line);
	}

	FString MakeStepLine(const FStepEntry& Entry)
	{
		const TSharedRef<FJsonObject> Line = MakeShared<FJsonObject>();
		Line->SetStringField(TEXT("tsUtc"), FDateTime::UtcNow().ToIso8601());
		Line->SetStringField(TEXT("event"), TEXT("step"));
		Line->SetNumberField(TEXT("requestId"), Entry.RequestId);
		Line->SetNumberField(TEXT("step"), Entry.StepNumber);
		Line->SetStringField(TEXT("action"), Entry.Action);
		Line->SetNumberField(TEXT("stepStartMs"), Entry.StepStartMs);
		Line->SetNumberField(TEXT("stepEndMs"), Entry.StepEndMs);
		Line->SetStringField(TEXT("result"), Entry.Result);
		return AgentWingman::PlanSchema::JsonObjectToCondensedString(Line);
	}

	FString MakeVoiceLine(const FVoiceEntry& Entry)
	{
		const TSharedRef<FJsonObject> Line = MakeShared<FJsonObject>();
		Line->SetStringField(TEXT("tsUtc"), FDateTime::UtcNow().ToIso8601());
		Line->SetStringField(TEXT("event"), TEXT("voice"));
		Line->SetNumberField(TEXT("voiceId"), Entry.VoiceId);
		Line->SetNumberField(TEXT("requestId"), Entry.RequestId);
		Line->SetNumberField(TEXT("openMs"), Entry.OpenMs);
		Line->SetNumberField(TEXT("firstAudioMs"), Entry.FirstAudioMs);
		Line->SetNumberField(TEXT("recordMs"), Entry.RecordMs);
		Line->SetNumberField(TEXT("convertMs"), Entry.ConvertMs);
		Line->SetNumberField(TEXT("httpMs"), Entry.HttpMs);
		Line->SetNumberField(TEXT("textMs"), Entry.TextMs);
		Line->SetNumberField(TEXT("commandMs"), Entry.CommandMs);
		Line->SetStringField(TEXT("result"), Entry.Result);
		Line->SetNumberField(TEXT("spanMs"), Entry.SpanMs);
		Line->SetStringField(TEXT("firstText"), Entry.FirstText);
		Line->SetStringField(TEXT("rawText"), Entry.RawText);
		Line->SetStringField(TEXT("text"), Entry.Text);
		return AgentWingman::PlanSchema::JsonObjectToCondensedString(Line);
	}

	FString MakeSpeechLine(const FSpeechEntry& Entry)
	{
		const TSharedRef<FJsonObject> Line = MakeShared<FJsonObject>();
		Line->SetStringField(TEXT("tsUtc"), FDateTime::UtcNow().ToIso8601());
		Line->SetStringField(TEXT("event"), TEXT("speech"));
		Line->SetNumberField(TEXT("speechId"), Entry.SpeechId);
		Line->SetNumberField(TEXT("requestId"), Entry.RequestId);
		Line->SetNumberField(TEXT("httpMs"), Entry.HttpMs);
		Line->SetNumberField(TEXT("readyMs"), Entry.ReadyMs);
		Line->SetNumberField(TEXT("firstSoundMs"), Entry.FirstSoundMs);
		Line->SetNumberField(TEXT("replyToSoundMs"), Entry.ReplyToSoundMs);
		Line->SetNumberField(TEXT("audioMs"), Entry.AudioMs);
		Line->SetNumberField(TEXT("gapMs"), Entry.GapMs);
		Line->SetStringField(TEXT("result"), Entry.Result);
		Line->SetStringField(TEXT("text"), Entry.Text);
		return AgentWingman::PlanSchema::JsonObjectToCondensedString(Line);
	}

	static void AppendLineToTodayFile(const FString& LineText)
	{
		const FString Path = GetMetricsDir() / FString::Printf(TEXT("metrics_%s.jsonl"), *FDateTime::UtcNow().ToString(TEXT("%Y%m%d")));
		const FString Line = LineText + TEXT("\n");

		// FILEWRITE_Append로 이어 쓴다(FileManager.h). 폴더는 파일 작성기가 만든다(FileManagerGeneric.cpp MakeDirectory).
		if (!FFileHelper::SaveStringToFile(Line, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get(), FILEWRITE_Append))
		{
			UE_LOG(LogAgentWingman, Warning, TEXT("Metrics write failed: %s"), *Path);
		}
	}

	void Append(const FEntry& Entry, const FAIAgentProviderResult& Result)
	{
		if (IsEnabled())
		{
			AppendLineToTodayFile(MakeLine(Entry, Result));
		}
	}

	void AppendMove(const FMoveEntry& Entry)
	{
		if (IsEnabled())
		{
			AppendLineToTodayFile(MakeMoveLine(Entry));
		}
	}

	void AppendStep(const FStepEntry& Entry)
	{
		if (IsEnabled())
		{
			AppendLineToTodayFile(MakeStepLine(Entry));
		}
	}

	void AppendVoice(const FVoiceEntry& Entry)
	{
		if (IsEnabled())
		{
			AppendLineToTodayFile(MakeVoiceLine(Entry));
		}
	}

	void AppendSpeech(const FSpeechEntry& Entry)
	{
		if (IsEnabled())
		{
			AppendLineToTodayFile(MakeSpeechLine(Entry));
		}
	}
}

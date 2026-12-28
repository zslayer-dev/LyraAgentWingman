#include "AIAgentRecording.h"

#include "AIAgentPlanSchema.h"
#include "AIAgentWireFormat.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Interfaces/IHttpResponse.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

// 자동화가 쓴다. 사람이 PIE에서 다시 녹화한 Saved 파일이 고정 자료를 가리지 않게 한다(M3.6).
static TAutoConsoleVariable<bool> CVarAgentWingmanReplayPluginOnly(
	TEXT("AgentWingman.Replay.PluginOnly"),
	false,
	TEXT("1이면 재생할 때 Saved의 녹화를 건너뛰고 플러그인 고정 자료(Tests/Recordings)만 쓴다. 0이면 Saved가 먼저."));

// 같은 문장을 여러 공급자로 녹화하면 파일 이름이 겹친다. 공급자마다 하위 폴더로 나누고 여기서 고른다(M3.9).
static TAutoConsoleVariable<FString> CVarAgentWingmanReplaySet(
	TEXT("AgentWingman.Replay.Set"),
	TEXT(""),
	TEXT("재생할 녹화 묶음(Recordings 아래 폴더 이름, 예: vLLM). 비우면 기본 폴더. 고른 묶음에 녹화가 없으면 기본 폴더로 넘어가지 않고 NoRecording으로 끝난다."));

namespace AgentWingman::Recording
{
	FString NormalizeCommand(const FString& CommandText)
	{
		FString Out;
		Out.Reserve(CommandText.Len());
		bool bPendingSpace = false;
		for (const TCHAR Char : CommandText)
		{
			if (FChar::IsWhitespace(Char))
			{
				bPendingSpace = !Out.IsEmpty();
				continue;
			}
			if (bPendingSpace)
			{
				Out.AppendChar(TEXT(' '));
				bPendingSpace = false;
			}
			Out.AppendChar(FChar::ToLower(Char));
		}
		return Out;
	}

	FString HashPrefix12(const FString& Text)
	{
		const auto Utf8 = StringCast<UTF8CHAR>(*Text, Text.Len());
		const FSHAHash Hash = FSHA1::HashBuffer(Utf8.Get(), Utf8.Length());
		return Hash.ToString().Left(12).ToLower();
	}

	FString MakeScenarioId(const FString& CommandText, bool bChat, const TArray<FAIAgentChatTurn>& ChatHistory)
	{
		FString Key = NormalizeCommand(CommandText);
		if (bChat)
		{
			// 정규화한 글에는 줄바꿈이 없어 구분자로 쓴다.
			for (const FAIAgentChatTurn& Turn : ChatHistory)
			{
				Key += TEXT("\n") + NormalizeCommand(Turn.PlayerText) + TEXT("\n") + NormalizeCommand(Turn.Reply);
			}
		}
		return (bChat ? TEXT("chat_") : TEXT("cmd_")) + HashPrefix12(Key);
	}

	FString GetSchemaHash(bool bChat)
	{
		const TSharedPtr<FJsonObject> Tool = bChat ? nullptr : AgentWingman::PlanSchema::BuildSubmitPlanTool();
		return Tool.IsValid() ? HashPrefix12(AgentWingman::PlanSchema::JsonObjectToCondensedString(Tool.ToSharedRef())) : FString(TEXT("none"));
	}

	FString GetPromptHash(bool bChat)
	{
		return HashPrefix12(bChat ? AgentWingman::Prompt::GetChatPrompt() : FString(AgentWingman::Prompt::GetSystemPrompt()));
	}

	FString DescribeResultKind(const FAIAgentProviderResult& Result)
	{
		if (Result.Failure == EAIAgentRequestFailure::None)
		{
			return Result.ParseResult.IsPlan() ? TEXT("Plan") : TEXT("TextOnly");
		}
		return LexToString(Result.Failure);
	}

	TArray<FString> GetStepActions(const FAIAgentPlan& Plan)
	{
		TArray<FString> Actions;
		for (const FAIAgentPlanStep& Step : Plan.Steps)
		{
			Actions.Add(Step.Action);
		}
		return Actions;
	}

	FRecording MakeRecording(const FString& CommandText, const FString& ProfileName, const FString& WireFormat, const FAIAgentProviderResult& Result,
		const FString& ContextHash, bool bChat, const TArray<FAIAgentChatTurn>& ChatHistory)
	{
		FRecording Recording;
		Recording.ScenarioId = MakeScenarioId(CommandText, bChat, ChatHistory);
		Recording.CommandText = CommandText;
		Recording.NormalizedCommand = NormalizeCommand(CommandText);
		Recording.RecordedAtUtc = FDateTime::UtcNow().ToIso8601();
		Recording.Profile = ProfileName;
		Recording.Model = Result.Model;
		Recording.ReasoningEffort = Result.ReasoningEffort;
		Recording.WireFormat = WireFormat;
		Recording.SchemaHash = GetSchemaHash(bChat);
		Recording.PromptHash = GetPromptHash(bChat);
		Recording.ContextHash = ContextHash;
		Recording.RequestBody = Result.RequestBody;
		Recording.HttpStatus = Result.HttpStatus;
		Recording.ElapsedSeconds = Result.ElapsedSeconds;
		Recording.ResponseBody = Result.ResponseBody;
		Recording.ExpectKind = DescribeResultKind(Result);
		if (Result.Failure == EAIAgentRequestFailure::None && Result.ParseResult.IsPlan())
		{
			Recording.ExpectSteps = Result.ParseResult.Plan.Steps.Num();
			Recording.ExpectActions = GetStepActions(Result.ParseResult.Plan);
			Recording.ExpectReply = Result.ParseResult.Plan.Reply;
		}
		return Recording;
	}

	FString ToJsonString(const FRecording& Recording)
	{
		const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetNumberField(TEXT("format"), Recording.Format);
		Root->SetStringField(TEXT("scenarioId"), Recording.ScenarioId);
		Root->SetStringField(TEXT("commandText"), Recording.CommandText);
		Root->SetStringField(TEXT("normalizedCommand"), Recording.NormalizedCommand);
		Root->SetStringField(TEXT("recordedAtUtc"), Recording.RecordedAtUtc);
		Root->SetStringField(TEXT("profile"), Recording.Profile);
		Root->SetStringField(TEXT("model"), Recording.Model);
		Root->SetStringField(TEXT("reasoningEffort"), Recording.ReasoningEffort);
		Root->SetStringField(TEXT("wireFormat"), Recording.WireFormat);
		Root->SetStringField(TEXT("schemaHash"), Recording.SchemaHash);
		Root->SetStringField(TEXT("promptHash"), Recording.PromptHash);
		if (!Recording.ContextHash.IsEmpty())
		{
			Root->SetStringField(TEXT("contextHash"), Recording.ContextHash);
		}
		Root->SetNumberField(TEXT("httpStatus"), Recording.HttpStatus);
		Root->SetNumberField(TEXT("elapsedSeconds"), Recording.ElapsedSeconds);

		const TSharedRef<FJsonObject> Expect = MakeShared<FJsonObject>();
		Expect->SetStringField(TEXT("kind"), Recording.ExpectKind);
		Expect->SetNumberField(TEXT("steps"), Recording.ExpectSteps);
		TArray<TSharedPtr<FJsonValue>> Actions;
		for (const FString& Action : Recording.ExpectActions)
		{
			Actions.Add(MakeShared<FJsonValueString>(Action));
		}
		Expect->SetArrayField(TEXT("actions"), Actions);
		Expect->SetStringField(TEXT("reply"), Recording.ExpectReply);
		Root->SetObjectField(TEXT("expect"), Expect);

		// 본문은 끝에 둔다(사람이 파일을 열었을 때 요약이 먼저 보이게).
		Root->SetStringField(TEXT("requestBody"), Recording.RequestBody);
		Root->SetStringField(TEXT("responseBody"), Recording.ResponseBody);

		FString Out;
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Out);
		FJsonSerializer::Serialize(Root, Writer);
		return Out;
	}

	bool FromJsonString(const FString& Json, FRecording& OutRecording, FString& OutError)
	{
		TSharedPtr<FJsonObject> Root;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
		if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
		{
			OutError = TEXT("NotJson");
			return false;
		}

		OutRecording = FRecording();
		if (!Root->TryGetNumberField(TEXT("format"), OutRecording.Format) || OutRecording.Format != FormatVersion)
		{
			OutError = TEXT("BadFormatVersion");
			return false;
		}
		if (!Root->TryGetStringField(TEXT("scenarioId"), OutRecording.ScenarioId)
			|| !Root->TryGetStringField(TEXT("responseBody"), OutRecording.ResponseBody)
			|| !Root->TryGetNumberField(TEXT("httpStatus"), OutRecording.HttpStatus))
		{
			OutError = TEXT("MissingField");
			return false;
		}

		Root->TryGetStringField(TEXT("commandText"), OutRecording.CommandText);
		Root->TryGetStringField(TEXT("normalizedCommand"), OutRecording.NormalizedCommand);
		Root->TryGetStringField(TEXT("recordedAtUtc"), OutRecording.RecordedAtUtc);
		Root->TryGetStringField(TEXT("profile"), OutRecording.Profile);
		Root->TryGetStringField(TEXT("model"), OutRecording.Model);
		Root->TryGetStringField(TEXT("reasoningEffort"), OutRecording.ReasoningEffort);
		Root->TryGetStringField(TEXT("wireFormat"), OutRecording.WireFormat);
		Root->TryGetStringField(TEXT("schemaHash"), OutRecording.SchemaHash);
		Root->TryGetStringField(TEXT("promptHash"), OutRecording.PromptHash);
		Root->TryGetStringField(TEXT("contextHash"), OutRecording.ContextHash);
		Root->TryGetStringField(TEXT("requestBody"), OutRecording.RequestBody);
		Root->TryGetNumberField(TEXT("elapsedSeconds"), OutRecording.ElapsedSeconds);

		const TSharedPtr<FJsonObject>* Expect = nullptr;
		if (Root->TryGetObjectField(TEXT("expect"), Expect) && Expect && Expect->IsValid())
		{
			(*Expect)->TryGetStringField(TEXT("kind"), OutRecording.ExpectKind);
			(*Expect)->TryGetNumberField(TEXT("steps"), OutRecording.ExpectSteps);
			(*Expect)->TryGetStringArrayField(TEXT("actions"), OutRecording.ExpectActions);
			(*Expect)->TryGetStringField(TEXT("reply"), OutRecording.ExpectReply);
		}
		return true;
	}

	bool IsContextHashMismatch(const FRecording& Recording, const FString& CurrentContextHash)
	{
		return !Recording.ContextHash.IsEmpty() && !CurrentContextHash.IsEmpty() && Recording.ContextHash != CurrentContextHash;
	}

	bool ContainsSecretMarkers(const FString& Json)
	{
		// 녹화 파일 전체(요청 본문 포함)에서 헤더·키 흔적을 찾는다. 대소문자 무시.
		const TCHAR* const Markers[] = { TEXT("authorization"), TEXT("bearer "), TEXT("\"headers\""), TEXT("api_key"), TEXT("x-goog-api-key") };
		for (const TCHAR* Marker : Markers)
		{
			if (Json.Contains(Marker, ESearchCase::IgnoreCase))
			{
				return true;
			}
		}
		return false;
	}

	bool BuildResultFromRecording(const FRecording& Recording, int32 RequestId, FAIAgentProviderResult& OutResult, FString& OutError)
	{
		int64 FormatValue = 0;
		if (!Recording.WireFormat.IsEmpty())
		{
			FormatValue = StaticEnum<EAIAgentWireFormat>()->GetValueByNameString(Recording.WireFormat);
			if (FormatValue == INDEX_NONE)
			{
				OutError = TEXT("UnknownWireFormat:") + Recording.WireFormat;
				return false;
			}
		}
		const TSharedPtr<IAIAgentWireFormat> Format = IAIAgentWireFormat::Create(static_cast<EAIAgentWireFormat>(FormatValue));
		if (!Format.IsValid())
		{
			OutError = TEXT("FormatNotImplemented:") + Recording.WireFormat;
			return false;
		}

		OutResult = FAIAgentProviderResult();
		OutResult.RequestId = RequestId;
		OutResult.HttpStatus = Recording.HttpStatus;
		OutResult.ResponseBody = Recording.ResponseBody;
		OutResult.Model = Recording.Model;
		OutResult.ReasoningEffort = Recording.ReasoningEffort;
		OutResult.RecordedProfile = Recording.Profile;

		// HTTP 공급자 HandleRequestComplete와 같은 분기(AIAgentHttpProvider.cpp).
		if (!EHttpResponseCodes::IsOk(Recording.HttpStatus))
		{
			OutResult.Failure = EAIAgentRequestFailure::HttpStatus;
		}
		else
		{
			OutResult.ParseResult = Format->ParseResponseBody(Recording.ResponseBody);
			if (OutResult.ParseResult.IsFailed())
			{
				OutResult.Failure = EAIAgentRequestFailure::ParseFailed;
				OutResult.FailureDetail = OutResult.ParseResult.FailReason;
			}
		}
		return true;
	}

	bool MatchesExpectation(const FRecording& Recording, const FAIAgentProviderResult& Result, FString& OutDiff)
	{
		const FString Kind = DescribeResultKind(Result);
		if (Kind != Recording.ExpectKind)
		{
			OutDiff = FString::Printf(TEXT("kind %s != %s"), *Kind, *Recording.ExpectKind);
			return false;
		}
		if (Result.Failure == EAIAgentRequestFailure::None && Result.ParseResult.IsPlan())
		{
			const FAIAgentPlan& Plan = Result.ParseResult.Plan;
			if (Plan.Steps.Num() != Recording.ExpectSteps)
			{
				OutDiff = FString::Printf(TEXT("steps %d != %d"), Plan.Steps.Num(), Recording.ExpectSteps);
				return false;
			}
			const TArray<FString> Actions = GetStepActions(Plan);
			if (Actions != Recording.ExpectActions)
			{
				OutDiff = FString::Printf(TEXT("actions [%s] != [%s]"), *FString::Join(Actions, TEXT(",")), *FString::Join(Recording.ExpectActions, TEXT(",")));
				return false;
			}
			if (Plan.Reply != Recording.ExpectReply)
			{
				OutDiff = TEXT("reply differs");
				return false;
			}
		}
		return true;
	}

	FString GetSavedRecordingDir()
	{
		return FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("AgentWingman") / TEXT("Recordings"));
	}

	FString GetPluginRecordingDir()
	{
		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("AgentWingman"));
		if (!Plugin.IsValid())
		{
			return FString();
		}
		return FPaths::ConvertRelativePathToFull(Plugin->GetBaseDir() / TEXT("Tests") / TEXT("Recordings"));
	}

	FString GetReplaySet()
	{
		return CVarAgentWingmanReplaySet.GetValueOnGameThread().TrimStartAndEnd();
	}

	bool IsValidReplaySet(const FString& SetName)
	{
		// 폴더 이름으로 쓰므로 경로 문자('/', '\\', '.', ':')가 들어올 수 없게 허용 문자를 정해 둔다.
		for (const TCHAR Char : SetName)
		{
			const bool bAllowed = (Char >= TEXT('a') && Char <= TEXT('z')) || (Char >= TEXT('A') && Char <= TEXT('Z'))
				|| (Char >= TEXT('0') && Char <= TEXT('9')) || Char == TEXT('-') || Char == TEXT('_');
			if (!bAllowed)
			{
				return false;
			}
		}
		return true;
	}

	bool FindRecordingFile(const FString& ScenarioId, FString& OutPath, FString& OutSource)
	{
		const FString SetName = GetReplaySet();
		if (!IsValidReplaySet(SetName))
		{
			return false;
		}
		const FString FileName = SetName.IsEmpty() ? ScenarioId + TEXT(".json") : SetName / ScenarioId + TEXT(".json");
		const FString SourceSuffix = SetName.IsEmpty() ? FString() : TEXT("/") + SetName;

		const FString SavedPath = GetSavedRecordingDir() / FileName;
		if (!CVarAgentWingmanReplayPluginOnly.GetValueOnGameThread() && IFileManager::Get().FileExists(*SavedPath))
		{
			OutPath = SavedPath;
			OutSource = TEXT("Saved") + SourceSuffix;
			return true;
		}

		const FString PluginDir = GetPluginRecordingDir();
		if (!PluginDir.IsEmpty())
		{
			const FString PluginPath = PluginDir / FileName;
			if (IFileManager::Get().FileExists(*PluginPath))
			{
				OutPath = PluginPath;
				OutSource = TEXT("Plugin") + SourceSuffix;
				return true;
			}
		}
		return false;
	}

	bool SaveRecording(const FRecording& Recording, FString& OutPath, FString& OutError)
	{
		OutPath = GetSavedRecordingDir() / (Recording.ScenarioId + TEXT(".json"));

		// 저장 경로가 하나뿐이도록 검사를 여기에 둔다(호출하는 쪽이 빠뜨려도 막힘).
		const FString Json = ToJsonString(Recording);
		if (ContainsSecretMarkers(Json))
		{
			OutError = TEXT("SecretMarker");
			return false;
		}
		if (!FFileHelper::SaveStringToFile(Json, *OutPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
		{
			OutError = TEXT("WriteFailed");
			return false;
		}
		return true;
	}
}

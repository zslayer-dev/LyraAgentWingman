#include "AIAgentRecording.h"

#include "AIAgentPlanSchema.h"
#include "AIAgentWireFormat.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "Interfaces/IHttpResponse.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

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

	FString MakeScenarioId(const FString& CommandText)
	{
		return TEXT("cmd_") + HashPrefix12(NormalizeCommand(CommandText));
	}

	FString GetSchemaHash()
	{
		const TSharedPtr<FJsonObject> Tool = AgentWingman::PlanSchema::BuildSubmitPlanTool();
		return Tool.IsValid() ? HashPrefix12(AgentWingman::PlanSchema::JsonObjectToCondensedString(Tool.ToSharedRef())) : FString(TEXT("none"));
	}

	FString GetPromptHash()
	{
		return HashPrefix12(AgentWingman::Prompt::GetSystemPrompt());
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
		const FString& ContextHash)
	{
		FRecording Recording;
		Recording.ScenarioId = MakeScenarioId(CommandText);
		Recording.CommandText = CommandText;
		Recording.NormalizedCommand = NormalizeCommand(CommandText);
		Recording.RecordedAtUtc = FDateTime::UtcNow().ToIso8601();
		Recording.Profile = ProfileName;
		Recording.Model = Result.Model;
		Recording.ReasoningEffort = Result.ReasoningEffort;
		Recording.WireFormat = WireFormat;
		Recording.SchemaHash = GetSchemaHash();
		Recording.PromptHash = GetPromptHash();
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

	bool FindRecordingFile(const FString& ScenarioId, FString& OutPath, FString& OutSource)
	{
		const FString FileName = ScenarioId + TEXT(".json");

		const FString SavedPath = GetSavedRecordingDir() / FileName;
		if (IFileManager::Get().FileExists(*SavedPath))
		{
			OutPath = SavedPath;
			OutSource = TEXT("Saved");
			return true;
		}

		const FString PluginDir = GetPluginRecordingDir();
		if (!PluginDir.IsEmpty())
		{
			const FString PluginPath = PluginDir / FileName;
			if (IFileManager::Get().FileExists(*PluginPath))
			{
				OutPath = PluginPath;
				OutSource = TEXT("Plugin");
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

// M1.3 자동화 테스트: AgentWingman.Replay.*
// 네트워크를 쓰지 않는다. 시나리오 ID 규칙, 녹화 왕복, 플러그인 Tests/Recordings 고정 자료, 재생 공급자 즉시 실패를 본다.

#include "AIAgentMetrics.h"
#include "AIAgentPlanSchema.h"
#include "AIAgentRecording.h"
#include "AIAgentRecordingProvider.h"
#include "AIAgentReplayProvider.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace AgentWingman::ReplayTests
{
	/** 손으로 쓴 Chat Completions 응답(실호출 아님). usage 포함. */
	/** 시작하자마자 정해진 결과를 넘기는 가짜 안쪽 공급자(기록기 시험용, 네트워크 없음). */
	class FImmediateProvider : public IAIAgentProvider
	{
	public:
		explicit FImmediateProvider(const FAIAgentProviderResult& InResult) : Result(InResult) {}
		virtual FString Describe() const override { return TEXT("Immediate"); }
		virtual bool StartRequest(int32 RequestId, const FAIAgentProviderRequest&, FAIAgentProviderCompleteDelegate OnComplete, FAIAgentProviderResult&) override
		{
			FAIAgentProviderResult Copy = Result;
			Copy.RequestId = RequestId;
			OnComplete.ExecuteIfBound(Copy);
			return true;
		}
		virtual void CancelAll() override {}
	private:
		FAIAgentProviderResult Result;
	};

	const TCHAR* const HandWrittenPlanResponse = TEXT(R"JSON({"id":"chatcmpl-replay-test","object":"chat.completion","choices":[{"index":0,"message":{"role":"assistant","content":null,"tool_calls":[{"id":"call_replay_test","type":"function","function":{"name":"submit_plan","arguments":"{\"reply\":\"On my way.\",\"steps\":[{\"action\":\"MoveToTarget\",\"targetId\":\"Player\"},{\"action\":\"HoldPosition\",\"durationSeconds\":10}]}"}}]},"finish_reason":"tool_calls"}],"usage":{"prompt_tokens":512,"completion_tokens":48,"total_tokens":560}})JSON");
}

// 시나리오 ID: 정규화·결정성·고정 값(파이썬 hashlib.sha1로 미리 계산)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentReplayScenarioIdTest, "AgentWingman.Replay.ScenarioId",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentReplayScenarioIdTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::Recording;

	TestEqual(TEXT("normalize trims and collapses"), NormalizeCommand(TEXT("  Follow \t  ME\n")), FString(TEXT("follow me")));
	TestEqual(TEXT("same id after normalize"), MakeScenarioId(TEXT("  Follow   ME ")), MakeScenarioId(TEXT("follow me")));
	TestNotEqual(TEXT("different text, different id"), MakeScenarioId(TEXT("follow me")), MakeScenarioId(TEXT("hold here")));

	// sha1("follow me")[:12], sha1("나를 따라와" UTF-8)[:12]
	TestEqual(TEXT("fixed id (ascii)"), MakeScenarioId(TEXT("follow me")), FString(TEXT("cmd_48a771838039")));
	TestEqual(TEXT("fixed id (korean utf-8)"), MakeScenarioId(TEXT("\uB098\uB97C \uB530\uB77C\uC640")), FString(TEXT("cmd_800979eedadf")));

	// 잡담은 지시와 도구가 달라 같은 문장이라도 다른 녹화를 쓴다.
	TestEqual(TEXT("chat id"), MakeScenarioId(TEXT("follow me"), true), FString(TEXT("chat_48a771838039")));
	// 앞에 나눈 말이 다르면 다른 녹화다. 명령은 앞의 말을 보지 않는다.
	const TArray<FAIAgentChatTurn> History = { { TEXT("Where are you from?"), TEXT("The coast.") } };
	const TArray<FAIAgentChatTurn> Other = { { TEXT("Where are you from?"), TEXT("The hills.") } };
	TestEqual(TEXT("same history, same id"), MakeScenarioId(TEXT("why?"), true, History), MakeScenarioId(TEXT(" WHY? "), true, History));
	TestNotEqual(TEXT("history changes the id"), MakeScenarioId(TEXT("why?"), true, History), MakeScenarioId(TEXT("why?"), true));
	TestNotEqual(TEXT("another history, another id"), MakeScenarioId(TEXT("why?"), true, History), MakeScenarioId(TEXT("why?"), true, Other));
	TestEqual(TEXT("commands ignore history"), MakeScenarioId(TEXT("why?"), false, History), MakeScenarioId(TEXT("why?")));
	TestEqual(TEXT("chat has no tool"), GetSchemaHash(true), FString(TEXT("none")));
	TestNotEqual(TEXT("chat prompt hash"), GetPromptHash(true), GetPromptHash());
	TestEqual(TEXT("schema hash length"), GetSchemaHash().Len(), 12);
	return true;
}

// 녹화 왕복: 결과 -> 녹화 JSON -> 다시 읽기 -> 같은 계획, 헤더·키 없음. 측정 로그 한 줄 모양도 본다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentReplayRoundTripTest, "AgentWingman.Replay.RoundTrip",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentReplayRoundTripTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::Recording;

	// 녹화 당시 결과를 HTTP 공급자와 같은 규칙으로 만든다.
	FRecording Source;
	Source.ScenarioId = MakeScenarioId(TEXT("follow me"));
	Source.WireFormat = TEXT("ChatCompletions");
	Source.HttpStatus = 200;
	Source.ResponseBody = AgentWingman::ReplayTests::HandWrittenPlanResponse;

	FAIAgentProviderResult Original;
	FString Error;
	if (!TestTrue(TEXT("build original"), BuildResultFromRecording(Source, 1, Original, Error)))
	{
		AddError(Error);
		return false;
	}
	TestTrue(TEXT("original is plan"), Original.IsSuccess() && Original.ParseResult.IsPlan());
	Original.Model = TEXT("test-model");
	Original.ReasoningEffort = TEXT("none");
	Original.RequestBody = TEXT("{\"model\":\"test-model\"}");
	Original.ElapsedSeconds = 4.2f;

	const FRecording Recording = MakeRecording(TEXT("Follow me"), TEXT("Local"), TEXT("ChatCompletions"), Original);
	TestEqual(TEXT("expect kind"), Recording.ExpectKind, FString(TEXT("Plan")));
	TestEqual(TEXT("expect steps"), Recording.ExpectSteps, 2);

	const FString Json = ToJsonString(Recording);
	TestFalse(TEXT("no secret markers"), ContainsSecretMarkers(Json));
	TestTrue(TEXT("marker check works"), ContainsSecretMarkers(TEXT("{\"headers\":{\"Authorization\":\"Bearer x\"}}")));

	FRecording Loaded;
	if (!TestTrue(TEXT("parse recording json"), FromJsonString(Json, Loaded, Error)))
	{
		AddError(Error);
		return false;
	}
	TestEqual(TEXT("scenario id kept"), Loaded.ScenarioId, Source.ScenarioId);
	TestEqual(TEXT("model kept"), Loaded.Model, FString(TEXT("test-model")));
	TestEqual(TEXT("response body kept verbatim"), Loaded.ResponseBody, Source.ResponseBody);

	FAIAgentProviderResult Replayed;
	TestTrue(TEXT("build replayed"), BuildResultFromRecording(Loaded, 2, Replayed, Error));
	FString Diff;
	const bool bMatches = MatchesExpectation(Loaded, Replayed, Diff);
	TestTrue(FString::Printf(TEXT("replayed matches expectation %s"), *Diff), bMatches);
	TestEqual(TEXT("replayed reply"), Replayed.ParseResult.Plan.Reply, FString(TEXT("On my way.")));

	// 4xx는 HttpStatus로 재생된다.
	FRecording ErrorRecording = Source;
	ErrorRecording.HttpStatus = 404;
	ErrorRecording.ResponseBody = TEXT("{\"error\":\"model not found\"}");
	FAIAgentProviderResult ErrorResult;
	TestTrue(TEXT("build 404"), BuildResultFromRecording(ErrorRecording, 3, ErrorResult, Error));
	TestEqual(TEXT("404 kind"), DescribeResultKind(ErrorResult), FString(TEXT("HttpStatus")));

	// 측정 로그 한 줄: 줄바꿈 없음, usage 토큰을 읽음.
	AgentWingman::Metrics::FEntry Entry;
	Entry.RequestId = 2;
	Entry.Provider = TEXT("Mock");
	Entry.CommandText = TEXT("line1\nline2");
	const FString Line = AgentWingman::Metrics::MakeLine(Entry, Original);
	TestFalse(TEXT("metrics line has no newline"), Line.Contains(TEXT("\n")));

	TSharedPtr<FJsonObject> LineObject;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Line);
	if (TestTrue(TEXT("metrics line is json"), FJsonSerializer::Deserialize(Reader, LineObject) && LineObject.IsValid()))
	{
		TestEqual(TEXT("metrics result"), LineObject->GetStringField(TEXT("result")), FString(TEXT("Plan")));
		TestEqual(TEXT("metrics steps"), LineObject->GetIntegerField(TEXT("steps")), 2);
		TestEqual(TEXT("metrics promptTokens"), LineObject->GetIntegerField(TEXT("promptTokens")), 512);
		TestEqual(TEXT("metrics completionTokens"), LineObject->GetIntegerField(TEXT("completionTokens")), 48);
		TestEqual(TEXT("metrics cachedTokens missing"), LineObject->GetIntegerField(TEXT("cachedTokens")), -1);
	}
	return true;
}

// 고정 자료: 플러그인 Tests/Recordings의 녹화(실제 모델 응답, 하위 폴더는 공급자별 묶음)를 다시 해석해 녹화 당시 결과와 같은지 본다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentReplayFixturesTest, "AgentWingman.Replay.Fixtures",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentReplayFixturesTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::Recording;

	const FString Dir = GetPluginRecordingDir();
	if (!TestFalse(TEXT("plugin found"), Dir.IsEmpty()))
	{
		return false;
	}

	TArray<FString> Files;
	IFileManager::Get().FindFilesRecursive(Files, *Dir, TEXT("*.json"), true, false);
	Files.Sort();
	if (!TestTrue(FString::Printf(TEXT("fixtures exist in %s"), *Dir), Files.Num() > 0))
	{
		return false;
	}

	for (const FString& Path : Files)
	{
		FString File = Path;
		FPaths::MakePathRelativeTo(File, *(Dir / TEXT("")));
		FString Json;
		if (!TestTrue(FString::Printf(TEXT("%s read"), *File), FFileHelper::LoadFileToString(Json, *Path)))
		{
			continue;
		}
		TestFalse(FString::Printf(TEXT("%s has no secret markers"), *File), ContainsSecretMarkers(Json));

		FRecording Recording;
		FString Error;
		if (!TestTrue(FString::Printf(TEXT("%s parse (%s)"), *File, *Error), FromJsonString(Json, Recording, Error)))
		{
			continue;
		}
		TestEqual(FString::Printf(TEXT("%s file name is scenario id"), *File), FPaths::GetBaseFilename(File), Recording.ScenarioId);
		TestEqual(FString::Printf(TEXT("%s id follows rule"), *File), MakeScenarioId(Recording.CommandText), Recording.ScenarioId);
		const FString SetName = FPaths::GetPath(File);
		if (!SetName.IsEmpty())
		{
			// 묶음은 재생할 수 있는 이름이어야 하고, 화면에 나오는 출처(profile)와 같아야 한다.
			TestTrue(FString::Printf(TEXT("%s set name is valid"), *File), IsValidReplaySet(SetName));
			TestEqual(FString::Printf(TEXT("%s profile is the set"), *File), Recording.Profile, SetName);
		}

		FAIAgentProviderResult Result;
		if (!TestTrue(FString::Printf(TEXT("%s build result (%s)"), *File, *Error), BuildResultFromRecording(Recording, 1, Result, Error)))
		{
			continue;
		}
		FString Diff;
		const bool bMatches = MatchesExpectation(Recording, Result, Diff);
		TestTrue(FString::Printf(TEXT("%s matches recorded result (%s)"), *File, *Diff), bMatches);
		AddInfo(FString::Printf(TEXT("%s: %s kind=%s steps=%d model=%s"), *File, *Recording.CommandText, *Recording.ExpectKind, Recording.ExpectSteps, *Recording.Model));
	}
	return true;
}

// 재생 공급자: 녹화 없는 명령은 즉시 NoRecording, 있는 명령은 시작 후 CancelAll로 완료 없이 정리된다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentReplayNoRecordingTest, "AgentWingman.Replay.NoRecording",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentReplayNoRecordingTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::Recording;

	// 에디터에서 녹화 묶음을 골라 둔 채로 돌려도 기본 폴더 기준으로 확인한다.
	IConsoleVariable* Set = IConsoleManager::Get().FindConsoleVariable(TEXT("AgentWingman.Replay.Set"));
	if (!TestNotNull(TEXT("Set exists"), Set))
	{
		return false;
	}
	const FString OldSet = Set->GetString();
	Set->SetWithCurrentPriority(TEXT(""));
	ON_SCOPE_EXIT
	{
		Set->SetWithCurrentPriority(*OldSet);
	};

	const TSharedRef<FAIAgentReplayProvider> Provider = MakeShared<FAIAgentReplayProvider>();

	FAIAgentProviderRequest Request;
	Request.CommandText = TEXT("agentwingman replay test command that is never recorded 7f3c");

	bool bCompleted = false;
	FAIAgentProviderResult Failure;
	const bool bStarted = Provider->StartRequest(1, Request,
		FAIAgentProviderCompleteDelegate::CreateLambda([&bCompleted](const FAIAgentProviderResult&) { bCompleted = true; }), Failure);
	TestFalse(TEXT("not started"), bStarted);
	TestTrue(TEXT("reason NoRecording"), Failure.Failure == EAIAgentRequestFailure::NoRecording);
	TestEqual(TEXT("detail is scenario id"), Failure.FailureDetail, MakeScenarioId(Request.CommandText));

	// 고정 자료가 있으면 그중 하나로 시작 -> 취소. 완료 델리게이트는 불리지 않아야 한다.
	const FString Dir = GetPluginRecordingDir();
	TArray<FString> Files;
	if (!Dir.IsEmpty())
	{
		IFileManager::Get().FindFiles(Files, *Dir, TEXT("json"));
	}
	FString Json;
	FRecording Recording;
	FString Error;
	if (Files.Num() > 0 && FFileHelper::LoadFileToString(Json, *(Dir / Files[0])) && FromJsonString(Json, Recording, Error))
	{
		Request.CommandText = Recording.CommandText;
		// M2.2에서 시스템 지시가 바뀌어 M1 고정 자료는 PromptHash 경고를 낸다(고정 자료는 유지, M2 결정).
		// M3.8에서 행동을 더해 스키마도 바뀌었다.
		if (Recording.SchemaHash != GetSchemaHash())
		{
			AddExpectedMessagePlain(TEXT("SchemaHash mismatch"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
		}
		if (Recording.PromptHash != GetPromptHash())
		{
			AddExpectedMessagePlain(TEXT("PromptHash mismatch"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
		}
		// Saved에 같은 문장의 새 녹화가 있으면(측정 뒤) 고정 자료 대신 그것을 읽는다.
		IConsoleVariable* PluginOnly = IConsoleManager::Get().FindConsoleVariable(TEXT("AgentWingman.Replay.PluginOnly"));
		if (!TestNotNull(TEXT("PluginOnly exists"), PluginOnly))
		{
			return false;
		}
		const FString OldPluginOnly = PluginOnly->GetString();
		PluginOnly->SetWithCurrentPriority(TEXT("1"));
		const bool bFixtureStarted = Provider->StartRequest(2, Request,
			FAIAgentProviderCompleteDelegate::CreateLambda([&bCompleted](const FAIAgentProviderResult&) { bCompleted = true; }), Failure);
		PluginOnly->SetWithCurrentPriority(*OldPluginOnly);
		TestTrue(TEXT("started with fixture"), bFixtureStarted);
		TestEqual(TEXT("one pending"), Provider->GetPendingCount(), 1);
		Provider->CancelAll();
		TestEqual(TEXT("none pending after cancel"), Provider->GetPendingCount(), 0);
	}
	else
	{
		AddWarning(TEXT("No fixture: start/cancel part skipped"));
	}

	TestFalse(TEXT("completion not called"), bCompleted);
	return true;
}

// 녹화 묶음(M3.9): 고른 폴더에서만 찾고, 없거나 이름이 잘못되면 기본 폴더로 넘어가지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentReplaySetTest, "AgentWingman.Replay.Set",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentReplaySetTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::Recording;

	IConsoleVariable* Set = IConsoleManager::Get().FindConsoleVariable(TEXT("AgentWingman.Replay.Set"));
	IConsoleVariable* PluginOnly = IConsoleManager::Get().FindConsoleVariable(TEXT("AgentWingman.Replay.PluginOnly"));
	if (!TestNotNull(TEXT("Set exists"), Set) || !TestNotNull(TEXT("PluginOnly exists"), PluginOnly))
	{
		return false;
	}
	const FString OldSet = Set->GetString();
	const FString OldPluginOnly = PluginOnly->GetString();
	TestTrue(TEXT("default is empty"), Set->GetDefaultValue().IsEmpty());

	// 기본 폴더의 고정 자료에 있는 문장. 묶음에서 못 찾을 때 이것으로 넘어가면 안 된다.
	const FString BaseId = MakeScenarioId(TEXT("안녕?"));
	const FString SetName = TEXT("aw_test-set_1");
	const FString SetDir = GetSavedRecordingDir() / SetName;
	FString Path;
	FString Source;

	PluginOnly->SetWithCurrentPriority(TEXT("1"));
	Set->SetWithCurrentPriority(TEXT(""));
	TestTrue(TEXT("base fixture found without a set"), FindRecordingFile(BaseId, Path, Source));
	TestEqual(TEXT("source without a set"), Source, FString(TEXT("Plugin")));
	Set->SetWithCurrentPriority(*SetName);
	TestFalse(TEXT("missing set does not fall back"), FindRecordingFile(BaseId, Path, Source));

	FAIAgentProviderRequest Request;
	Request.CommandText = TEXT("안녕?");
	FAIAgentProviderResult Failure;
	TestFalse(TEXT("provider does not start"), MakeShared<FAIAgentReplayProvider>()->StartRequest(1, Request, FAIAgentProviderCompleteDelegate(), Failure));
	TestTrue(TEXT("reason NoRecording"), Failure.Failure == EAIAgentRequestFailure::NoRecording);
	TestEqual(TEXT("detail names the set"), Failure.FailureDetail, BaseId + TEXT(" Set=") + SetName);

	TestTrue(TEXT("write set recording"), FFileHelper::SaveStringToFile(TEXT("{}"), *(SetDir / BaseId + TEXT(".json"))));
	TestFalse(TEXT("PluginOnly also skips Saved sets"), FindRecordingFile(BaseId, Path, Source));
	PluginOnly->SetWithCurrentPriority(TEXT("0"));
	TestTrue(TEXT("set in Saved found"), FindRecordingFile(BaseId, Path, Source));
	TestEqual(TEXT("source names the set"), Source, TEXT("Saved/") + SetName);
	TestTrue(TEXT("path is in the set"), FPaths::IsSamePath(FPaths::GetPath(Path), SetDir));

	// 폴더 밖을 가리키는 이름. 마지막 것은 실제로 있는 파일에 닿는다.
	for (const TCHAR* Bad : { TEXT("../Recordings"), TEXT(".."), TEXT("a/b"), TEXT("a\\b"), TEXT("C:"), TEXT("a b"), TEXT("묶음"), TEXT("../Recordings/aw_test-set_1") })
	{
		Set->SetWithCurrentPriority(Bad);
		TestFalse(FString::Printf(TEXT("invalid set name '%s'"), Bad), FindRecordingFile(BaseId, Path, Source));
	}

	Set->SetWithCurrentPriority(*OldSet);
	PluginOnly->SetWithCurrentPriority(*OldPluginOnly);
	IFileManager::Get().DeleteDirectory(*SetDir, false, true);
	return true;
}

// 녹화 읽기 실패 경로와 저장 전 비밀값 차단.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentReplayReadFailuresTest, "AgentWingman.Replay.ReadFailures",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentReplayReadFailuresTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::Recording;

	FRecording Recording;
	FString Error;
	TestFalse(TEXT("not json"), FromJsonString(TEXT("not json"), Recording, Error));
	TestEqual(TEXT("NotJson"), Error, FString(TEXT("NotJson")));
	TestFalse(TEXT("bad version"), FromJsonString(TEXT("{\"format\":2,\"scenarioId\":\"x\",\"responseBody\":\"{}\",\"httpStatus\":200}"), Recording, Error));
	TestEqual(TEXT("BadFormatVersion"), Error, FString(TEXT("BadFormatVersion")));
	TestFalse(TEXT("missing field"), FromJsonString(TEXT("{\"format\":1,\"scenarioId\":\"x\"}"), Recording, Error));
	TestEqual(TEXT("MissingField"), Error, FString(TEXT("MissingField")));

	FRecording Source;
	Source.HttpStatus = 200;
	Source.ResponseBody = AgentWingman::ReplayTests::HandWrittenPlanResponse;
	FAIAgentProviderResult Result;

	Source.WireFormat = TEXT("Bogus");
	TestFalse(TEXT("unknown wire format"), BuildResultFromRecording(Source, 1, Result, Error));
	TestTrue(TEXT("UnknownWireFormat"), Error.StartsWith(TEXT("UnknownWireFormat:")));
	Source.WireFormat = TEXT("Responses");
	TestFalse(TEXT("responses not implemented"), BuildResultFromRecording(Source, 1, Result, Error));
	TestTrue(TEXT("FormatNotImplemented"), Error.StartsWith(TEXT("FormatNotImplemented:")));

	// 비밀값 흔적이 있으면 SaveRecording이 파일을 쓰지 않는다.
	FRecording Secret;
	Secret.ScenarioId = TEXT("cmd_test_secret_never_saved");
	Secret.RequestBody = TEXT("{\"headers\":{\"Authorization\":\"Bearer test\"}}");
	FString Path;
	TestFalse(TEXT("secret not saved"), SaveRecording(Secret, Path, Error));
	TestEqual(TEXT("SecretMarker"), Error, FString(TEXT("SecretMarker")));
	TestFalse(TEXT("no file written"), IFileManager::Get().FileExists(*Path));
	return true;
}

// 기록기: 본문이 없거나 비밀값 흔적이 있으면 녹화하지 않고, 결과는 그대로 넘긴다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentReplayRecorderSkipTest, "AgentWingman.Replay.RecorderSkip",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentReplayRecorderSkipTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::Recording;

	struct FCase { const TCHAR* Name; const TCHAR* Command; int32 Status; FString Body; EAIAgentRequestFailure Failure; };
	const FCase Cases[] = {
		{ TEXT("no body"), TEXT("agentwingman recorder test no body 51ad"), 0, FString(), EAIAgentRequestFailure::ConnectionError },
		{ TEXT("secret marker"), TEXT("agentwingman recorder test secret 9c2e"), 200, FString(TEXT("{\"note\":\"Bearer test\"}")), EAIAgentRequestFailure::ParseFailed },
	};

	for (const FCase& Case : Cases)
	{
		FAIAgentProviderResult Inner;
		Inner.Failure = Case.Failure;
		Inner.HttpStatus = Case.Status;
		Inner.ResponseBody = Case.Body;

		const TSharedRef<FAIAgentRecordingProvider> Recorder = MakeShared<FAIAgentRecordingProvider>(
			MakeShared<AgentWingman::ReplayTests::FImmediateProvider>(Inner), TEXT("Test"), TEXT("ChatCompletions"));

		FAIAgentProviderRequest Request;
		Request.CommandText = Case.Command;
		bool bForwarded = false;
		EAIAgentRequestFailure Forwarded = EAIAgentRequestFailure::None;
		FAIAgentProviderResult Failure;
		Recorder->StartRequest(7, Request, FAIAgentProviderCompleteDelegate::CreateLambda(
			[&bForwarded, &Forwarded](const FAIAgentProviderResult& Result) { bForwarded = true; Forwarded = Result.Failure; }), Failure);

		TestTrue(FString::Printf(TEXT("%s: result forwarded"), Case.Name), bForwarded);
		TestTrue(FString::Printf(TEXT("%s: same failure"), Case.Name), Forwarded == Case.Failure);
		const FString Path = GetSavedRecordingDir() / (MakeScenarioId(Case.Command) + TEXT(".json"));
		TestFalse(FString::Printf(TEXT("%s: no recording file"), Case.Name), IFileManager::Get().FileExists(*Path));
	}
	return true;
}

// 재생 완료 경로: 고정 자료 하나를 시작하고 티커가 돌아 OnComplete가 녹화 당시 결과로 불리는지 본다(최대 5초).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentReplayCompleteTest, "AgentWingman.Replay.Complete",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentReplayCompleteTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::Recording;

	// 에디터에서 녹화 묶음을 골라 둔 채로 돌려도 기본 폴더 기준으로 확인한다.
	IConsoleVariable* Set = IConsoleManager::Get().FindConsoleVariable(TEXT("AgentWingman.Replay.Set"));
	if (!TestNotNull(TEXT("Set exists"), Set))
	{
		return false;
	}
	const FString OldSet = Set->GetString();
	Set->SetWithCurrentPriority(TEXT(""));
	ON_SCOPE_EXIT
	{
		Set->SetWithCurrentPriority(*OldSet);
	};

	const FString Dir = GetPluginRecordingDir();
	TArray<FString> Files;
	if (!Dir.IsEmpty())
	{
		IFileManager::Get().FindFiles(Files, *Dir, TEXT("json"));
	}
	Files.Sort();
	FString Json;
	TSharedRef<FRecording> Recording = MakeShared<FRecording>();
	FString Error;
	if (!TestTrue(TEXT("fixture loaded"), Files.Num() > 0 && FFileHelper::LoadFileToString(Json, *(Dir / Files[0])) && FromJsonString(Json, *Recording, Error)))
	{
		return false;
	}

	struct FState
	{
		bool bDone = false;
		FAIAgentProviderResult Result;
		double StartSeconds = 0.0;
	};
	const TSharedRef<FState> State = MakeShared<FState>();
	State->StartSeconds = FPlatformTime::Seconds();

	const TSharedRef<FAIAgentReplayProvider> Provider = MakeShared<FAIAgentReplayProvider>();
	FAIAgentProviderRequest Request;
	Request.CommandText = Recording->CommandText;
	if (Recording->SchemaHash != GetSchemaHash())
	{
		AddExpectedMessagePlain(TEXT("SchemaHash mismatch"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
	}
	if (Recording->PromptHash != GetPromptHash())
	{
		AddExpectedMessagePlain(TEXT("PromptHash mismatch"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
	}
	// 같은 문장을 다시 녹화한 Saved 파일이 비교 대상(고정 자료)을 가리지 않게 한다. 파일은 시작할 때 읽으므로 바로 되돌린다.
	IConsoleVariable* PluginOnly = IConsoleManager::Get().FindConsoleVariable(TEXT("AgentWingman.Replay.PluginOnly"));
	if (!TestNotNull(TEXT("PluginOnly exists"), PluginOnly))
	{
		return false;
	}
	const FString OldPluginOnly = PluginOnly->GetString();
	PluginOnly->SetWithCurrentPriority(TEXT("1"));
	FAIAgentProviderResult Failure;
	const bool bStarted = Provider->StartRequest(1, Request, FAIAgentProviderCompleteDelegate::CreateLambda(
		[State](const FAIAgentProviderResult& Result) { State->bDone = true; State->Result = Result; }), Failure);
	PluginOnly->SetWithCurrentPriority(*OldPluginOnly);
	if (!TestTrue(TEXT("started"), bStarted))
	{
		return false;
	}
	TestFalse(TEXT("not completed synchronously"), State->bDone);

	// 공급자를 람다가 잡아 끝날 때까지 살려 둔다.
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Provider, Recording]()
	{
		if (!State->bDone)
		{
			if (FPlatformTime::Seconds() - State->StartSeconds < 5.0)
			{
				return false;
			}
			AddError(TEXT("replay did not complete within 5 seconds"));
			Provider->CancelAll();
			return true;
		}
		FString Diff;
		const bool bMatches = MatchesExpectation(*Recording, State->Result, Diff);
		TestTrue(FString::Printf(TEXT("completed result matches recording (%s)"), *Diff), bMatches);
		TestEqual(TEXT("no pending after completion"), Provider->GetPendingCount(), 0);
		return true;
	}));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS

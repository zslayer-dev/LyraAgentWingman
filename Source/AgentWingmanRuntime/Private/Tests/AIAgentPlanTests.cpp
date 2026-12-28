// M1.1 자동화 테스트: AgentWingman.Plan.*
// 입력 JSON은 전부 손으로 쓴 예시다(실호출 아님). OpenAI Chat Completions 문서의 tool_calls 응답 모양을 따랐다.
// 실제 공급자 응답 기반 테스트는 녹화 재생(M1.3)에서 추가한다.

#include "AIAgentPlanParser.h"
#include "AIAgentPlanSchema.h"
#include "AIAgentPlanTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "JsonObjectConverter.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace AgentWingman::PlanTests
{
	/** Chat Completions 응답 하나를 만든다(실호출 아님). arguments는 문자열 값으로 넣어 "JSON 문자열 안의 JSON"을 재현한다. */
	FString MakeToolCallResponse(const FString& ToolName, const FString& ArgumentsJson, int32 ToolCallCount = 1)
	{
		TArray<TSharedPtr<FJsonValue>> ToolCalls;
		for (int32 Index = 0; Index < ToolCallCount; ++Index)
		{
			const TSharedRef<FJsonObject> Function = MakeShared<FJsonObject>();
			Function->SetStringField(TEXT("name"), ToolName);
			Function->SetStringField(TEXT("arguments"), ArgumentsJson);

			const TSharedRef<FJsonObject> ToolCall = MakeShared<FJsonObject>();
			ToolCall->SetStringField(TEXT("id"), FString::Printf(TEXT("call_test_%d"), Index));
			ToolCall->SetStringField(TEXT("type"), TEXT("function"));
			ToolCall->SetObjectField(TEXT("function"), Function);
			ToolCalls.Add(MakeShared<FJsonValueObject>(ToolCall));
		}

		const TSharedRef<FJsonObject> Message = MakeShared<FJsonObject>();
		Message->SetStringField(TEXT("role"), TEXT("assistant"));
		Message->SetField(TEXT("content"), MakeShared<FJsonValueNull>());
		Message->SetArrayField(TEXT("tool_calls"), ToolCalls);

		const TSharedRef<FJsonObject> Choice = MakeShared<FJsonObject>();
		Choice->SetNumberField(TEXT("index"), 0);
		Choice->SetObjectField(TEXT("message"), Message);
		Choice->SetStringField(TEXT("finish_reason"), TEXT("tool_calls"));

		const TSharedRef<FJsonObject> Response = MakeShared<FJsonObject>();
		Response->SetStringField(TEXT("id"), TEXT("chatcmpl-test"));
		Response->SetStringField(TEXT("object"), TEXT("chat.completion"));
		TArray<TSharedPtr<FJsonValue>> Choices;
		Choices.Add(MakeShared<FJsonValueObject>(Choice));
		Response->SetArrayField(TEXT("choices"), Choices);

		return AgentWingman::PlanSchema::JsonObjectToCondensedString(Response);
	}

	/** 스키마 안의 모든 객체를 돌며 금지 키와 description 접두어를 검사한다. */
	void CheckSchemaRecursive(FAutomationTestBase& Test, const TSharedPtr<FJsonObject>& Schema, const FString& Path)
	{
		if (!Schema.IsValid())
		{
			return;
		}

		const TCHAR* const ForbiddenKeys[] = { TEXT("$schema"), TEXT("$ref"), TEXT("$defs"), TEXT("anyOf"), TEXT("oneOf"), TEXT("allOf"), TEXT("title"), TEXT("default") };
		for (const TCHAR* Forbidden : ForbiddenKeys)
		{
			Test.TestFalse(FString::Printf(TEXT("%s has no %s"), *Path, Forbidden), Schema->HasField(Forbidden));
		}

		FString Description;
		if (Schema->TryGetStringField(TEXT("description"), Description))
		{
			Test.TestTrue(FString::Printf(TEXT("%s description starts with [AW]"), *Path),
				Description.StartsWith(AgentWingman::PlanSchema::DescriptionPrefix, ESearchCase::CaseSensitive));
		}

		const TSharedPtr<FJsonObject>* Properties = nullptr;
		if (Schema->TryGetObjectField(TEXT("properties"), Properties) && Properties && Properties->IsValid())
		{
			for (const auto& Pair : (*Properties)->Values)
			{
				const FString Key(Pair.Key);
				Test.TestTrue(FString::Printf(TEXT("%s.%s has description"), *Path, *Key),
					Pair.Value.IsValid() && Pair.Value->Type == EJson::Object && Pair.Value->AsObject()->HasField(TEXT("description")));
				if (Pair.Value.IsValid() && Pair.Value->Type == EJson::Object)
				{
					CheckSchemaRecursive(Test, Pair.Value->AsObject(), Path + TEXT(".") + Key);
				}
			}
		}

		const TSharedPtr<FJsonObject>* Items = nullptr;
		if (Schema->TryGetObjectField(TEXT("items"), Items) && Items)
		{
			CheckSchemaRecursive(Test, *Items, Path + TEXT("[]"));
		}
	}

	TArray<FString> ReadStringArray(const TSharedPtr<FJsonObject>& Object, const TCHAR* Key)
	{
		TArray<FString> Out;
		if (Object.IsValid())
		{
			Object->TryGetStringArrayField(Key, Out);
		}
		return Out;
	}

	/** 문자열 배열이 순서까지 같은지 본다. 다르면 둘 다 출력한다. */
	void TestStringArray(FAutomationTestBase& Test, const TCHAR* What, const TArray<FString>& Actual, const TArray<FString>& Expected)
	{
		Test.TestTrue(FString::Printf(TEXT("%s: [%s] == [%s]"), What, *FString::Join(Actual, TEXT(",")), *FString::Join(Expected, TEXT(","))),
			Actual == Expected);
	}
}

// T1: 정상 계획 -> 단계 수·필드 값 일치
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAgentWingmanPlanParseValidTest, "AgentWingman.Plan.ParseValid",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAgentWingmanPlanParseValidTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman;

	// 실호출 아님: 손으로 쓴 Chat Completions 응답. arguments는 문서 예시처럼 이스케이프된 JSON 문자열.
	const FString HandWrittenResponse = TEXT(R"JSON({
  "id": "chatcmpl-handwritten-001",
  "object": "chat.completion",
  "choices": [
    {
      "index": 0,
      "message": {
        "role": "assistant",
        "content": null,
        "tool_calls": [
          {
            "id": "call_handwritten_001",
            "type": "function",
            "function": {
              "name": "submit_plan",
              "arguments": "{\"reply\":\"Grenade out, then I'll hold B.\",\"steps\":[{\"action\":\"CastAbility\",\"abilityId\":\"Grenade\",\"targetId\":\"Enemy_2\"},{\"action\":\"MoveToTarget\",\"targetId\":\"ControlPoint_B\"},{\"action\":\"HoldPosition\",\"durationSeconds\":20}]}"
            }
          }
        ]
      },
      "finish_reason": "tool_calls"
    }
  ]
})JSON");

	const FAIAgentParseResult Result = PlanParser::ParseChatCompletionResponse(HandWrittenResponse);
	if (!TestTrue(TEXT("Outcome is Plan"), Result.IsPlan()))
	{
		AddError(FString::Printf(TEXT("FailReason=%s"), *Result.FailReason));
		return false;
	}

	const FAIAgentPlan& Plan = Result.Plan;
	TestEqual(TEXT("Reply"), Plan.Reply, FString(TEXT("Grenade out, then I'll hold B.")));
	if (!TestEqual(TEXT("Step count"), Plan.Steps.Num(), 3))
	{
		return false;
	}
	TestEqual(TEXT("Step0.Action"), Plan.Steps[0].Action, FString(TEXT("CastAbility")));
	TestEqual(TEXT("Step0.AbilityId"), Plan.Steps[0].AbilityId, FString(TEXT("Grenade")));
	TestEqual(TEXT("Step0.TargetId"), Plan.Steps[0].TargetId, FString(TEXT("Enemy_2")));
	TestEqual(TEXT("Step1.Action"), Plan.Steps[1].Action, FString(TEXT("MoveToTarget")));
	TestEqual(TEXT("Step1.TargetId"), Plan.Steps[1].TargetId, FString(TEXT("ControlPoint_B")));
	TestEqual(TEXT("Step1.DurationSeconds"), Plan.Steps[1].DurationSeconds, 0.f);
	TestEqual(TEXT("Step2.Action"), Plan.Steps[2].Action, FString(TEXT("HoldPosition")));
	TestEqual(TEXT("Step2.DurationSeconds"), Plan.Steps[2].DurationSeconds, 20.f);
	TestTrue(TEXT("RawAssistantMessage kept"), Result.RawAssistantMessage.Contains(TEXT("call_handwritten_001")));

	// 선택 필드가 null이어도 통과(변환기는 null을 건너뜀).
	const FAIAgentParseResult NullOptional = PlanParser::ParseChatCompletionResponse(PlanTests::MakeToolCallResponse(
		PlanSchema::ToolName, TEXT(R"({"steps":[{"action":"MoveToTarget","targetId":"Ally_1","abilityId":null}]})")));
	TestTrue(TEXT("Null optional field -> Plan"), NullOptional.IsPlan());

	return true;
}

// T2: 텍스트만 온 응답 -> TextOnly 분기, 실패 아님
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAgentWingmanPlanTextOnlyTest, "AgentWingman.Plan.TextOnly",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAgentWingmanPlanTextOnlyTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman;

	// 실호출 아님: 도구를 부르지 않고 텍스트로만 답한 응답.
	const FString NoToolCalls = TEXT(R"JSON({"id":"chatcmpl-handwritten-002","object":"chat.completion","choices":[{"index":0,"message":{"role":"assistant","content":"Which control point do you mean?"},"finish_reason":"stop"}]})JSON");
	const FAIAgentParseResult Result = PlanParser::ParseChatCompletionResponse(NoToolCalls);
	TestTrue(TEXT("Outcome is TextOnly"), Result.IsTextOnly());
	TestFalse(TEXT("Not failed"), Result.IsFailed());
	TestEqual(TEXT("Text"), Result.Text, FString(TEXT("Which control point do you mean?")));

	// 실호출 아님: tool_calls가 빈 배열이고 content만 있는 응답도 텍스트만으로 본다.
	const FString EmptyToolCalls = TEXT(R"JSON({"choices":[{"index":0,"message":{"role":"assistant","content":"I can't do that.","tool_calls":[]},"finish_reason":"stop"}]})JSON");
	const FAIAgentParseResult EmptyResult = PlanParser::ParseChatCompletionResponse(EmptyToolCalls);
	TestTrue(TEXT("Empty tool_calls -> TextOnly"), EmptyResult.IsTextOnly());

	return true;
}

// T3: 잘못된 입력 -> 각각 실패 이유 문자열
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAgentWingmanPlanInvalidTest, "AgentWingman.Plan.Invalid",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAgentWingmanPlanInvalidTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman;

	struct FInvalidCase
	{
		const TCHAR* Name;
		FString Response;
		const TCHAR* ExpectedReason;
	};

	const FString Tool = PlanSchema::ToolName;

	// 실호출 아님: 전부 손으로 쓴 잘못된 응답.
	const FInvalidCase Cases[] =
	{
		{ TEXT("Arguments not JSON"), PlanTests::MakeToolCallResponse(Tool, TEXT("{steps: [oops")), TEXT("ArgumentsNotJson") },
		{ TEXT("Unknown action"), PlanTests::MakeToolCallResponse(Tool, TEXT(R"({"steps":[{"action":"Fly","targetId":"Ally_1"}]})")), TEXT("UnknownAction:Fly") },
		{ TEXT("Missing action"), PlanTests::MakeToolCallResponse(Tool, TEXT(R"({"steps":[{"targetId":"Ally_1"}]})")), TEXT("MissingField:steps[0].action") },
		{ TEXT("Missing targetId for MoveToTarget"), PlanTests::MakeToolCallResponse(Tool, TEXT(R"({"steps":[{"action":"HoldPosition"},{"action":"MoveToTarget"}]})")), TEXT("MissingField:steps[1].targetId") },
		{ TEXT("Missing abilityId for CastAbility"), PlanTests::MakeToolCallResponse(Tool, TEXT(R"({"steps":[{"action":"CastAbility","targetId":"Enemy_1"}]})")), TEXT("MissingField:steps[0].abilityId") },
		{ TEXT("Too many steps"), PlanTests::MakeToolCallResponse(Tool, TEXT(R"({"steps":[{"action":"HoldPosition"},{"action":"HoldPosition"},{"action":"HoldPosition"},{"action":"HoldPosition"},{"action":"HoldPosition"},{"action":"HoldPosition"}]})")), TEXT("TooManySteps:6") },
		{ TEXT("Unknown step key"), PlanTests::MakeToolCallResponse(Tool, TEXT(R"({"steps":[{"action":"MoveToTarget","targetId":"Ally_1","speed":3}]})")), TEXT("UnknownKey:steps[0].speed") },
		{ TEXT("Unknown plan key"), PlanTests::MakeToolCallResponse(Tool, TEXT(R"({"steps":[],"reply":"no","mood":"happy"})")), TEXT("UnknownKey:mood") },
		{ TEXT("Wrong case key"), PlanTests::MakeToolCallResponse(Tool, TEXT(R"({"steps":[{"action":"MoveToTarget","targetID":"Ally_1"}]})")), TEXT("UnknownKey:steps[0].targetID") },
		{ TEXT("Wrong type"), PlanTests::MakeToolCallResponse(Tool, TEXT(R"({"steps":[{"action":"HoldPosition","durationSeconds":"20"}]})")), TEXT("WrongType:steps[0].durationSeconds") },
		{ TEXT("Duration on MoveToTarget"), PlanTests::MakeToolCallResponse(Tool, TEXT(R"({"steps":[{"action":"MoveToTarget","targetId":"Ally_1","durationSeconds":5}]})")), TEXT("FieldNotAllowed:steps[0].durationSeconds") },
		{ TEXT("Missing targetId for FollowTarget"), PlanTests::MakeToolCallResponse(Tool, TEXT(R"({"steps":[{"action":"FollowTarget"}]})")), TEXT("MissingField:steps[0].targetId") },
		{ TEXT("Duration on FollowTarget"), PlanTests::MakeToolCallResponse(Tool, TEXT(R"({"steps":[{"action":"HoldPosition","durationSeconds":5},{"action":"FollowTarget","targetId":"P1","durationSeconds":5}]})")), TEXT("FieldNotAllowed:steps[1].durationSeconds") },
		{ TEXT("Duration out of range"), PlanTests::MakeToolCallResponse(Tool, TEXT(R"({"steps":[{"action":"HoldPosition","durationSeconds":600}]})")), TEXT("DurationOutOfRange:steps[0].durationSeconds") },
		{ TEXT("Empty plan without reply"), PlanTests::MakeToolCallResponse(Tool, TEXT(R"({"steps":[]})")), TEXT("EmptyPlan") },
		{ TEXT("Unknown tool"), PlanTests::MakeToolCallResponse(TEXT("fire_weapon"), TEXT(R"({})")), TEXT("UnknownTool:fire_weapon") },
		{ TEXT("Multiple tool calls"), PlanTests::MakeToolCallResponse(Tool, TEXT(R"({"steps":[{"action":"HoldPosition"}]})"), 2), TEXT("MultipleToolCalls:2") },
		{ TEXT("Response not JSON"), TEXT("<html>502 Bad Gateway</html>"), TEXT("ResponseNotJson") },
		{ TEXT("No choices"), TEXT(R"({"choices":[]})"), TEXT("NoChoices") },
		{ TEXT("Empty response"), TEXT(R"({"choices":[{"index":0,"message":{"role":"assistant","content":""}}]})"), TEXT("EmptyResponse") },
		// 맨 끝에 둔다: 기대 로그는 Contains로 먼저 등록된 것부터 맞춰 보므로(AutomationTest.cpp IsExpectedMessage),
		// "MissingField:steps"가 앞에 있으면 뒤의 "MissingField:steps[0].action" 로그를 가로챈다.
		{ TEXT("Missing steps"), PlanTests::MakeToolCallResponse(Tool, TEXT(R"({"reply":"ok"})")), TEXT("MissingField:steps") },
	};

	for (const FInvalidCase& Case : Cases)
	{
		// 실패 로그 형식도 함께 확인한다: "Plan parse failed: Reason=<이유>"
		AddExpectedMessagePlain(FString::Printf(TEXT("Plan parse failed: Reason=%s"), Case.ExpectedReason),
			ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);

		const FAIAgentParseResult Result = PlanParser::ParseChatCompletionResponse(Case.Response);
		TestTrue(FString::Printf(TEXT("%s: Outcome is Failed"), Case.Name), Result.IsFailed());
		TestEqual(FString::Printf(TEXT("%s: FailReason"), Case.Name), *Result.FailReason, Case.ExpectedReason);
	}

	return true;
}

// 스키마: required가 코드 목록과 같음, 금지 키워드 없음, 코드 표 description([AW])만 있음, 구조체와 왕복 변환
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAgentWingmanPlanSchemaTest, "AgentWingman.Plan.Schema",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAgentWingmanPlanSchemaTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman;

	PlanSchema::FSchemaBuildResult BuildResult;
	const TSharedPtr<FJsonObject> Tool = PlanSchema::BuildSubmitPlanTool(&BuildResult);
	if (!TestTrue(TEXT("Tool built"), Tool.IsValid()))
	{
		return false;
	}

	TestEqual(TEXT("Key mismatches"), BuildResult.KeyMismatches.Num(), 0);
	for (const FString& Mismatch : BuildResult.KeyMismatches)
	{
		AddError(Mismatch);
	}

	FString ToolType;
	Tool->TryGetStringField(TEXT("type"), ToolType);
	TestEqual(TEXT("tools[].type"), ToolType, FString(TEXT("function")));

	const TSharedPtr<FJsonObject>* Function = nullptr;
	if (!TestTrue(TEXT("function object"), Tool->TryGetObjectField(TEXT("function"), Function) && Function && Function->IsValid()))
	{
		return false;
	}

	FString Name;
	(*Function)->TryGetStringField(TEXT("name"), Name);
	TestEqual(TEXT("function.name"), Name, FString(PlanSchema::ToolName));

	FString FunctionDescription;
	(*Function)->TryGetStringField(TEXT("description"), FunctionDescription);
	TestTrue(TEXT("function.description has [AW]"), FunctionDescription.StartsWith(PlanSchema::DescriptionPrefix, ESearchCase::CaseSensitive));

	const TSharedPtr<FJsonObject>* ParametersSchema = nullptr;
	if (!TestTrue(TEXT("parameters object"), (*Function)->TryGetObjectField(TEXT("parameters"), ParametersSchema) && ParametersSchema && ParametersSchema->IsValid()))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> PlanSchemaObject = *ParametersSchema;

	FString RootType;
	PlanSchemaObject->TryGetStringField(TEXT("type"), RootType);
	TestEqual(TEXT("parameters.type"), RootType, FString(TEXT("object")));

	// required: 코드 목록과 같음.
	PlanTests::TestStringArray(*this, TEXT("plan required"), PlanTests::ReadStringArray(PlanSchemaObject, TEXT("required")), { PlanSchema::Keys::Steps });

	const TSharedPtr<FJsonObject>* Properties = nullptr;
	const TSharedPtr<FJsonObject>* StepsSchema = nullptr;
	const TSharedPtr<FJsonObject>* StepItems = nullptr;
	if (!TestTrue(TEXT("steps.items object"),
		PlanSchemaObject->TryGetObjectField(TEXT("properties"), Properties) && Properties
		&& (*Properties)->TryGetObjectField(PlanSchema::Keys::Steps, StepsSchema) && StepsSchema
		&& (*StepsSchema)->TryGetObjectField(TEXT("items"), StepItems) && StepItems && StepItems->IsValid()))
	{
		return false;
	}
	PlanTests::TestStringArray(*this, TEXT("step required"), PlanTests::ReadStringArray(*StepItems, TEXT("required")), { PlanSchema::Keys::Action });

	// action enum: 행동 표와 같음.
	const TSharedPtr<FJsonObject>* StepProperties = nullptr;
	const TSharedPtr<FJsonObject>* ActionSchema = nullptr;
	if (TestTrue(TEXT("action schema"), (*StepItems)->TryGetObjectField(TEXT("properties"), StepProperties) && StepProperties
		&& (*StepProperties)->TryGetObjectField(PlanSchema::Keys::Action, ActionSchema) && ActionSchema))
	{
		TArray<FString> ExpectedActions;
		for (const PlanSchema::FActionSpec& Spec : PlanSchema::GetActionSpecs())
		{
			ExpectedActions.Add(Spec.Name);
		}
		PlanTests::TestStringArray(*this, TEXT("action enum"), PlanTests::ReadStringArray(*ActionSchema, TEXT("enum")), ExpectedActions);
	}

	// 금지 키워드 없음, 모든 속성에 [AW] description.
	PlanTests::CheckSchemaRecursive(*this, PlanSchemaObject, TEXT("parameters"));

	// 구조체 -> JSON(FJsonObjectConverter) -> 파서: 스키마 키와 변환기 키가 같은지 왕복으로 확인.
	FAIAgentPlan SourcePlan;
	SourcePlan.Reply = TEXT("Roger.");
	FAIAgentPlanStep& Step = SourcePlan.Steps.AddDefaulted_GetRef();
	Step.Action = TEXT("MoveToTarget");
	Step.TargetId = TEXT("Ally_1");
	const TSharedPtr<FJsonObject> PlanJson = FJsonObjectConverter::UStructToJsonObject(SourcePlan);
	if (TestTrue(TEXT("UStructToJsonObject"), PlanJson.IsValid()))
	{
		const FAIAgentParseResult RoundTrip = PlanParser::ParseSubmitPlanArgumentsObject(PlanJson.ToSharedRef());
		TestTrue(FString::Printf(TEXT("Round trip -> Plan (FailReason=%s)"), *RoundTrip.FailReason), RoundTrip.IsPlan());
	}

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS

// 실패 이유 코드(FAIAgentParseResult::FailReason). 경로는 JSON 키 기준(예: steps[1].targetId).
//  응답 단계: ResponseNotJson, NoChoices, NoMessage, EmptyResponse, ToolCallMalformed,
//             UnknownTool:<이름>, MultipleToolCalls:<개수>
//  인자 단계: ArgumentsNotJson, UnknownKey:<경로>, MissingField:<경로>, WrongType:<경로>, ConvertFailed
//  구조 검증: TooManySteps:<개수>, EmptyPlan, UnknownAction:<값>, FieldNotAllowed:<경로>,
//             StringTooLong:<경로>, DurationOutOfRange:<경로>

#include "AIAgentPlanParser.h"

#include "AIAgentPlanSchema.h"
#include "AgentWingmanLog.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "JsonObjectConverter.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace AgentWingman::PlanParser
{
	namespace
	{
		namespace Schema = AgentWingman::PlanSchema;

		FAIAgentParseResult PlanParserMakeFailed(const FString& Reason)
		{
			FAIAgentParseResult Result;
			Result.Outcome = EAIAgentParseOutcome::Failed;
			Result.FailReason = Reason;
			return Result;
		}

		TSharedPtr<FJsonObject> PlanParserParseObject(const FString& Json)
		{
			TSharedPtr<FJsonObject> Object;
			const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
			if (!FJsonSerializer::Deserialize(Reader, Object) || !Object.IsValid())
			{
				return nullptr;
			}
			return Object;
		}

		bool PlanParserIsKeyAllowed(const FString& Key, TConstArrayView<const TCHAR*> AllowedKeys)
		{
			// 대소문자를 구분한다. 스키마에 적힌 키 그대로만 받는다(변환기는 대소문자를 무시하고 받아들일 수 있음).
			return AllowedKeys.ContainsByPredicate([&Key](const TCHAR* Allowed) { return Key.Equals(Allowed, ESearchCase::CaseSensitive); });
		}

		/** 모르는 키가 있으면 그 경로를 돌려준다. */
		bool PlanParserFindUnknownKey(const FJsonObject& Object, TConstArrayView<const TCHAR*> AllowedKeys, const FString& PathPrefix, FString& OutPath)
		{
			for (const auto& Pair : Object.Values)
			{
				const FString Key(Pair.Key);
				if (!PlanParserIsKeyAllowed(Key, AllowedKeys))
				{
					OutPath = PathPrefix + Key;
					return true;
				}
			}
			return false;
		}

		/** 값이 있고 null이 아니면 Type이 기대와 같은지 본다. 없거나 null이면 OutPresent=false. */
		bool PlanParserCheckType(const FJsonObject& Object, const TCHAR* Key, EJson ExpectedType, bool& OutPresent)
		{
			const TSharedPtr<FJsonValue> Value = Object.TryGetField(Key);
			OutPresent = Value.IsValid() && Value->Type != EJson::Null;
			return !OutPresent || Value->Type == ExpectedType;
		}

		/** 인자 객체를 구조체로 바꾸기 전에 키·타입·스키마 required를 검사한다(bStrictMode=false라 변환기는 이것을 보지 않는다). */
		bool PlanParserPrecheckArguments(const FJsonObject& Arguments, FString& OutReason)
		{
			FString UnknownPath;
			if (PlanParserFindUnknownKey(Arguments, Schema::GetPlanKeys(), FString(), UnknownPath))
			{
				OutReason = TEXT("UnknownKey:") + UnknownPath;
				return false;
			}

			bool bPresent = false;
			if (!PlanParserCheckType(Arguments, Schema::Keys::Reply, EJson::String, bPresent))
			{
				OutReason = FString(TEXT("WrongType:")) + Schema::Keys::Reply;
				return false;
			}
			if (!PlanParserCheckType(Arguments, Schema::Keys::Steps, EJson::Array, bPresent))
			{
				OutReason = FString(TEXT("WrongType:")) + Schema::Keys::Steps;
				return false;
			}
			if (!bPresent)
			{
				OutReason = FString(TEXT("MissingField:")) + Schema::Keys::Steps;
				return false;
			}

			const TArray<TSharedPtr<FJsonValue>>& Steps = Arguments.GetArrayField(Schema::Keys::Steps);
			for (int32 Index = 0; Index < Steps.Num(); ++Index)
			{
				const FString StepPath = FString::Printf(TEXT("%s[%d]"), Schema::Keys::Steps, Index);
				const TSharedPtr<FJsonValue>& StepValue = Steps[Index];
				if (!StepValue.IsValid() || StepValue->Type != EJson::Object)
				{
					OutReason = TEXT("WrongType:") + StepPath;
					return false;
				}

				const FJsonObject& Step = *StepValue->AsObject();
				if (PlanParserFindUnknownKey(Step, Schema::GetStepKeys(), StepPath + TEXT("."), UnknownPath))
				{
					OutReason = TEXT("UnknownKey:") + UnknownPath;
					return false;
				}

				struct FStepField { const TCHAR* Key; EJson Type; };
				const FStepField Fields[] =
				{
					{ Schema::Keys::Action, EJson::String },
					{ Schema::Keys::TargetId, EJson::String },
					{ Schema::Keys::AbilityId, EJson::String },
					{ Schema::Keys::DurationSeconds, EJson::Number },
				};
				for (const FStepField& Field : Fields)
				{
					if (!PlanParserCheckType(Step, Field.Key, Field.Type, bPresent))
					{
						OutReason = FString::Printf(TEXT("WrongType:%s.%s"), *StepPath, Field.Key);
						return false;
					}
				}

				for (const TCHAR* RequiredKey : Schema::GetStepRequiredKeys())
				{
					const TSharedPtr<FJsonValue> Value = Step.TryGetField(RequiredKey);
					if (!Value.IsValid() || Value->Type == EJson::Null)
					{
						OutReason = FString::Printf(TEXT("MissingField:%s.%s"), *StepPath, RequiredKey);
						return false;
					}
				}
			}

			return true;
		}

		/** content가 문자열이면 그대로, 조각 배열이면 text를 이어 붙인다. */
		FString PlanParserReadContent(const FJsonObject& Message)
		{
			const TSharedPtr<FJsonValue> Content = Message.TryGetField(TEXT("content"));
			if (!Content.IsValid())
			{
				return FString();
			}
			if (Content->Type == EJson::String)
			{
				return Content->AsString();
			}
			if (Content->Type == EJson::Array)
			{
				FString Joined;
				for (const TSharedPtr<FJsonValue>& Part : Content->AsArray())
				{
					const TSharedPtr<FJsonObject>* PartObject = nullptr;
					FString Text;
					if (Part.IsValid() && Part->TryGetObject(PartObject) && PartObject && (*PartObject)->TryGetStringField(TEXT("text"), Text))
					{
						Joined += Text;
					}
				}
				return Joined;
			}
			return FString();
		}

		FString PlanParserSerialize(const TSharedRef<FJsonObject>& Object)
		{
			return Schema::JsonObjectToCondensedString(Object);
		}

		FAIAgentParseResult PlanParserParseResponseInternal(const FString& ResponseBody)
		{
			const TSharedPtr<FJsonObject> Response = PlanParserParseObject(ResponseBody);
			if (!Response.IsValid())
			{
				return PlanParserMakeFailed(TEXT("ResponseNotJson"));
			}

			const TArray<TSharedPtr<FJsonValue>>* Choices = nullptr;
			if (!Response->TryGetArrayField(TEXT("choices"), Choices) || !Choices || Choices->IsEmpty())
			{
				return PlanParserMakeFailed(TEXT("NoChoices"));
			}

			const TSharedPtr<FJsonObject>* Choice = nullptr;
			const TSharedPtr<FJsonObject>* Message = nullptr;
			if (!(*Choices)[0].IsValid() || !(*Choices)[0]->TryGetObject(Choice) || !Choice
				|| !(*Choice)->TryGetObjectField(TEXT("message"), Message) || !Message || !Message->IsValid())
			{
				return PlanParserMakeFailed(TEXT("NoMessage"));
			}

			const FString RawMessage = PlanParserSerialize(Message->ToSharedRef());

			const TArray<TSharedPtr<FJsonValue>>* ToolCalls = nullptr;
			const bool bHasToolCalls = (*Message)->TryGetArrayField(TEXT("tool_calls"), ToolCalls) && ToolCalls && !ToolCalls->IsEmpty();

			if (!bHasToolCalls)
			{
				// 도구를 부르지 않은 응답은 정식 분기로 둔다.
				const FString Content = PlanParserReadContent(**Message);
				if (Content.TrimStartAndEnd().IsEmpty())
				{
					FAIAgentParseResult Failed = PlanParserMakeFailed(TEXT("EmptyResponse"));
					Failed.RawAssistantMessage = RawMessage;
					return Failed;
				}
				FAIAgentParseResult TextOnly;
				TextOnly.Outcome = EAIAgentParseOutcome::TextOnly;
				TextOnly.Text = Content;
				TextOnly.RawAssistantMessage = RawMessage;
				return TextOnly;
			}

			// 계획은 submit_plan 하나로만 받는다. 여러 호출은 순서를 믿을 수 없어 실패로 본다.
			if (ToolCalls->Num() > 1)
			{
				FAIAgentParseResult Failed = PlanParserMakeFailed(FString::Printf(TEXT("MultipleToolCalls:%d"), ToolCalls->Num()));
				Failed.RawAssistantMessage = RawMessage;
				return Failed;
			}

			const TSharedPtr<FJsonObject>* ToolCall = nullptr;
			const TSharedPtr<FJsonObject>* Function = nullptr;
			FString FunctionName;
			if (!(*ToolCalls)[0].IsValid() || !(*ToolCalls)[0]->TryGetObject(ToolCall) || !ToolCall
				|| !(*ToolCall)->TryGetObjectField(TEXT("function"), Function) || !Function || !Function->IsValid()
				|| !(*Function)->TryGetStringField(TEXT("name"), FunctionName))
			{
				FAIAgentParseResult Failed = PlanParserMakeFailed(TEXT("ToolCallMalformed"));
				Failed.RawAssistantMessage = RawMessage;
				return Failed;
			}

			if (!FunctionName.Equals(Schema::ToolName, ESearchCase::CaseSensitive))
			{
				FAIAgentParseResult Failed = PlanParserMakeFailed(TEXT("UnknownTool:") + FunctionName);
				Failed.RawAssistantMessage = RawMessage;
				return Failed;
			}

			// arguments는 보통 "JSON 문자열 안의 JSON"이라 한 번 더 파싱한다. 객체로 주는 공급자도 받는다.
			const TSharedPtr<FJsonValue> Arguments = (*Function)->TryGetField(TEXT("arguments"));
			FAIAgentParseResult Result;
			if (Arguments.IsValid() && Arguments->Type == EJson::String)
			{
				Result = ParseSubmitPlanArguments(Arguments->AsString());
			}
			else if (Arguments.IsValid() && Arguments->Type == EJson::Object)
			{
				Result = ParseSubmitPlanArgumentsObject(Arguments->AsObject().ToSharedRef());
			}
			else
			{
				Result = PlanParserMakeFailed(TEXT("ArgumentsNotJson"));
			}
			Result.RawAssistantMessage = RawMessage;
			return Result;
		}
	}

	FAIAgentParseResult ParseChatCompletionResponse(const FString& ResponseBody)
	{
		FAIAgentParseResult Result = PlanParserParseResponseInternal(ResponseBody);
		if (Result.IsFailed())
		{
			UE_LOG(LogAgentWingman, Warning, TEXT("Plan parse failed: Reason=%s"), *Result.FailReason);
		}
		return Result;
	}

	FAIAgentParseResult ParseSubmitPlanArguments(const FString& ArgumentsJson)
	{
		const TSharedPtr<FJsonObject> Arguments = PlanParserParseObject(ArgumentsJson);
		if (!Arguments.IsValid())
		{
			return PlanParserMakeFailed(TEXT("ArgumentsNotJson"));
		}
		return ParseSubmitPlanArgumentsObject(Arguments.ToSharedRef());
	}

	FAIAgentParseResult ParseSubmitPlanArgumentsObject(const TSharedRef<FJsonObject>& ArgumentsObject)
	{
		FString Reason;
		if (!PlanParserPrecheckArguments(*ArgumentsObject, Reason))
		{
			return PlanParserMakeFailed(Reason);
		}

		FAIAgentPlan Plan;
		FText ConvertFailReason;
		// bStrictMode=false: 선택 필드가 빠져도 통과시키고, 필수·키·타입은 위 사전 검사가 맡는다.
		if (!FJsonObjectConverter::JsonObjectToUStruct(ArgumentsObject, &Plan, 0, 0, /*bStrictMode*/ false, &ConvertFailReason))
		{
			UE_LOG(LogAgentWingman, Verbose, TEXT("Plan convert failed: %s"), *ConvertFailReason.ToString());
			return PlanParserMakeFailed(TEXT("ConvertFailed"));
		}

		if (!ValidatePlan(Plan, Reason))
		{
			return PlanParserMakeFailed(Reason);
		}

		FAIAgentParseResult Result;
		Result.Outcome = EAIAgentParseOutcome::Plan;
		Result.Plan = MoveTemp(Plan);
		return Result;
	}

	bool ValidatePlan(const FAIAgentPlan& Plan, FString& OutReason)
	{
		if (Plan.Steps.Num() > Schema::MaxSteps)
		{
			OutReason = FString::Printf(TEXT("TooManySteps:%d"), Plan.Steps.Num());
			return false;
		}
		if (Plan.Reply.Len() > Schema::MaxReplyLength)
		{
			OutReason = FString(TEXT("StringTooLong:")) + Schema::Keys::Reply;
			return false;
		}
		if (Plan.Steps.IsEmpty() && Plan.Reply.TrimStartAndEnd().IsEmpty())
		{
			// 단계가 없으면 왜 못 하는지 reply로 설명해야 한다.
			OutReason = TEXT("EmptyPlan");
			return false;
		}

		for (int32 Index = 0; Index < Plan.Steps.Num(); ++Index)
		{
			const FAIAgentPlanStep& Step = Plan.Steps[Index];
			const FString StepPath = FString::Printf(TEXT("%s[%d]."), Schema::Keys::Steps, Index);

			const Schema::FActionSpec* Spec = Schema::FindActionSpec(Step.Action);
			if (!Spec)
			{
				OutReason = Step.Action.IsEmpty()
					? TEXT("MissingField:") + StepPath + Schema::Keys::Action
					: TEXT("UnknownAction:") + Step.Action;
				return false;
			}

			const bool bHasTarget = !Step.TargetId.TrimStartAndEnd().IsEmpty();
			const bool bHasAbility = !Step.AbilityId.TrimStartAndEnd().IsEmpty();
			const bool bHasDuration = Step.DurationSeconds != 0.f;

			if (Spec->bRequiresTargetId && !bHasTarget)
			{
				OutReason = TEXT("MissingField:") + StepPath + Schema::Keys::TargetId;
				return false;
			}
			if (Spec->bRequiresAbilityId && !bHasAbility)
			{
				OutReason = TEXT("MissingField:") + StepPath + Schema::Keys::AbilityId;
				return false;
			}
			// abilityId는 어빌리티 행동에만, durationSeconds는 지속 시간을 받는 행동에만 허용한다.
			if (bHasAbility && !Spec->bRequiresAbilityId)
			{
				OutReason = TEXT("FieldNotAllowed:") + StepPath + Schema::Keys::AbilityId;
				return false;
			}
			if (bHasDuration && !Spec->bAllowsDuration)
			{
				OutReason = TEXT("FieldNotAllowed:") + StepPath + Schema::Keys::DurationSeconds;
				return false;
			}
			if (bHasDuration && !(Step.DurationSeconds > 0.f && Step.DurationSeconds <= Schema::MaxDurationSeconds))
			{
				OutReason = TEXT("DurationOutOfRange:") + StepPath + Schema::Keys::DurationSeconds;
				return false;
			}
			if (Step.TargetId.Len() > Schema::MaxIdLength)
			{
				OutReason = TEXT("StringTooLong:") + StepPath + Schema::Keys::TargetId;
				return false;
			}
			if (Step.AbilityId.Len() > Schema::MaxIdLength)
			{
				OutReason = TEXT("StringTooLong:") + StepPath + Schema::Keys::AbilityId;
				return false;
			}
		}

		return true;
	}
}

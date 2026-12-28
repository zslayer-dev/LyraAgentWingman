#include "AIAgentPlanSchema.h"

#include "AIAgentPlanTypes.h"
#include "AgentWingmanLog.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/IConsoleManager.h"
#include "JsonSchema/JsonSchemaGenerator.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace AgentWingman::PlanSchema
{
	namespace
	{
		// unity 빌드 충돌을 피하려고 이름 있는 네임스페이스(AgentWingman::PlanSchema) 안의 익명 네임스페이스에 둔다.

		const FActionSpec GPlanActionSpecs[] =
		{
			// Name, Description, bRequiresTargetId, bRequiresAbilityId, bAllowsDuration
			{ TEXT("MoveToTarget"), TEXT("Move to the target given by targetId."), true, false, false },
			{ TEXT("CastAbility"), TEXT("Use the ability given by abilityId. Add targetId when the ability needs a target."), false, true, false },
			{ TEXT("HoldPosition"), TEXT("Stay at the current position. Optional targetId is the place to hold, optional durationSeconds limits the time."), false, false, true },
			{ TEXT("FollowTarget"), TEXT("Keep following the player given by targetId until the next order. Not for coming back once: use MoveToTarget."), true, false, false },
		};

		const TCHAR* const GPlanKeys[] = { Keys::Reply, Keys::Steps };
		const TCHAR* const GStepKeys[] = { Keys::Action, Keys::TargetId, Keys::AbilityId, Keys::DurationSeconds };
		const TCHAR* const GPlanRequiredKeys[] = { Keys::Steps };
		const TCHAR* const GStepRequiredKeys[] = { Keys::Action };

		/** 후처리 뒤 남기는 스키마 키. 이 밖은 지우고 횟수를 센다. */
		const TCHAR* const GPlanSchemaAllowedKeys[] = { TEXT("type"), TEXT("properties"), TEXT("required"), TEXT("items"), TEXT("description"), TEXT("enum") };

		/** LLM에 보이는 설명. 에디터 메타데이터(UPROPERTY 주석)는 PIE·패키징에서 빠지므로 쓰지 않는다. */
		const TCHAR* const GToolDescription =
			TEXT("Submit the whole plan for the AI teammate in one call. Put the steps in execution order.");
		const TCHAR* const GReplyDescription =
			TEXT("Short reply shown to the player (max 200 characters).");
		const TCHAR* const GStepsDescription =
			TEXT("Steps in execution order (max 5). Leave empty only when the request cannot be done, and explain in reply.");
		const TCHAR* const GActionDescription =
			TEXT("Action name. MoveToTarget needs targetId. CastAbility needs abilityId. HoldPosition needs nothing. "
				"FollowTarget needs targetId P1, must be the last step and takes no durationSeconds.");
		const TCHAR* const GTargetIdDescription =
			TEXT("Target id string from the given world list (max 64 characters).");
		const TCHAR* const GAbilityIdDescription =
			TEXT("Ability id string from the allowed ability list (max 64 characters).");
		const TCHAR* const GDurationDescription =
			TEXT("Only for HoldPosition: seconds (greater than 0, at most 60). Leave it out when HoldPosition is the last step and the player gave no time: "
				"the hold then lasts until the next order.");

		FString PlanSchemaWithPrefix(const TCHAR* Text)
		{
			return FString(DescriptionPrefix) + Text;
		}

		bool PlanSchemaIsAllowedKey(const FString& Key)
		{
			for (const TCHAR* Allowed : GPlanSchemaAllowedKeys)
			{
				if (Key.Equals(Allowed, ESearchCase::CaseSensitive))
				{
					return true;
				}
			}
			return false;
		}

		/** 허용 키 밖을 지운다. properties의 값과 items 안으로 내려간다(properties의 키 자체는 속성 이름이라 지우지 않는다). */
		void PlanSchemaStripRecursive(const TSharedPtr<FJsonObject>& Schema, TMap<FString, int32>& InOutCounts)
		{
			if (!Schema.IsValid())
			{
				return;
			}

			TArray<FString> KeysToRemove;
			for (const auto& Pair : Schema->Values)
			{
				const FString Key(Pair.Key);
				if (!PlanSchemaIsAllowedKey(Key))
				{
					KeysToRemove.Add(Key);
				}
			}
			for (const FString& Key : KeysToRemove)
			{
				Schema->RemoveField(Key);
				InOutCounts.FindOrAdd(Key)++;
			}

			// 에디터에서는 UPROPERTY 주석이 description으로 들어온다. 코드 표 설명으로 덮어쓰므로 여기서 지운다(센다).
			if (Schema->HasField(TEXT("description")))
			{
				Schema->RemoveField(TEXT("description"));
				InOutCounts.FindOrAdd(TEXT("description(editor)"))++;
			}

			const TSharedPtr<FJsonObject>* Properties = nullptr;
			if (Schema->TryGetObjectField(TEXT("properties"), Properties) && Properties && Properties->IsValid())
			{
				for (const auto& Pair : (*Properties)->Values)
				{
					if (Pair.Value.IsValid() && Pair.Value->Type == EJson::Object)
					{
						PlanSchemaStripRecursive(Pair.Value->AsObject(), InOutCounts);
					}
				}
			}

			const TSharedPtr<FJsonObject>* Items = nullptr;
			if (Schema->TryGetObjectField(TEXT("items"), Items) && Items)
			{
				PlanSchemaStripRecursive(*Items, InOutCounts);
			}
		}

		TArray<TSharedPtr<FJsonValue>> PlanSchemaToJsonStringArray(TConstArrayView<const TCHAR*> Strings)
		{
			TArray<TSharedPtr<FJsonValue>> Out;
			for (const TCHAR* String : Strings)
			{
				Out.Add(MakeShared<FJsonValueString>(String));
			}
			return Out;
		}

		/** 생성기가 만든 properties 키가 코드 키 표와 같은지 본다. */
		void PlanSchemaCompareKeys(const TSharedPtr<FJsonObject>& ObjectSchema, TConstArrayView<const TCHAR*> ExpectedKeys,
			const FString& Where, TArray<FString>& OutMismatches)
		{
			const TSharedPtr<FJsonObject>* Properties = nullptr;
			if (!ObjectSchema.IsValid() || !ObjectSchema->TryGetObjectField(TEXT("properties"), Properties) || !Properties || !Properties->IsValid())
			{
				OutMismatches.Add(FString::Printf(TEXT("%s: no properties"), *Where));
				return;
			}

			for (const TCHAR* Expected : ExpectedKeys)
			{
				if (!(*Properties)->HasField(Expected))
				{
					OutMismatches.Add(FString::Printf(TEXT("%s: missing %s"), *Where, Expected));
				}
			}
			for (const auto& Pair : (*Properties)->Values)
			{
				const FString Key(Pair.Key);
				if (!ExpectedKeys.ContainsByPredicate([&Key](const TCHAR* Expected) { return Key.Equals(Expected, ESearchCase::CaseSensitive); }))
				{
					OutMismatches.Add(FString::Printf(TEXT("%s: unexpected %s"), *Where, *Key));
				}
			}
		}

		/** properties 안의 한 속성 스키마를 꺼낸다. */
		TSharedPtr<FJsonObject> PlanSchemaGetProperty(const TSharedPtr<FJsonObject>& ObjectSchema, const TCHAR* Key)
		{
			const TSharedPtr<FJsonObject>* Properties = nullptr;
			if (ObjectSchema.IsValid() && ObjectSchema->TryGetObjectField(TEXT("properties"), Properties) && Properties && Properties->IsValid())
			{
				const TSharedPtr<FJsonObject>* Property = nullptr;
				if ((*Properties)->TryGetObjectField(Key, Property) && Property)
				{
					return *Property;
				}
			}
			return nullptr;
		}

		void PlanSchemaSetDescription(const TSharedPtr<FJsonObject>& ObjectSchema, const TCHAR* Key, const TCHAR* Description)
		{
			if (const TSharedPtr<FJsonObject> Property = PlanSchemaGetProperty(ObjectSchema, Key))
			{
				Property->SetStringField(TEXT("description"), PlanSchemaWithPrefix(Description));
			}
		}
	}

	TConstArrayView<FActionSpec> GetActionSpecs()
	{
		return MakeArrayView(GPlanActionSpecs);
	}

	const FActionSpec* FindActionSpec(const FString& ActionName)
	{
		for (const FActionSpec& Spec : GPlanActionSpecs)
		{
			if (ActionName.Equals(Spec.Name, ESearchCase::CaseSensitive))
			{
				return &Spec;
			}
		}
		return nullptr;
	}

	TConstArrayView<const TCHAR*> GetPlanKeys() { return MakeArrayView(GPlanKeys); }
	TConstArrayView<const TCHAR*> GetStepKeys() { return MakeArrayView(GStepKeys); }
	TConstArrayView<const TCHAR*> GetPlanRequiredKeys() { return MakeArrayView(GPlanRequiredKeys); }
	TConstArrayView<const TCHAR*> GetStepRequiredKeys() { return MakeArrayView(GStepRequiredKeys); }

	FSchemaBuildResult BuildPlanParametersSchema()
	{
		FSchemaBuildResult Result;

		// required는 아래에서 덮어쓰므로 필터는 기본값으로 둔다(RequiredPropertyMemberPaths로는 목록을 좁힐 수 없음, 헤더 주석 참고).
		const TSharedPtr<FJsonObject> Schema = FJsonSchemaGenerator::UStructToJsonSchemaObject(FAIAgentPlan::StaticStruct());
		if (!Schema.IsValid())
		{
			UE_LOG(LogAgentWingman, Error, TEXT("BuildPlanParametersSchema: generator returned null"));
			return Result;
		}

		PlanSchemaStripRecursive(Schema, Result.StrippedKeyCounts);

		// 생성기 속성 이름과 코드 키 표가 같은지(구조체 필드를 바꾸고 표를 안 고친 경우를 잡는다).
		PlanSchemaCompareKeys(Schema, GetPlanKeys(), TEXT("plan"), Result.KeyMismatches);
		const TSharedPtr<FJsonObject> StepsSchema = PlanSchemaGetProperty(Schema, Keys::Steps);
		const TSharedPtr<FJsonObject>* StepItems = nullptr;
		TSharedPtr<FJsonObject> StepSchema;
		if (StepsSchema.IsValid() && StepsSchema->TryGetObjectField(TEXT("items"), StepItems) && StepItems)
		{
			StepSchema = *StepItems;
		}
		PlanSchemaCompareKeys(StepSchema, GetStepKeys(), TEXT("step"), Result.KeyMismatches);

		// required: 코드 표로 덮어쓴다.
		Schema->SetArrayField(TEXT("required"), PlanSchemaToJsonStringArray(GetPlanRequiredKeys()));
		if (StepSchema.IsValid())
		{
			StepSchema->SetArrayField(TEXT("required"), PlanSchemaToJsonStringArray(GetStepRequiredKeys()));
		}

		// description: 코드 표에서, 접두어 [AW].
		PlanSchemaSetDescription(Schema, Keys::Reply, GReplyDescription);
		PlanSchemaSetDescription(Schema, Keys::Steps, GStepsDescription);
		PlanSchemaSetDescription(StepSchema, Keys::Action, GActionDescription);
		PlanSchemaSetDescription(StepSchema, Keys::TargetId, GTargetIdDescription);
		PlanSchemaSetDescription(StepSchema, Keys::AbilityId, GAbilityIdDescription);
		PlanSchemaSetDescription(StepSchema, Keys::DurationSeconds, GDurationDescription);

		// action enum: 행동 표에서.
		if (const TSharedPtr<FJsonObject> ActionSchema = PlanSchemaGetProperty(StepSchema, Keys::Action))
		{
			TArray<TSharedPtr<FJsonValue>> EnumValues;
			for (const FActionSpec& Spec : GetActionSpecs())
			{
				EnumValues.Add(MakeShared<FJsonValueString>(Spec.Name));
			}
			ActionSchema->SetArrayField(TEXT("enum"), EnumValues);
		}

		for (const FString& Mismatch : Result.KeyMismatches)
		{
			UE_LOG(LogAgentWingman, Error, TEXT("BuildPlanParametersSchema: key mismatch: %s"), *Mismatch);
		}

		Result.Schema = Schema;
		return Result;
	}

	TSharedPtr<FJsonObject> BuildSubmitPlanTool(FSchemaBuildResult* OutBuildResult)
	{
		FSchemaBuildResult BuildResult = BuildPlanParametersSchema();
		if (!BuildResult.Schema.IsValid())
		{
			return nullptr;
		}

		const TSharedRef<FJsonObject> Function = MakeShared<FJsonObject>();
		Function->SetStringField(TEXT("name"), ToolName);
		Function->SetStringField(TEXT("description"), PlanSchemaWithPrefix(GToolDescription));
		Function->SetObjectField(TEXT("parameters"), BuildResult.Schema);

		const TSharedRef<FJsonObject> Tool = MakeShared<FJsonObject>();
		Tool->SetStringField(TEXT("type"), TEXT("function"));
		Tool->SetObjectField(TEXT("function"), Function);

		if (OutBuildResult)
		{
			*OutBuildResult = MoveTemp(BuildResult);
		}
		return Tool;
	}

	FString JsonObjectToCondensedString(const TSharedRef<FJsonObject>& JsonObject)
	{
		FString Out;
		const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Out);
		FJsonSerializer::Serialize(JsonObject, Writer);
		return Out;
	}
}

// 디버그: submit_plan 도구 정의와 후처리 기록을 로그로 찍는다.
static FAutoConsoleCommand GAgentWingmanDumpSchemaCommand(
	TEXT("AgentWingman.DumpSchema"),
	TEXT("submit_plan 도구 정의 JSON과 스키마 후처리 기록(지운 키)을 로그로 찍는다."),
	FConsoleCommandDelegate::CreateLambda([]()
	{
		using namespace AgentWingman::PlanSchema;

		FSchemaBuildResult BuildResult;
		const TSharedPtr<FJsonObject> Tool = BuildSubmitPlanTool(&BuildResult);
		if (!Tool.IsValid())
		{
			UE_LOG(LogAgentWingman, Error, TEXT("DumpSchema: failed to build schema"));
			return;
		}

		UE_LOG(LogAgentWingman, Log, TEXT("DumpSchema: %s"), *JsonObjectToCondensedString(Tool.ToSharedRef()));

		TArray<FString> StrippedParts;
		for (const TPair<FString, int32>& Pair : BuildResult.StrippedKeyCounts)
		{
			StrippedParts.Add(FString::Printf(TEXT("%s x%d"), *Pair.Key, Pair.Value));
		}
		UE_LOG(LogAgentWingman, Log, TEXT("DumpSchema: Stripped=[%s] KeyMismatch=%d GIsEditor=%d"),
			*FString::Join(StrippedParts, TEXT(", ")), BuildResult.KeyMismatches.Num(), GIsEditor ? 1 : 0);
	}));

// submit_plan 도구 정의와 계획 스키마. 행동 표·키 목록·상한은 여기 한 곳에 두고 파서·검증·테스트가 같이 쓴다.

#pragma once

#include "CoreMinimal.h"
#include "Containers/ArrayView.h"

class FJsonObject;

namespace AgentWingman::PlanSchema
{
	/** 도구 이름. */
	inline const TCHAR* const ToolName = TEXT("submit_plan");

	/** 구조 검증 상한. */
	inline constexpr int32 MaxSteps = 5;
	inline constexpr int32 MaxReplyLength = 200;
	inline constexpr int32 MaxIdLength = 64;
	inline constexpr float MaxDurationSeconds = 60.f;

	/** JSON 키(FJsonObjectConverter 규칙으로 바뀐 이름). 파서의 모르는 키 검사와 Schema 테스트가 쓴다. */
	namespace Keys
	{
		inline const TCHAR* const Reply = TEXT("reply");
		inline const TCHAR* const Steps = TEXT("steps");
		inline const TCHAR* const Action = TEXT("action");
		inline const TCHAR* const TargetId = TEXT("targetId");
		inline const TCHAR* const AbilityId = TEXT("abilityId");
		inline const TCHAR* const DurationSeconds = TEXT("durationSeconds");
	}

	/** 행동 하나의 규칙. 행동별 필수 필드는 스키마가 아니라 여기서 정한다. */
	struct FActionSpec
	{
		const TCHAR* Name;
		const TCHAR* Description;
		bool bRequiresTargetId;
		bool bRequiresAbilityId;
		bool bAllowsDuration;
	};

	/** 허용 행동 목록(M1). 좌표 인자·InteractWithActor는 M2 이후. */
	AGENTWINGMANRUNTIME_API TConstArrayView<FActionSpec> GetActionSpecs();

	/** 대소문자를 구분해 찾는다. 없으면 nullptr. */
	AGENTWINGMANRUNTIME_API const FActionSpec* FindActionSpec(const FString& ActionName);

	/** 계획 객체에 허용되는 키, 단계 객체에 허용되는 키. */
	AGENTWINGMANRUNTIME_API TConstArrayView<const TCHAR*> GetPlanKeys();
	AGENTWINGMANRUNTIME_API TConstArrayView<const TCHAR*> GetStepKeys();

	/** 코드에서 지정하는 required 목록. */
	AGENTWINGMANRUNTIME_API TConstArrayView<const TCHAR*> GetPlanRequiredKeys();
	AGENTWINGMANRUNTIME_API TConstArrayView<const TCHAR*> GetStepRequiredKeys();

	/** 설명 앞에 붙이는 접두어. 에디터 메타데이터가 아니라 코드 표에서 온 설명임을 로그로 구분하려고 둔다. */
	inline const TCHAR* const DescriptionPrefix = TEXT("[AW] ");

	/** 스키마 생성 결과와 후처리 기록. */
	struct FSchemaBuildResult
	{
		/** 후처리까지 끝난 스키마. 생성 실패면 nullptr. */
		TSharedPtr<FJsonObject> Schema;

		/** 생성기가 넣었다가 후처리에서 지운 키와 횟수(확인 항목: $schema·$ref·$defs·anyOf·title 등). */
		TMap<FString, int32> StrippedKeyCounts;

		/** 생성기가 만든 속성 이름이 코드 키 표와 다르면 그 내용. 비어 있으면 일치. */
		TArray<FString> KeyMismatches;
	};

	/**
	 * FAIAgentPlan에서 submit_plan 인자 스키마를 만든다.
	 * 1) FJsonSchemaGenerator::UStructToJsonSchemaObject로 생성
	 * 2) 허용 키(type·properties·required·items·description·enum) 밖은 지움(title, 에디터 전용 메타데이터 등)
	 * 3) description·action enum·required를 코드 표에서 넣음
	 * required를 덮어쓰는 이유: RequiredPropertyMemberPaths는 목록을 "추가"만 하고, 목록 밖이라도
	 * 기본값 메타데이터가 없는 속성은 계속 required에 넣는다(JsonSchemaGenerator.cpp:288~299).
	 */
	AGENTWINGMANRUNTIME_API FSchemaBuildResult BuildPlanParametersSchema();

	/** Chat Completions tools[] 항목 형식: {"type":"function","function":{"name","description","parameters"}}. */
	AGENTWINGMANRUNTIME_API TSharedPtr<FJsonObject> BuildSubmitPlanTool(FSchemaBuildResult* OutBuildResult = nullptr);

	/** JSON 객체를 한 줄 문자열로. */
	AGENTWINGMANRUNTIME_API FString JsonObjectToCondensedString(const TSharedRef<FJsonObject>& JsonObject);
}

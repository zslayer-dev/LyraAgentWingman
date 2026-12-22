// LLM이 submit_plan 도구로 보내는 계획의 공통 구조체.
// 공급자 형식(Chat Completions·녹화 재생 등)과 무관하게 이 구조체로 모은 뒤 같은 검증을 거친다(M1 결정 2026-12-10).
// JSON 키는 FJsonObjectConverter 규칙(첫 글자 소문자)을 따른다: reply, steps, action, targetId, abilityId, durationSeconds.

#pragma once

#include "CoreMinimal.h"
#include "AIAgentPlanTypes.generated.h"

/**
 * 계획의 한 단계. 행동마다 쓰는 필드가 달라도 스키마는 평평하게 둔다(anyOf 금지).
 * 행동별 필수 필드는 스키마가 아니라 코드(AgentWingman::PlanSchema 행동 표)에서 검사한다.
 * 필드를 추가하면 AIAgentPlanSchema.cpp의 키·설명 표도 함께 고친다(Schema 테스트가 어긋남을 잡는다).
 */
USTRUCT()
struct FAIAgentPlanStep
{
	GENERATED_BODY()

	/** 행동 이름. 허용 목록은 코드 상수(AgentWingman::PlanSchema::GetActionSpecs). */
	UPROPERTY()
	FString Action;

	/** 대상 ID(문자열). 월드에 실제로 있는지는 M2에서 월드 컨텍스트로 검사한다. */
	UPROPERTY()
	FString TargetId;

	/** 어빌리티 ID(문자열). 허용 목록 대조는 M3. */
	UPROPERTY()
	FString AbilityId;

	/** 지속 시간(초). 0이면 지정하지 않은 것으로 본다. */
	UPROPERTY()
	float DurationSeconds = 0.f;
};

/** submit_plan 인자 전체. */
USTRUCT()
struct FAIAgentPlan
{
	GENERATED_BODY()

	/** 플레이어에게 보일 짧은 답. */
	UPROPERTY()
	FString Reply;

	/** 실행 순서대로 나열한 단계. */
	UPROPERTY()
	TArray<FAIAgentPlanStep> Steps;
};

/** 응답 파싱 결과 종류. */
enum class EAIAgentParseOutcome : uint8
{
	/** submit_plan 계획을 받았고 구조 검증을 통과함. */
	Plan,
	/** 도구 호출 없이 텍스트만 옴. 실패가 아니라 정식 분기. */
	TextOnly,
	/** 형식·검증 실패. FailReason에 이유 코드. */
	Failed,
};

/**
 * 파서 출력. 셋 중 하나(Outcome)와 원문 보관 필드.
 * 녹화·재생(M1.3)은 HTTP 본문을 저장하므로 이 구조체는 직렬화하지 않는다(USTRUCT 아님).
 */
struct FAIAgentParseResult
{
	EAIAgentParseOutcome Outcome = EAIAgentParseOutcome::Failed;

	/** Outcome == Plan일 때 유효. */
	FAIAgentPlan Plan;

	/** Outcome == TextOnly일 때 모델이 보낸 텍스트. */
	FString Text;

	/** Outcome == Failed일 때 이유 코드(예: "ArgumentsNotJson", "UnknownAction:Fly"). */
	FString FailReason;

	/**
	 * 응답의 assistant 메시지 원문(JSON). 재계획 때 그대로 돌려보내야 하는 공급자 대비
	 * (Gemini thought signature). 재계획 방식은 M4에서 정한다.
	 */
	FString RawAssistantMessage;

	bool IsPlan() const { return Outcome == EAIAgentParseOutcome::Plan; }
	bool IsTextOnly() const { return Outcome == EAIAgentParseOutcome::TextOnly; }
	bool IsFailed() const { return Outcome == EAIAgentParseOutcome::Failed; }
};

// AgentWingman 서브시스템(GameInstance). 공급자·HTTP 서비스 역할(M1 결정 2026-12-10).
// M2.2부터 진행 중 요청 목록(요청 상태)은 UAIAgentGameStateComponent가 든다. 요청 ID 발급은 맵이 바뀌어도 겹치지 않게 여기서 한다.
// 여기는 공급자 선택, 요청 보내기, 결과 로그·측정, 결과 돌려주기, 늦은 응답 버림만 한다.

#pragma once

#include "Subsystems/GameInstanceSubsystem.h"
#include "AIAgentProvider.h"
#include "AIAgentProviderTypes.h"
#include "AIAgentSubsystem.generated.h"

UCLASS()
class UAIAgentSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/** 새 요청 ID. 공급자와 수명이 같아 맵 전환 뒤에도 늦은 응답과 겹치지 않는다. 0은 쓰지 않는다. */
	int32 AllocateRequestId() { return NextRequestId++; }

	/**
	 * 요청을 공급자에 보낸다. 권한 쪽에서만 부른다(GameState 컴포넌트). RequestId는 AllocateRequestId로 받은 값이다.
	 * 결과 로그(Request %d done/failed)와 측정 줄은 여기서 찍는다.
	 * @return 시작했으면 true(결과는 나중에 OnComplete, 공급자에 따라 이 호출 안에서 올 수도 있다).
	 *         보내기 전에 실패하면 false와 OutFailure(실패 로그·측정은 이미 찍었고 OnComplete는 부르지 않는다).
	 */
	bool StartRequest(int32 RequestId, const FAIAgentProviderRequest& Request, FAIAgentProviderCompleteDelegate OnComplete,
		FAIAgentProviderResult& OutFailure);

	/**
	 * 규칙 빠른 경로(M2.3): 공급자를 만들거나 부르지 않고 규칙 계획을 LLM 결과와 같은 형태로 만든다.
	 * 구조 검증(ValidatePlan)·결과 로그·측정 줄은 여기서, 대상 검증과 실행은 부른 쪽이 LLM 결과와 같은 길로 한다.
	 */
	FAIAgentProviderResult CompleteRuleRequest(int32 RequestId, const FAIAgentProviderRequest& Request, const FAIAgentPlan& Plan);

	/**
	 * 공급자 없이 이미 얻은 파싱 결과로 요청을 끝낸다(규칙, 콘솔 Debug.Plan). 결과 로그·측정 줄을 남긴다.
	 * @param Label 로그의 Provider= 값(AgentWingman::Metrics의 RuleProviderName·DebugProviderName).
	 */
	FAIAgentProviderResult CompleteLocalRequest(int32 RequestId, const FAIAgentProviderRequest& Request, const FAIAgentParseResult& ParseResult,
		const FString& Label);

	/**
	 * 진행 중 요청을 잊는다. 늦게 온 응답은 "discarded: late response"로 버린다.
	 * 공급자에 요청별 취소가 없어(IAIAgentProvider::CancelAll만) HTTP 연결은 끊지 않는다. 로그는 부른 쪽이 찍는다.
	 */
	void CancelRequest(int32 RequestId);

	/** 진행 중 요청을 받은 공급자 이름(로그의 Provider= 값). 진행 중이 아니면 빈 문자열. */
	FString GetInFlightProvider(int32 RequestId) const;

	int32 GetInFlightRequestCount() const { return InFlightRequests.Num(); }

private:
	/**
	 * 지금 고른 공급자. 고르는 규칙(M1.3): CVar AgentWingman.Provider가 비어 있으면 설정 ActiveProfile, "Mock"이면 재생 공급자,
	 * 그 밖에는 프로필 이름. AgentWingman.Record=1이면 HTTP 공급자를 기록기로 감싼다.
	 * 선택(이름 + Record)이 바뀌었고 진행 중 요청이 없으면 새로 만든다. 실패하면 nullptr와 OutFailure.
	 */
	IAIAgentProvider* GetOrCreateProvider(FAIAgentProviderResult& OutFailure);

	void HandleProviderComplete(const FAIAgentProviderResult& Result);

	static void LogResult(const FAIAgentProviderResult& Result, const FString& ProviderLabel);

	/** 공급자에 나가 있는 요청 하나. 로그·측정과 결과 전달용(요청 상태 자체는 GameState 컴포넌트). */
	struct FInFlightRequest
	{
		FString CommandText;
		/** 명령 접수 시각(없으면 보낸 시각). */
		double StartTimeSeconds = 0.0;
		double AckMs = -1.0;
		/** 로그·측정용(M1.3). */
		FString ProviderLabel;
		FString ScenarioId;
		bool bColdGuess = false;
		FAIAgentProviderCompleteDelegate OnComplete;
	};

	/** 로그·측정에 쓸 요청 정보(공급자 이름 제외). */
	static FInFlightRequest MakeInFlight(const FAIAgentProviderRequest& Request);

	/** 측정 로그 한 줄(M1.3). */
	void WriteMetrics(const FAIAgentProviderResult& Result, const FInFlightRequest& Request);

	/** 공급자 선택 이름(Mock 또는 프로필 이름). */
	FString GetWantedProviderName() const;

	int32 NextRequestId = 1;
	TMap<int32, FInFlightRequest> InFlightRequests;

	TSharedPtr<IAIAgentProvider> Provider;
	/** 지금 공급자를 만든 선택 키(이름 + Record). */
	FString ProviderKey;
	/** 로그의 Provider= 값(Mock 또는 프로필 이름). */
	FString ProviderLabel;
	/** 지금 공급자의 프로필 모델·reasoning(측정 로그에서 결과에 값이 없을 때). Mock은 비어 있다. */
	FString ProviderModel;
	FString ProviderReasoningEffort;

	/** cold 추정용: 모델별 마지막 완료 시각(FPlatformTime::Seconds). */
	TMap<FString, double> LastCompleteSecondsByModel;
};

// 공급자 인터페이스(M1.2). 구현: HTTP 공급자(프로필 + 형식 어댑터). M1.3에서 녹화기·재생 공급자가 같은 인터페이스를 쓴다.
// 요청 ID와 진행 중 요청 목록은 M2.2부터 UAIAgentGameStateComponent가 든다. 공급자는 요청별 취소가 없고 CancelAll만 있다.

#pragma once

#include "CoreMinimal.h"
#include "AIAgentProviderTypes.h"

/** 요청 완료 델리게이트. 게임 스레드에서만 부른다. */
DECLARE_DELEGATE_OneParam(FAIAgentProviderCompleteDelegate, const FAIAgentProviderResult& /*Result*/);

class AGENTWINGMANRUNTIME_API IAIAgentProvider
{
public:
	virtual ~IAIAgentProvider() = default;

	/** 로그용 설명(프로필 이름·모델 등). 키는 넣지 않는다. */
	virtual FString Describe() const = 0;

	/**
	 * 비동기 요청을 시작한다.
	 * @return 시작했으면 true(결과는 OnComplete로 나중에 옴). 보내기 전에 실패하면 false와 OutImmediateFailure(OnComplete는 부르지 않음).
	 */
	virtual bool StartRequest(int32 RequestId, const FAIAgentProviderRequest& Request,
		FAIAgentProviderCompleteDelegate OnComplete, FAIAgentProviderResult& OutImmediateFailure) = 0;

	/** 진행 중 요청을 전부 취소한다. 완료 델리게이트는 부르지 않는다(호출한 쪽이 cancelled 로그를 찍음). */
	virtual void CancelAll() = 0;
};

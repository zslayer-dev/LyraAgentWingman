// 재생(Mock) 공급자(M1.3): 명령의 시나리오 ID로 녹화를 찾아 응답 본문을 같은 형식 어댑터로 다시 해석해 돌려준다.
// 네트워크·토큰을 쓰지 않는다. 녹화가 없으면 즉시 실패(Reason=NoRecording).
// 결과는 코어 티커로 다음 틱(또는 녹화 당시 지연 뒤)에 넘긴다. HTTP 공급자와 같이 "시작 -> 나중에 완료" 계약을 지킨다.
// 수명: 티커 람다는 약참조로 공급자를 다시 확인하고, CancelAll은 티커를 지워 완료 델리게이트를 부르지 않는다.

#pragma once

#include "CoreMinimal.h"
#include "AIAgentProvider.h"
#include "Containers/Ticker.h"

class FAIAgentReplayProvider : public IAIAgentProvider, public TSharedFromThis<FAIAgentReplayProvider>
{
public:
	virtual ~FAIAgentReplayProvider() override;

	virtual FString Describe() const override;
	virtual bool StartRequest(int32 RequestId, const FAIAgentProviderRequest& Request,
		FAIAgentProviderCompleteDelegate OnComplete, FAIAgentProviderResult& OutImmediateFailure) override;
	virtual void CancelAll() override;

	int32 GetPendingCount() const { return Pending.Num(); }

private:
	void HandleTick(int32 RequestId);

	struct FPendingReplay
	{
		FTSTicker::FDelegateHandle TickerHandle;
		FAIAgentProviderResult Result;
		FAIAgentProviderCompleteDelegate OnComplete;
	};

	TMap<int32, FPendingReplay> Pending;
};

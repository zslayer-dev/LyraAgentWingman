// HTTP 공급자: 프로필 + 형식 어댑터로 OpenAI 호환 엔드포인트에 요청한다(M1.2).
// 수명 규칙:
//  - 콜백 첫 줄에서 IsInGameThread() 확인. 강제 종료 때는 HTTP 틱이 게임 스레드 밖에서 돌 수 있다(HttpManager.cpp:497~498).
//  - 콜백은 TWeakPtr로 공급자를 다시 확인한다. 공급자가 없으면 늦은 응답으로 버린다.
//  - CancelAll은 완료 델리게이트를 먼저 끊고 CancelRequest. 취소해도 다음 HTTP 틱에 실패 콜백이 오기 때문(HttpRequestCommon.cpp:295~297, 884).

#pragma once

#include "CoreMinimal.h"
#include "AIAgentProvider.h"
#include "Interfaces/IHttpRequest.h"

class IAIAgentWireFormat;

class FAIAgentHttpProvider : public IAIAgentProvider, public TSharedFromThis<FAIAgentHttpProvider>
{
public:
	FAIAgentHttpProvider(const FAIAgentProviderProfile& InProfile, const TSharedRef<IAIAgentWireFormat>& InFormat);
	virtual ~FAIAgentHttpProvider() override;

	virtual FString Describe() const override;
	virtual bool StartRequest(int32 RequestId, const FAIAgentProviderRequest& Request,
		FAIAgentProviderCompleteDelegate OnComplete, FAIAgentProviderResult& OutImmediateFailure) override;
	virtual void CancelAll() override;

	const FAIAgentProviderProfile& GetProfile() const { return Profile; }

	/** BaseUrl 호스트가 이 PC(localhost·127.0.0.1·[::1])인지. 아니면 AgentWingman.AllowCloud가 1이어야 보낸다. */
	static bool IsLocalHostUrl(const FString& Url);

private:
	void HandleRequestComplete(int32 RequestId, FHttpRequestPtr HttpRequest, FHttpResponsePtr HttpResponse, bool bProcessedSuccessfully);

	struct FInFlightRequest
	{
		FHttpRequestPtr HttpRequest;
		FAIAgentProviderCompleteDelegate OnComplete;
		/** 결과에 실어 보낼 요청 정보(M1.3 녹화·측정용). 헤더·키는 담지 않는다. */
		FString RequestBody;
		FString Model;
		FString ReasoningEffort;
	};

	FAIAgentProviderProfile Profile;
	TSharedRef<IAIAgentWireFormat> Format;
	TMap<int32, FInFlightRequest> InFlight;
};

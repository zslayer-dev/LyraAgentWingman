// 기록기(M1.3): 다른 공급자(HTTP)를 감싸 완료 결과를 녹화 파일로 남긴 뒤 그대로 넘긴다.
// 요청 수명·취소는 안쪽 공급자가 맡는다(M1.2 규칙 그대로). 완료 람다는 이 객체를 잡지 않는다(값 복사만).
// 응답 본문이 온 결과만 녹화한다(Plan·TextOnly·ParseFailed·HttpStatus). 연결 실패·타임아웃·취소는 본문이 없어 녹화하지 않는다.

#pragma once

#include "CoreMinimal.h"
#include "AIAgentProvider.h"

class FAIAgentRecordingProvider : public IAIAgentProvider
{
public:
	FAIAgentRecordingProvider(const TSharedRef<IAIAgentProvider>& InInner, const FString& InProfileName, const FString& InWireFormat);
	virtual ~FAIAgentRecordingProvider() override;

	virtual FString Describe() const override;
	virtual bool StartRequest(int32 RequestId, const FAIAgentProviderRequest& Request,
		FAIAgentProviderCompleteDelegate OnComplete, FAIAgentProviderResult& OutImmediateFailure) override;
	virtual void CancelAll() override;

private:
	TSharedRef<IAIAgentProvider> Inner;
	FString ProfileName;
	FString WireFormat;
};

// 동료의 대답을 소리 내어 읽을 글로 바꾼다(M3.14). 순수 함수(AgentWingman.Speech.* 테스트).

#pragma once

#include "CoreMinimal.h"

namespace AgentWingman::Speech
{
	/** 이보다 길면 문장 끝에서 자른다. 화면에는 전체가 나온다. */
	inline constexpr int32 MaxSpokenLength = 80;

	/**
	 * CP_2 -> "이번 거점", E1 -> "적"처럼 이름을 바꾸고 뒤의 조사를 맞춘다. 소리로 읽을 수 없는 기호는 뺀다.
	 * 한자·가나 등 다른 문자가 섞였으면 읽지 않는다: 계획을 실행하면 "알겠어."만, 아니면 빈 글.
	 */
	FString MakeSpokenText(const FString& Reply, bool bPlanRuns);

	/** MaxLength보다 길면 문장 끝에서, 없으면 빈칸에서 자른다. */
	FString Shorten(const FString& Text, int32 MaxLength);

	/** 거절·실패를 알리는 말. 모르는 코드는 앞 문장만 말한다. 말하지 않을 이유(동료가 쓰러짐, 추월, 취소)면 빈 글. */
	FString MakeSpokenProblem(const FString& Reason);

	/**
	 * 긴 글을 끊어 읽을 자리(문장부호, "~하고" 뒤)에서 나눈다. 앞 토막을 말하는 동안 다음 토막을 만들어, 긴 대답도 첫 소리가 빨리 난다.
	 * 토막을 이으면 원래 글이다(사이의 빈칸 하나 빼고).
	 */
	TArray<FString> SplitForSpeech(const FString& Text);

	/** 합성 서버에 알릴 언어: 한글이 있으면 "ko", 아니면 "en". */
	FString GetLanguage(const FString& Text);
}

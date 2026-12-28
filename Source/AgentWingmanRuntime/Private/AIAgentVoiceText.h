// 인식한 글을 명령으로 쓰기 전에 다듬고 거른다(M3.13). 순수 함수(AgentWingman.Voice.* 테스트).
// 인식기는 무음이나 총소리에도 문장을 지어내므로, 실행이나 외부 LLM 호출로 넘어가기 전에 여기서 막는다.

#pragma once

#include "CoreMinimal.h"

namespace AgentWingman::Voice
{
	struct FHeard
	{
		/** 명령으로 보낼 글. 거절했으면 화면에 보일 글. */
		FString Text;
		/** 고친 것을 알리는 말. 예: "4번을 1번으로 고침", "'따라봐'에서 고침". */
		FString Note;
		/** 거절 이유 코드. 비어 있으면 보내도 된다: "Empty", "Invented", "NotCommand"(잡담으로는 보낼 수 있다), "UnknownPoint:<번호>". */
		FString RejectReason;
	};

	/** 문장부호를 빼고, "거점" 앞의 일번·이번·삼번만 숫자로 바꾼다. 띄어쓰기는 고치지 않는다(M3.12 채점과 같은 다듬기). */
	FString Polish(const FString& Raw);

	/** 무음·잡음에서 지어낸 모양인지: '-'로 시작, 괄호·기호, 같은 문장의 되풀이. */
	bool LooksInvented(const FString& Raw);

	/** 명령 낱말이 있는지. 두 글자 이상은 어절의 앞부분과, 한 글자는 어절 전체와 비교한다. */
	bool HasCommandWord(const FString& Text, const TArray<FString>& CommandWords);

	/** 인식기가 자주 지어내는 문장이 들어 있는지. 띄어쓰기와 대소문자는 보지 않는다. */
	bool HasIgnoredPhrase(const FString& Text, const TArray<FString>& Phrases);

	/**
	 * 말한 길이에 비해 글이 너무 긴지. 짧은 말에서 힌트 문장이 대신 나온 것을 의심하는 데 쓴다("따라와" -> "2번 거점으로 가").
	 * 여섯 글자(한글 음절과 숫자)부터 보고, 여덟 글자까지만 센다. 오래 말한 긴 문장은 짧은 명령일 수 없어 보지 않는다. MinMsPerSyllable이 0이면 항상 false.
	 */
	bool IsTooLongForSpeech(const FString& Text, int32 SpanMs, int32 MinMsPerSyllable);

	/**
	 * 인식한 글 하나를 처리한다.
	 * @param NumControlPoints 지금 맵의 거점 수(번호는 1부터).
	 */
	FHeard Interpret(const FString& Raw, int32 NumControlPoints, const TArray<FString>& CommandWords);
}

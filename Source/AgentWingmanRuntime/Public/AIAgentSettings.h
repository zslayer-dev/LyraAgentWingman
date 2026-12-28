// AgentWingman 설정.
// config=AgentWingman(defaultconfig 없음): 설정 창이 Lyra Config/Default*.ini를 저장하지 않게 한다.
// API 키 필드는 두지 않는다. 키는 프로필에 적은 환경 변수 이름으로만 읽는다.

#pragma once

#include "Engine/DeveloperSettings.h"
#include "InputCoreTypes.h"
#include "AIAgentProviderTypes.h"
#include "AIAgentSettings.generated.h"

class AAIController;
class UAnimMontage;
class UBehaviorTree;
class UDataAsset;
class UGameplayEffect;
class USoundClass;

UCLASS(config=AgentWingman, meta=(DisplayName="Agent Wingman"))
class UAIAgentSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UAIAgentSettings();

	virtual FName GetCategoryName() const override;

	/** 이름으로 프로필을 찾는다. 없으면 nullptr. */
	const FAIAgentProviderProfile* FindProfile(FName ProfileName) const;

	// LLM 요청 제한 시간(초). 프로필 TimeoutSeconds가 0일 때의 기본값이자 M7 폴백 판정 기준.
	// 기본값은 플러그인 Config/DefaultAgentWingman.ini에서 덮어쓴다.
	UPROPERTY(config, EditAnywhere, Category="Request", meta=(ClampMin="1.0"))
	float RequestTimeoutSeconds = 30.0f;

	// 사용할 프로필 이름. M1.3에서 AgentWingman.Provider CVar가 이 값을 덮어쓴다.
	UPROPERTY(config, EditAnywhere, Category="Provider")
	FName ActiveProfile = TEXT("Local");

	// 공급자 프로필 목록. 값은 플러그인 Config/DefaultAgentWingman.ini.
	UPROPERTY(config, EditAnywhere, Category="Provider")
	TArray<FAIAgentProviderProfile> Profiles;

	// 동료 컨트롤러 클래스(M2.1). Lyra 봇 컨트롤러의 BP 자식(C++ 상속 불가). 값은 플러그인 ini.
	UPROPERTY(config, EditAnywhere, Category="Wingman")
	TSoftClassPtr<AAIController> WingmanControllerClass;

	// 동료 메시에 입힐 팀 표시 에셋(M3.10, ULyraTeamDisplayAsset). 팀은 바꾸지 않고 색만 쓴다. 비우면 팀 색 그대로. 비공개 클래스라 UDataAsset으로 둔다.
	UPROPERTY(config, EditAnywhere, Category="Wingman")
	TSoftObjectPtr<UDataAsset> WingmanDisplayAsset;

	// 동료가 돌려야 하는 방어 BT(M3.2). 실제 지정은 컨트롤러 BP의 BTAsset이고, 이 값은 지금 도는 BT와 비교해 다르면 경고하는 데만 쓴다.
	UPROPERTY(config, EditAnywhere, Category="Wingman")
	TSoftObjectPtr<UBehaviorTree> DefenseBehaviorTree;

	// 거점 액터 클래스(M2.2). ShooterCore B_ControlPointVolume(BP라 C++ include 불가). 값은 플러그인 ini.
	UPROPERTY(config, EditAnywhere, Category="WorldContext")
	TSoftClassPtr<AActor> ControlPointClass;

	// MoveToTarget 도착 반경(cm, M2.2). 액터 목표면 목표 충돌 반경이 더해진다(FAIMoveRequest 기본 동작).
	UPROPERTY(config, EditAnywhere, Category="Wingman", meta=(ClampMin="0.0"))
	float MoveAcceptanceRadius = 150.f;

	// 플레이어에게 갈 때, 길이 플레이어까지 이어지지 않아도 이 거리(cm) 안까지 갈 수 있으면 거기까지 가고 성공으로 본다(M3.1).
	// 상자 위·난간처럼 내비메시가 이어지지 않은 곳에 플레이어가 설 때를 위한 것. 0이면 끈다. 거점 등 다른 목표에는 쓰지 않는다.
	UPROPERTY(config, EditAnywhere, Category="Wingman", meta=(ClampMin="0.0"))
	float PlayerApproachMaxGap = 500.f;

	// 이동의 최대 시간(초, M3.1. HoldPosition이 자리로 가는 이동도 포함). 넘으면 이동을 취소하고 큐를 실패로 끝낸다(Result=Timeout).
	UPROPERTY(config, EditAnywhere, Category="Wingman", meta=(ClampMin="1.0"))
	float MoveMaxSeconds = 30.f;

	// 따라다니기(M3.8): 서 있다가 플레이어와 이 거리(cm)보다 멀어지면 다시 출발한다. 서는 거리(MoveAcceptanceRadius + 두 캡슐 반경)보다 넉넉히 커야 섰다 갔다를 반복하지 않는다.
	UPROPERTY(config, EditAnywhere, Category="Wingman", meta=(ClampMin="300.0"))
	float FollowResumeDistance = 500.f;

	// 따라다니기: 길이 없거나 이동이 끊겼을 때 다시 해 보기까지의 시간(초). 새 명령이 올 때까지 포기하지 않는다.
	UPROPERTY(config, EditAnywhere, Category="Wingman", meta=(ClampMin="0.25"))
	float FollowRetrySeconds = 1.f;

	// 수류탄(M3.3). Lyra 에셋을 그대로 쓴다. 셋 중 하나라도 못 불러오면 동료에게 어빌리티를 주지 않는다. 값은 플러그인 ini.
	UPROPERTY(config, EditAnywhere, Category="Grenade")
	TSoftClassPtr<AActor> GrenadeProjectileClass;

	UPROPERTY(config, EditAnywhere, Category="Grenade")
	TSoftClassPtr<UGameplayEffect> GrenadeCooldownEffect;

	UPROPERTY(config, EditAnywhere, Category="Grenade")
	TSoftObjectPtr<UAnimMontage> GrenadeThrowMontage;

	// 발사 속도 상한(cm/s). B_Grenade의 MaxSpeed(2550)보다 작아야 한다.
	UPROPERTY(config, EditAnywhere, Category="Grenade", meta=(ClampMin="100.0", ClampMax="2550.0"))
	float GrenadeMaxSpeed = 2500.f;

	// 신관 시간(초). B_Grenade의 TimeBeforeExplode와 같아야 한다(값을 바꾸는 설정이 아니라 계산용).
	UPROPERTY(config, EditAnywhere, Category="Grenade", meta=(ClampMin="0.1"))
	float GrenadeFuseSeconds = 2.f;

	// 신관이 끝나기 이만큼 전에는 목표에 닿아야 한다(초).
	UPROPERTY(config, EditAnywhere, Category="Grenade", meta=(ClampMin="0.0"))
	float GrenadeFuseMarginSeconds = 0.2f;

	// 이보다 가까운 목표에는 던지지 않는다(cm, 이유 TooClose). B_Grenade의 폭발 반경 450에 튕김 여유를 더한 값.
	UPROPERTY(config, EditAnywhere, Category="Grenade", meta=(ClampMin="0.0"))
	float GrenadeMinDistance = 600.f;

	// 멀거나 길이 막혀 던질 수 없으면 이 시간(초) 동안 대상에게 다가가며 다시 잰다(M3.15). 0이면 다가가지 않고 바로 실패한다.
	UPROPERTY(config, EditAnywhere, Category="Grenade", meta=(ClampMin="0.0"))
	float GrenadeApproachSeconds = 8.f;

	// 음성 입력(M3.13) ------------------------------------------------------
	// 누르고 있는 동안만 녹음하는 키. None이면 음성 입력을 끈다.
	UPROPERTY(config, EditAnywhere, Category="Voice")
	FKey VoiceTalkKey = EKeys::V;

	// 이 PC에서 도는 whisper-server 주소. 이 PC가 아닌 주소는 AgentWingman.AllowCloud와 관계없이 거절한다.
	UPROPERTY(config, EditAnywhere, Category="Voice")
	FString VoiceServerUrl = TEXT("http://127.0.0.1:8178");

	// 인식 요청 제한 시간(초).
	UPROPERTY(config, EditAnywhere, Category="Voice", meta=(ClampMin="1.0"))
	float VoiceTimeoutSeconds = 5.f;

	// 녹음 길이(초). 짧으면 버리고, 길면 거기서 끊고 인식한다.
	UPROPERTY(config, EditAnywhere, Category="Voice", meta=(ClampMin="0.0"))
	float VoiceMinSeconds = 0.3f;

	UPROPERTY(config, EditAnywhere, Category="Voice", meta=(ClampMin="1.0", ClampMax="30.0"))
	float VoiceMaxSeconds = 10.f;

	// 사람 목소리 같은 소리가 합계 이만큼(ms)은 있어야 인식기로 보낸다. 0이면 검사하지 않는다.
	UPROPERTY(config, EditAnywhere, Category="Voice", meta=(ClampMin="0"))
	int32 VoiceMinVoicedMs = 100;

	// 인식 언어, 처리 길이(audio_ctx, 줄이면 빨라진다), 힌트 문장.
	UPROPERTY(config, EditAnywhere, Category="Voice")
	FString VoiceLanguage = TEXT("ko");

	UPROPERTY(config, EditAnywhere, Category="Voice", meta=(ClampMin="0", ClampMax="1500"))
	int32 VoiceAudioContext = 768;

	UPROPERTY(config, EditAnywhere, Category="Voice")
	FString VoicePrompt;

	// 인식한 글이 말한 길이에 비해 너무 길면(글자당 이 시간(ms)보다 짧으면) VoiceShortPrompt로 한 번 더 인식한다. 0이면 하지 않는다.
	UPROPERTY(config, EditAnywhere, Category="Voice", meta=(ClampMin="0"))
	int32 VoiceMinMsPerSyllable = 85;

	// 다시 인식할 때 쓰는 힌트. 짧은 규칙 명령만 적는다.
	UPROPERTY(config, EditAnywhere, Category="Voice")
	FString VoiceShortPrompt;

	// 규칙 명령이 아닌 음성은 이 낱말이 하나라도 있어야 LLM으로 보낸다. 두 글자 이상은 어절의 앞부분, 한 글자는 어절 전체와 비교한다.
	UPROPERTY(config, EditAnywhere, Category="Voice")
	TArray<FString> VoiceCommandWords;

	// 잡담(M3.14) ------------------------------------------------------------
	// 명령 낱말이 없는 음성을 잡담으로 LLM에 보낼지. 끄면 보내지 않고 "명령으로 알아듣지 못함"만 띄운다.
	UPROPERTY(config, EditAnywhere, Category="Chat")
	bool bChatEnabled = true;

	// 잡담 요청 사이의 최소 간격(초). 0이면 제한하지 않는다. 명령에는 걸리지 않는다.
	UPROPERTY(config, EditAnywhere, Category="Chat", meta=(ClampMin="0.0"))
	float ChatMinIntervalSeconds = 0.f;

	// 잡담 대답의 최대 글자 수. 넘으면 문장 끝에서 자른다. 0이면 자르지 않는다(소리는 80자까지).
	UPROPERTY(config, EditAnywhere, Category="Chat", meta=(ClampMin="0"))
	int32 ChatMaxReplyChars = 80;

	// 잡담 요청에 함께 보낼 최근 대화 수(주고받은 한 번이 1). 0이면 기억하지 않는다. 명령에는 넣지 않는다.
	UPROPERTY(config, EditAnywhere, Category="Chat", meta=(ClampMin="0"))
	int32 ChatMemoryTurns = 3;

	// 잡담용 지시 끝에 붙일 말(영문). 주제나 말투를 좁힐 때 쓴다.
	UPROPERTY(config, EditAnywhere, Category="Chat")
	FString ChatExtraPrompt;

	// 인식기가 잡음에서 자주 지어내는 문장. 들어 있으면 잡담으로 보내지 않는다.
	UPROPERTY(config, EditAnywhere, Category="Chat")
	TArray<FString> ChatIgnorePhrases;

	// 동료 음성 대답(M3.14) --------------------------------------------------
	// 대답을 소리 내어 말할지. 합성 서버가 꺼져 있으면 켜 두어도 글만 나온다.
	UPROPERTY(config, EditAnywhere, Category="ReplyVoice")
	bool bReplyVoiceEnabled = true;

	// 이 PC에서 도는 합성 서버 주소. 이 PC가 아닌 주소는 AgentWingman.AllowCloud와 관계없이 거절한다.
	UPROPERTY(config, EditAnywhere, Category="ReplyVoice")
	FString ReplyVoiceServerUrl = TEXT("http://127.0.0.1:8179");

	// 합성 요청 제한 시간(초). 넘으면 그 대답은 말하지 않는다.
	UPROPERTY(config, EditAnywhere, Category="ReplyVoice", meta=(ClampMin="1.0"))
	float ReplyVoiceTimeoutSeconds = 3.f;

	UPROPERTY(config, EditAnywhere, Category="ReplyVoice", meta=(ClampMin="0.0"))
	float ReplyVoiceVolume = 1.f;

	// 말소리가 따를 사운드 클래스(게임의 음성 볼륨 설정). 읽기만 한다.
	UPROPERTY(config, EditAnywhere, Category="ReplyVoice")
	TSoftObjectPtr<USoundClass> ReplyVoiceSoundClass;
};

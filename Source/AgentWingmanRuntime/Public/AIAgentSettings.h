// AgentWingman 설정.
// config=AgentWingman(defaultconfig 없음): 설정 창이 Lyra Config/Default*.ini를 저장하지 않게 한다.
// API 키 필드는 두지 않는다. 키는 프로필에 적은 환경 변수 이름으로만 읽는다.

#pragma once

#include "Engine/DeveloperSettings.h"
#include "AIAgentProviderTypes.h"
#include "AIAgentSettings.generated.h"

class AAIController;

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

	// 거점 액터 클래스(M2.2). ShooterCore B_ControlPointVolume(BP라 C++ include 불가). 값은 플러그인 ini.
	UPROPERTY(config, EditAnywhere, Category="WorldContext")
	TSoftClassPtr<AActor> ControlPointClass;

	// MoveToTarget 도착 반경(cm, M2.2). 액터 목표면 목표 충돌 반경이 더해진다(FAIMoveRequest 기본 동작).
	UPROPERTY(config, EditAnywhere, Category="Wingman", meta=(ClampMin="0.0"))
	float MoveAcceptanceRadius = 150.f;
};

// AgentWingman 런타임 모듈. 의존은 필요한 세션에서 추가한다.

using UnrealBuildTool;

public class AgentWingmanRuntime : ModuleRules
{
	public AgentWingmanRuntime(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(
			new string[]
			{
				"Core",
				"ModularGameplay",
			});

		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"CoreUObject",
				"Engine",
				"DeveloperSettings",
				"GameFeatures",
				// M1.1: 계획 스키마 생성(FJsonSchemaGenerator)과 응답 파싱
				"Json",
				"JsonUtilities",
				// M1.2: 공급자 HTTP 요청
				"HTTP",
				// M1.3: 녹화 고정 자료 경로(IPluginManager::FindPlugin)
				"Projects",
				// M2.1: 동료 컨트롤러(AAIController), 내비메시 재빌드, Lyra 경험·팀·게임 모드(다른 모듈에 공개된 클래스만)
				"AIModule",
				"NavigationSystem",
				"LyraGame",
				// M3.3: 수류탄 어빌리티(UGA_AgentGrenade)
				"GameplayAbilities",
				"GameplayTags",
				// M3.7: 동료 상태 표시(C++ 위젯)
				"UMG",
				"Slate",
				"SlateCore",
				// M3.13: 음성 입력(마이크 장치 인터페이스, 말하기 키)
				"AudioCaptureCore",
				// M3.14: 음성 대답(USoundWaveProcedural 자식이 쓰는 인터페이스)
				"AudioExtensions",
				"InputCore",
			});
	}
}

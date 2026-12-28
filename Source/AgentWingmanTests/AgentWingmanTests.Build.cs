// AgentWingman 에디터 전용 테스트 모듈(PIE 자동화). .uplugin에서 Editor 타입이라 게임 빌드에 들어가지 않는다.
// 런타임 모듈은 링크하지 않는다: 사용자와 같은 콘솔 명령을 넣고 로그와 엔진 상태로 판정한다.

using UnrealBuildTool;

public class AgentWingmanTests : ModuleRules
{
	public AgentWingmanTests(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"Core",
				"CoreUObject",
				"Engine",
				"AIModule",
				"NavigationSystem",
				"DeveloperSettings",
				// PIE 자동화 명령(FEditorLoadMap, FStartPIEForAutomationCommand)
				"UnrealEd",
				// ULyraDeveloperSettings(경험·봇 수 지정)
				"LyraGame",
				// 교전 시험에서 적을 피해 면역으로 만들 때
				"GameplayAbilities",
				"GameplayTags",
				// 상태 위젯의 글자 확인(M3.7)
				"UMG",
				"Slate",
				"SlateCore",
				// 음성 입력(M3.13): 가짜 인식 서버와 키 입력
				"ApplicationCore",
				"HTTPServer",
				"InputCore",
			});
	}
}

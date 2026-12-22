// M2.1 자동화 테스트: AgentWingman.Spawn.*
// 스폰·팀·내비메시 재빌드는 월드가 필요해 PIE로 확인한다. 여기서는 설정 값만 본다.

#include "AIAgentSettings.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentSpawnControllerClassConfiguredTest, "AgentWingman.Spawn.ControllerClassConfigured",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentSpawnControllerClassConfiguredTest::RunTest(const FString& Parameters)
{
	const UAIAgentSettings* Settings = GetDefault<UAIAgentSettings>();
	const FSoftObjectPath& Path = Settings->WingmanControllerClass.ToSoftObjectPath();

	// 플러그인 ini가 읽혀 경로가 채워졌는지, 플러그인 콘텐츠 안을 가리키는지(Lyra 원본 컨트롤러를 직접 쓰지 않게).
	TestFalse(TEXT("WingmanControllerClass is set"), Path.IsNull());
	TestTrue(TEXT("WingmanControllerClass is under /AgentWingman/"), Path.GetLongPackageName().StartsWith(TEXT("/AgentWingman/")));
	TestTrue(TEXT("WingmanControllerClass points to a generated class (_C)"), Path.GetAssetName().EndsWith(TEXT("_C")));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS

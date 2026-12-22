// AgentWingman 런타임 모듈 진입점.

#include "AgentWingmanRuntimeModule.h"
#include "AgentWingmanLog.h"
#include "Modules/ModuleManager.h"

void FAgentWingmanRuntimeModule::StartupModule()
{
	// M0 확인용: 모듈이 로드되면 한 줄 찍는다.
	UE_LOG(LogAgentWingman, Log, TEXT("AgentWingmanRuntime StartupModule"));
}

void FAgentWingmanRuntimeModule::ShutdownModule()
{
}

IMPLEMENT_MODULE(FAgentWingmanRuntimeModule, AgentWingmanRuntime)

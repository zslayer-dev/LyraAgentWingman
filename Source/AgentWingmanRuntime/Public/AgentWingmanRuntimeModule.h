// AgentWingman 런타임 모듈 진입점.

#pragma once

#include "Modules/ModuleInterface.h"

class FAgentWingmanRuntimeModule : public IModuleInterface
{
public:
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;
};

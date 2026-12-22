#include "AIAgentSettings.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(AIAgentSettings)

UAIAgentSettings::UAIAgentSettings()
{
}

FName UAIAgentSettings::GetCategoryName() const
{
	return TEXT("Plugins");
}

const FAIAgentProviderProfile* UAIAgentSettings::FindProfile(FName ProfileName) const
{
	return Profiles.FindByPredicate([ProfileName](const FAIAgentProviderProfile& Profile)
	{
		return Profile.Name == ProfileName;
	});
}

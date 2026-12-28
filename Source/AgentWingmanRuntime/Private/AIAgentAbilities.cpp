#include "AIAgentAbilities.h"

namespace AgentWingman::Abilities
{
	namespace AbilitiesPrivate
	{
		const FAbilityRule Rules[] =
		{
			// Id, bRequiresTarget, MaxSeconds, AimToleranceDegrees
			{ TEXT("Grenade"), true, 5.f, 5.f },
		};
	}

	const FAbilityRule* FindRule(const FString& AbilityId)
	{
		for (const FAbilityRule& Rule : AbilitiesPrivate::Rules)
		{
			if (AbilityId.Equals(Rule.Id, ESearchCase::CaseSensitive))
			{
				return &Rule;
			}
		}
		return nullptr;
	}
}

#include "pch.h"
#include "DamageSystem.h"
#include "Common/StringUtils.h"
#include "Components/ColliderComponent/ColliderComponent.h"
#include "Components/DamageDealerComponent.h"
#include "Components/FactionComponent.h"
#include "Components/HealthComponent.h"
#include "Components/SocketAttachmentComponent.h"
#include "Entities/Actor.h"
#include "Entities/ActorManager.h"
#include "Message/Messenger.h"


namespace HEIN
{
// Validates and applies combat damage from Trigger Hitboxes.
// This is intentionally decoupled from Solid Pushbox collision resolution.
// Damage validation checks for active invincibility frames (i-frames) 
// and block states before applying HP reductions.

void HEIN::DamageSystem::HandlTriggerHit(const HEIN::TriggerEventPayLoad& payLoad, HEIN::ActorManager& actorManager)
{
	HEIN::Actor* actorA = payLoad.actorA ? payLoad.actorA : (payLoad.triggerA ? payLoad.triggerA->GetOwner() : nullptr);
	HEIN::Actor* actorB = payLoad.actorB ? payLoad.actorB : (payLoad.triggerB ? payLoad.triggerB->GetOwner() : nullptr);

	if (actorA == nullptr || actorB == nullptr) return;

	auto ProcessHit = [&](HEIN::Actor* weaponActor, HEIN::DamageDealerComponent* dealer, const std::wstring& weaponColliderTag, HEIN::Actor* victimActor, HEIN::HealthComponent* victimHealth)
	{
		if (dealer == nullptr || victimHealth == nullptr) return;

		// When a DamageDealerComponent specifies a trigger collider tag, ignore overlaps from other colliders on the same actor
		const std::string& requiredTag = dealer->GetTriggerColliderTag();
		if (!requiredTag.empty())
		{
			if (weaponColliderTag != HEIN::StringUtils::ToWString(requiredTag))
			{
				return;
			}
		}

		ActorID attackerID = weaponActor->GetOwnerID();
		if (attackerID == INVALID_ACTOR_ID || attackerID == weaponActor->GetID())
		{
			attackerID = weaponActor->GetParentID();
		}
		if (attackerID == INVALID_ACTOR_ID)
		{
			if (auto* socketAttach = weaponActor->GetComponent<SocketAttachmentComponent>())
			{
				attackerID = socketAttach->GetSocketOwnerActorID();
			}
		}
		if (attackerID == INVALID_ACTOR_ID)
		{
			attackerID = weaponActor->GetID();
		}

		if (attackerID == victimActor->GetID()) return;

		// One Attack = One Time Damage: strictly ignore if this swing already registered a hit on this victim
		if (!dealer->IsActive() || victimHealth->IsInvincible() || dealer->HasHitActor(victimActor->GetID()))
		{
			return;
		}

		Actor* attacker = actorManager.GetActor(attackerID);
		if (!attacker) attacker = weaponActor;

		// Skip untargetable victims and prevent friendly fire between allied factions
		const FactionComponent* attackerFaction = attacker ? attacker->GetComponent<FactionComponent>() : nullptr;
		const FactionComponent* victimFaction = victimActor->GetComponent<FactionComponent>();
		if (victimFaction != nullptr && !victimFaction->IsTargetable())
		{
			return;
		}
		if (attackerFaction != nullptr && attackerFaction->GetHostileMask() != 0u && victimFaction != nullptr)
		{
			if (!attackerFaction->IsHostileTo(victimFaction))
			{
				return;
			}
		}

		// Immediately lock in this victim for the remainder of this swing
		dealer->RegisterHitActor(victimActor->GetID());
		dealer->SetLastContactPoint(payLoad.contactPoint);
		dealer->SetLastContactNormal(payLoad.contactNormal);

		float damage = dealer->GetDamageAmount();
		bool applyDamage = true;
		if (s_damageInterceptor)
		{
			applyDamage = s_damageInterceptor(attacker, victimActor, dealer, damage);
		}

		// Trigger Symmetric Hitstop (Hit Freeze) on both Attacker and Defender at the exact moment of impact
		int hitstopFrames = dealer->GetHitstopFrames();
		if (victimHealth->GetCurrentHealth() <= damage)
		{
			// Fatal blow: enhance impact freeze to at least 14 frames for dramatic killing blow
			hitstopFrames = std::max(hitstopFrames, 14);
		}
		if (hitstopFrames > 0)
		{
			if (attacker) attacker->TriggerHitstopFrames(hitstopFrames);
			victimActor->TriggerHitstopFrames(hitstopFrames);
		}

		if (applyDamage)
		{
			victimHealth->ApplyDamage(damage);
			Messenger::Dispatch(attackerID, Message::DAMAGE_DEALT);
			Messenger::Dispatch(victimActor->GetID(), Message::DAMAGE_RECEIVED);
		}
	};

	ProcessHit(actorA, actorA->GetComponent<HEIN::DamageDealerComponent>(), payLoad.colliderTagA, actorB, actorB->GetComponent<HEIN::HealthComponent>());
	ProcessHit(actorB, actorB->GetComponent<HEIN::DamageDealerComponent>(), payLoad.colliderTagB, actorA, actorA->GetComponent<HEIN::HealthComponent>());
}




} // namespace HEIN

#pragma once

#include "DebugingTools/IGizmoEditable.h"
#include "Entities/Actor.h"
#include "Entities/ActorManager.h"
#include "Framework/GameContext.h"

namespace HEIN
{
    /// @brief Resolve the HUD owner actor ID by walking up the parent chain.
    /// @param actor The current actor.
    /// @param actorManager The actor manager.
    /// @return The HUD owner actor ID or INVALID_ACTOR_ID if not found.
    inline ActorID ResolveHudOwnerActorID(const Actor* actor, ActorManager* actorManager)
    {
        if (!actor) return INVALID_ACTOR_ID;
        ActorID curID = actor->GetOwnerID() != INVALID_ACTOR_ID ? actor->GetOwnerID() : actor->GetID();
        if (actorManager == nullptr)
        {
            return (actor->GetOwnerID() != INVALID_ACTOR_ID)
                ? actor->GetOwnerID()
                : ((actor->GetParentID() != INVALID_ACTOR_ID) ? actor->GetParentID() : actor->GetID());
        }
        for (uint32_t depth = 0; depth < 16 && curID != INVALID_ACTOR_ID; ++depth)
        {
            const Actor* curActor = actorManager->GetActor(curID);
            if (!curActor) break;
            const ActorID parentID = curActor->GetParentID();
            if (parentID == INVALID_ACTOR_ID) break;
            curID = parentID;
        }
        return curID;
    }

    /// @brief Determine if the actor's HUD should be rendered based on the given mode and context.
    /// @param owner The owner actor.
    /// @param mode The HUD visibility mode.
    /// @param ctx The game context.
    /// @return True if the HUD should be rendered, false otherwise.
    inline bool ShouldRenderActorHUD(const Actor* owner, HudVisibilityMode mode, const GameContext& ctx)
    {
        if (owner == nullptr || !owner->IsActive()) return false;
        if (mode == HudVisibilityMode::Always) return true;
        if (ctx.isEditorMode && ctx.showAllCharacterHudsInEditor) return true;
        const ActorID hudOwnerID = ResolveHudOwnerActorID(owner, ctx.actorManager);
        const uint32_t targetViewerID = (ctx.isEditorMode && ctx.previewHudActorID != 0) ? ctx.previewHudActorID : ctx.activeViewerActorID;
        if (targetViewerID == 0) return true;
        return hudOwnerID == targetViewerID;
    }
}
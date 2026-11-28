#include "Runtime/Project/Internal/HIKARI_GameProjectAuthoringInternal.h"
#include "Scene/HIKARI_World.h"

namespace HIKARI {

bool GameProjectSdkAccess::VisitIndexedComponents(World& world, std::span<const ComponentTypeId> typeIds,
                                                  WorldComponentQueryCardinality cardinality,
                                                  WorldComponentQueryAnchor anchor, void* context,
                                                  IndexedComponentVisitorFn visitor) noexcept {
    const WorldComponentQueryPlan plan{typeIds, WorldComponentQueryMatch::All, cardinality, anchor,
                                       WorldComponentQueryOrder::AnchorAttachment};
    return world.VisitIndexedComponents(plan, context, visitor);
}

bool GameProjectSdkAccess::IsWorldClosing(const World& world) noexcept { return world.worldClosing_; }

} // namespace HIKARI

#include "Core/Text/HIKARI_Localization.h"
#include "Editor/Workspaces/ModelCollision/HIKARI_ModelCollisionPresentation.h"

#include <string>

namespace HIKARI::EDITOR::MODEL_COLLISION_PRESENTATION {

const char* ShapeTypeLabel(ASSETS::COLLISION::CollisionGeometryShapeType type) noexcept {
    switch (type) {
    case ASSETS::COLLISION::CollisionGeometryShapeType::Sphere:
        return TEXT::Localize("ui.sceneCreation.sphere").c_str();
    case ASSETS::COLLISION::CollisionGeometryShapeType::Capsule:
        return TEXT::Localize("ui.sceneCreation.capsule").c_str();
    case ASSETS::COLLISION::CollisionGeometryShapeType::ConvexHull:
        return TEXT::Localize("editor.ui.convex.hull.483fd1").c_str();
    case ASSETS::COLLISION::CollisionGeometryShapeType::TriangleMesh:
        return TEXT::Localize("editor.ui.static.mesh.cb0a46").c_str();
    case ASSETS::COLLISION::CollisionGeometryShapeType::Box:
    default: return TEXT::Localize("ui.sceneCreation.box").c_str();
    }
}

} // namespace HIKARI::EDITOR::MODEL_COLLISION_PRESENTATION

#pragma once

#include "Assets/Collision/HIKARI_ModelCollisionSetup.h"

namespace HIKARI::EDITOR::MODEL_COLLISION_PRESENTATION {

inline constexpr float kMinimumPreviewSize = 64.0f;

const char* ShapeTypeLabel(ASSETS::COLLISION::CollisionGeometryShapeType type) noexcept;

} // namespace HIKARI::EDITOR::MODEL_COLLISION_PRESENTATION

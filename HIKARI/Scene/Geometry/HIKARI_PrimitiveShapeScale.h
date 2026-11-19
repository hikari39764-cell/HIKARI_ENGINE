#pragma once

#include <algorithm>
#include <cmath>

#include "Core/Math/HIKARI_Math3D.h"

namespace HIKARI {

// 基本形（箱・球・カプセル）の寸法。
struct PrimitiveShapeExtent {
    MATH::Vec3 center{};
    MATH::Vec3 size{1.0f, 1.0f, 1.0f};
    float radius = 0.5f;
    float height = 1.0f;
};

// 基本形へ物体の拡縮を掛ける（中心と箱は軸ごと、球の半径は最大の軸、それ以外の半径は XZ の大きい方・高さは Y）。
// 物理の形と流体の障碍物が同じ規則で置く。回転は変えない。
inline PrimitiveShapeExtent ScalePrimitiveShape(const PrimitiveShapeExtent& shape, bool sphere,
                                                const MATH::Vec3& worldScale) noexcept {
    const MATH::Vec3 scale{std::abs(worldScale.x), std::abs(worldScale.y), std::abs(worldScale.z)};
    PrimitiveShapeExtent scaled = shape;
    scaled.center = {shape.center.x * scale.x, shape.center.y * scale.y, shape.center.z * scale.z};
    scaled.size = {shape.size.x * scale.x, shape.size.y * scale.y, shape.size.z * scale.z};
    const float radialScale = sphere ? (std::max)({scale.x, scale.y, scale.z}) : (std::max)(scale.x, scale.z);
    scaled.radius = shape.radius * radialScale;
    scaled.height = shape.height * scale.y;
    return scaled;
}

} // namespace HIKARI

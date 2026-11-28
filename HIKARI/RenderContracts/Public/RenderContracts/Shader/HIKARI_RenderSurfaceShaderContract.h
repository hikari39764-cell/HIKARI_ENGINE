#pragma once

#include <array>
#include <cstdint>

#include "Core/Math/HIKARI_Math3D.h"
#include "HIKARI/Project/RenderSurface.h"

namespace HIKARI::ASSETS::SHADER {

// 模块の面の着色器へ引擎が渡す常量（b3、RenderSurfaceConstants）の並び。HLSL 側は公开着色层
// HIKARI/Surface.hlsli の HIKARI_SURFACE_CONSTANTS_BEGIN / END が宣言する（引擎の三つの値の後に模块の値）。
// 両側の位置が合っていることは試験（HIKARI_ModuleShaderIncludeContracts）が DXC の反射で確かめる。
struct RenderSurfaceDrawConstants {
    MATH::Mat4 viewProjection{};
    MATH::Vec3 cameraPosition{};
    uint32_t pass = 0u;
    std::array<uint8_t, kRenderSurfaceMaximumConstantBytes> module{};
};

} // namespace HIKARI::ASSETS::SHADER

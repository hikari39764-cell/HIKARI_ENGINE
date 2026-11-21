#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "Core/HIKARI_AssetGuid.h"
#include "Render3D/Core/HIKARI_Material.h"
#include "Render3D/Material/Program/HIKARI_MaterialParameterProjection.h"
#include "Render3D/Material/Program/HIKARI_MaterialProgramRegistry.h"

namespace HIKARI {
class AssetRegistry;
}

namespace HIKARI::RENDER3D::MATERIAL {

struct MaterialProgramRuntimeData {
    std::vector<MATH::Vec4> parameters{};
    std::vector<RuntimeTextureSlot> resources{};
    std::shared_ptr<const MaterialParameterProjectionRecipe> parameterProjection{};
    uint32_t instanceFlags = 0u;
};

MaterialProgramRuntimeData BuildMaterialProgramRuntimeData(const MaterialProgramIR& program,
                                                           MaterialProgramResolutionKind resolutionKind,
                                                           const AssetRegistry& assetRegistry,
                                                           std::string_view debugName);

// 資源 resourceId を貼り図 texture に替えて読み、資源の塊のその資源の枠（応答ノードの枠と式の枠）を差し替える。
// 貼り図は debugName と資源 ID ごとに読んで覚えるので、同じ貼り図へ戻す時は読み直さない。資源が無ければ false。
bool ReplaceMaterialProgramResource(const MaterialProgramIR& program, std::string_view resourceId,
                                    const AssetGuid& texture, const AssetRegistry& assetRegistry,
                                    std::string_view debugName, std::vector<RuntimeTextureSlot>& inOutResources);

// Releases content-addressed generated Ramp textures through the renderer's
// deferred resource retirement path. The runtime program registry owns the
// matching reset boundary.
void ResetGeneratedMaterialRuntimeResources();

} // namespace HIKARI::RENDER3D::MATERIAL

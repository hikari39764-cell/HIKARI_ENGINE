#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "Core/HIKARI_AssetGuid.h"
#include "RenderContracts/Material/HIKARI_MaterialAssetData.h"
#include "RenderContracts/Model/HIKARI_ModelAssetTypes.h"
#include "RenderContracts/Model/HIKARI_ModelMaterialSlot.h"

namespace HIKARI {
class AssetRegistry;
struct MaterialAssetDescriptor;
struct ModelMaterialBindingAssetDescriptor;
} // namespace HIKARI

namespace HIKARI::ASSETS::MODELS {

struct ResolvedDefaultModelMaterialBinding {
    MaterialSlotId slotId{};
    uint32_t materialIndex = 0u;
    AssetGuid materialAssetGuid{};
    const MaterialAssetDescriptor* materialDescriptor = nullptr;
};

struct DefaultModelMaterialBindingResolution {
    const ModelMaterialBindingAssetDescriptor* bindingDescriptor = nullptr;
    std::vector<ResolvedDefaultModelMaterialBinding> bindings{};
    std::vector<std::string> diagnostics{};
    uint32_t matchingAssetCount = 0u;
};

// Resolves the model-level default layer only. Scene instance overrides
// are intentionally applied by the caller after this result.
DefaultModelMaterialBindingResolution ResolveDefaultModelMaterialBindings(
    const AssetRegistry& registry, const AssetGuid& modelAssetGuid,
    const std::vector<MaterialAsset>& importedMaterials);

// An explicit Material Set is exact-model-only. Without one, allowModelDefault
// selects the model's deterministic default binding asset.
DefaultModelMaterialBindingResolution ResolveModelMaterialBindings(const AssetRegistry& registry,
                                                                   const AssetGuid& modelAssetGuid,
                                                                   const AssetGuid& materialSetAssetGuid,
                                                                   const std::vector<MaterialAsset>& importedMaterials,
                                                                   bool allowModelDefault = true);

// 取り込みの拡張が付けた漫反射の応答を確かめる：節点は既製の漫反射の応答の節点（例 CharacterToon）、引数はその節点が
// 持つものだけ。節点が通らなければ outError（応答は使えない）、持たない引数は外して外した数を返す。
uint32_t NormalizeImportedMaterialResponse(MaterialResponse& response, std::string& outError);

// 応答の付いた取り込み材質を描く材質の図：取り込んだ係数の標準 PBR に応答の節点を足し、引数を入れる。貼り図は図に
// 入れず、実行時に模型の貼り図を継承する（材質を SetInheritModelTextures(true) で作る）。両面と透明の扱いは材質のまま。
// 応答が無ければ空。
std::optional<MaterialAssetData> BuildImportedResponseMaterial(const MaterialAsset& source);

} // namespace HIKARI::ASSETS::MODELS

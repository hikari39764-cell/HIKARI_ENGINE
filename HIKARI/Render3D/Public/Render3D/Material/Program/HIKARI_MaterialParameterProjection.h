#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "RenderContracts/Material/HIKARI_MaterialProgramFormat.h"

namespace HIKARI {
class Material;
}

namespace HIKARI::RENDER3D::MATERIAL {

struct MaterialProgramParameterValueOverride {
    uint32_t bindingIndex = kInvalidMaterialProgramRegister;
    MaterialValueData value{};
};

struct MaterialParameterProjectionBinding {
    uint32_t bindingIndex = kInvalidMaterialProgramRegister;
    std::string externalBindingId{};
    MaterialValueType type = MaterialValueType::Float1;
};

// Immutable, renderer-domain recipe: the material instance's own program
// (with its authored defaults) and its external-value bindings. Every
// program material with parameters keeps one so runtime parameter changes
// can rebuild its block. It intentionally contains no Runtime/Binding type;
// composition adapters supply typed overrides.
struct MaterialParameterProjectionRecipe {
    MaterialProgramIR program{};
    std::vector<MaterialParameterProjectionBinding> bindings{};
};

// Immutable cross-layer value snapshot. Runtime adapters translate their
// own typed stores into this Material-owned contract; Render3D never reads
// Runtime/Binding containers directly. sourceInstanceId prevents ABA when
// independent stores reuse the same local revision sequence.
struct MaterialExternalValueSnapshot {
    uint64_t sourceInstanceId = 0u;
    uint64_t revision = 0u;
    std::unordered_map<std::string, MaterialValueData> values{};
};

inline const MaterialValueData* FindMaterialParameterOverride(
    std::span<const MaterialProgramParameterValueOverride> overrides, uint32_t bindingIndex) noexcept {
    for (const MaterialProgramParameterValueOverride& overrideValue : overrides) {
        if (overrideValue.bindingIndex == bindingIndex) {
            return &overrideValue.value;
        }
    }
    return nullptr;
}

inline MATH::Vec4 MaterialValueToVector(const MaterialValueData& value) noexcept {
    if (value.type == MaterialValueType::Bool) {
        return {value.boolean ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
    }
    return value.numeric;
}

std::shared_ptr<const MaterialParameterProjectionRecipe> BuildMaterialParameterProjectionRecipe(
    const MaterialProgramIR& program);

// Rebuilds only the CPU-authored GPU parameter block. Texture/resource
// resolution is deliberately outside this path so rapidly changing game
// variables never recreate or rebind material resources.
bool BuildMaterialProgramParameterBlock(const MaterialProgramIR& program,
                                        std::span<const MaterialProgramParameterValueOverride> overrides,
                                        std::vector<MATH::Vec4>& outParameters, std::string& outError);

bool ApplyMaterialExternalValues(HIKARI::Material& material, const MaterialExternalValueSnapshot& snapshot,
                                 std::string& outError);

// 項目コードの実行時の変更：材質グラフの引数 ID（"parameter.xxx"）の値を変え、引数の塊を作り直す（版が進む）。
// 値は引数の型の成分だけ使う（Bool は x != 0）。外部値の束縛がある材質は、次の投影でその上に重ねる。
// 材質程序の引数を持たない材質・知らない ID は false と理由。
bool SetMaterialProgramParameter(HIKARI::Material& material, std::string_view parameterId, const MATH::Vec4& value,
                                 std::string& outError);

} // namespace HIKARI::RENDER3D::MATERIAL

#pragma once

// 試験用の模块の着色の類：HIKARI.CharacterKit の角色卡通（Runtime/HIKARI_CharacterToonShadingClass.cpp）と同じ登記
// （節点 CharacterToon、引数は応答区の槽 30〜37、資源 faceSdf は槽 3、FresnelRim の位 0、頂点の環境光、錨点）。
// 類の HLSL は編まないので、shaderSource は在りかの決まった絶対路径だけを渡す。進程の中で一度だけ登記する。
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <string>

#include "RenderContracts/Material/HIKARI_ShadingClassRegistry.h"

namespace HIKARI::TESTS {

inline constexpr const char* kContractShadingClassModule = "HIKARI.Contract.ShadingClass";
inline constexpr const char* kContractShadingClassNode = "CharacterToon";

inline const ShadingClassDescription& RegisterContractToonShadingClass() {
    static const bool registered = [] {
        ShadingClassDescription description{};
        description.moduleId = kContractShadingClassModule;
        description.nodeType = kContractShadingClassNode;
        description.displayName = "Character Toon";
        description.summary = "Contract character toon diffuse response.";
        description.shaderSource = std::filesystem::temp_directory_path() / "HIKARI_ContractToonShadingClass.hlsl";
        description.version = "contract-1";
        description.vertexAmbient = true;
        description.anchor = true;
        using Type = MaterialValueType;
        const auto add = [&](const char* pin, const char* id, const char* name, Type type, MATH::Vec4 value,
                             uint32_t slot, uint32_t component) {
            description.parameters.push_back({pin, id, name, type, value, slot, component});
        };
        add("Threshold", "parameter.toonThreshold", "Threshold", Type::Float1, {0.30f, 0, 0, 0}, 30u, 3u);
        add("Softness", "parameter.toonSoftness", "Softness", Type::Float1, {0.025f, 0, 0, 0}, 31u, 3u);
        add("LitColor", "parameter.toonLitColor", "Lit Color", Type::Float3, {1.0f, 0.97f, 0.98f, 0}, 31u, 0u);
        add("ShadowColor", "parameter.toonShadowColor", "Shadow Color", Type::Float3, {0.50f, 0.47f, 0.74f, 0}, 30u,
            0u);
        add("FillColor", "parameter.toonFillColor", "Fill Color", Type::Float3, {1, 1, 1, 0}, 32u, 0u);
        add("FillStrength", "parameter.toonFillStrength", "Fill Strength", Type::Float1, {1, 0, 0, 0}, 32u, 3u);
        add("FillFlatness", "parameter.toonFillFlatness", "Fill Flatness", Type::Float1, {1, 0, 0, 0}, 36u, 3u);
        add("RimColor", "parameter.toonRimColor", "Rim Color", Type::Float3, {1.0f, 0.45f, 0.82f, 0}, 33u, 0u);
        add("RimStrength", "parameter.toonRimStrength", "Rim Strength", Type::Float1, {0.9f, 0, 0, 0}, 33u, 3u);
        add("RimWidth", "parameter.toonRimWidth", "Rim Width", Type::Float1, {0.55f, 0, 0, 0}, 34u, 3u);
        add("RimSoftness", "parameter.toonRimSoftness", "Rim Softness", Type::Float1, {0.04f, 0, 0, 0}, 35u, 0u);
        add("RimDirection", "parameter.toonRimDirection", "Rim Direction", Type::Float3, {0.8f, 0.4f, -0.45f, 0}, 34u,
            0u);
        add("RimFacingBlend", "parameter.toonRimFacingBlend", "Rim Facing Blend", Type::Float1, {0.35f, 0, 0, 0}, 35u,
            1u);
        add("ReceiveShadow", "parameter.toonReceiveShadow", "Receive Shadow", Type::Float1, {1, 0, 0, 0}, 35u, 2u);
        add("FaceSphere", "parameter.toonFaceSphere", "Face Sphere Normal", Type::Float1, {0, 0, 0, 0}, 35u, 3u);
        add("FaceCenter", "parameter.toonFaceCenter", "Face Center (bind pose)", Type::Float3, {0, 0, 0, 0}, 36u, 0u);
        add("FaceSdf", "parameter.toonFaceSdf", "Face SDF", Type::Float1, {0, 0, 0, 0}, 37u, 0u);
        add("FaceSdfSoftness", "parameter.toonFaceSdfSoftness", "Face SDF Softness", Type::Float1, {0.02f, 0, 0, 0},
            37u, 1u);
        add("FaceSdfOffset", "parameter.toonFaceSdfOffset", "Face SDF Offset", Type::Float1, {0, 0, 0, 0}, 37u, 2u);
        add("FaceSdfFlipU", "parameter.toonFaceSdfFlipU", "Face SDF Flip U", Type::Float1, {0, 0, 0, 0}, 37u, 3u);
        description.resources.push_back({"resource.faceSdf", "Face SDF", MaterialResourceType::Texture2D,
                                         MaterialResourceSemantic::Custom, 3u, false});
        description.features.push_back({MaterialProgramCapability::FresnelRim, 0u});
        std::string error{};
        if (!RegisterShadingClass(std::move(description), error)) {
            std::fprintf(stderr, "contract shading class was not registered: %s\n", error.c_str());
            assert(false);
        }
        return true;
    }();
    (void)registered;
    return *FindShadingClass();
}

} // namespace HIKARI::TESTS

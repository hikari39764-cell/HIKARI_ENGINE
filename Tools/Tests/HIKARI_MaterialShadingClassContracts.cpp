#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "Render3D/Material/HIKARI_GpuMaterialProgramBlockStore.h"
#include "Render3D/Material/HIKARI_GpuMaterialTypes.h"
#include "Render3D/Material/Program/HIKARI_MaterialProgramRuntimeDataBuilder.h"

// 材質 program から GPU の印の組（実例の印・着色の類・類の位）への写しと、program 0 が標準の類で描かれること。
namespace {
using namespace HIKARI;
using namespace HIKARI::RENDER3D::MATERIAL;
namespace FLAG = GPU_MATERIAL_PROGRAM_FLAGS;
namespace CLASS = GPU_MATERIAL_SHADING_CLASS;
namespace FEATURE = STYLIZED_SHADING_FEATURES;

void Require(bool value, const std::string& message) {
    if (!value)
        throw std::runtime_error(message);
}

MaterialProgramIR Program(std::initializer_list<MaterialProgramCapability> capabilities) {
    MaterialProgramIR program;
    for (MaterialProgramCapability capability : capabilities)
        program.capabilities |= MaterialCapabilityBit(capability);
    return program;
}

void ProgramFlagContracts() {
    MaterialProgramIR pbr = Program({MaterialProgramCapability::StandardPbr});
    pbr.surface.doubleSided = true;
    GpuMaterialProgramFlags flags = BuildMaterialProgramFlags(pbr);
    Require(flags.shadingClass == CLASS::Standard && flags.shadingFeatures == 0u && flags.instance == FLAG::DoubleSided,
            "PbrSurface alone must be the Standard class with only instance flags");

    MaterialProgramResourceBinding control;
    control.resourceId = "hairControl";
    control.semantic = MaterialResourceSemantic::HairControl;
    pbr.resources.push_back(control);
    flags = BuildMaterialProgramFlags(pbr);
    Require(flags.shadingClass == CLASS::Standard && flags.shadingFeatures == 0u,
            "A control map is a response input and must not switch the class");

    flags = BuildMaterialProgramFlags(
        Program({MaterialProgramCapability::StandardPbr, MaterialProgramCapability::RampDiffuse}));
    Require(flags.shadingClass == CLASS::Stylized && flags.shadingFeatures == FEATURE::RampDiffuse,
            "A lighting response capability must select the Stylized class");

    flags = BuildMaterialProgramFlags(Program({MaterialProgramCapability::FaceSdf}));
    Require(flags.shadingClass == CLASS::Stylized && flags.shadingFeatures == FEATURE::FaceSdf &&
                flags.instance == FLAG::RoleFace,
            "Face SDF must carry the class feature and the screen-space face role");

    flags = BuildMaterialProgramFlags(Program({MaterialProgramCapability::AnisotropicHair}));
    Require(flags.shadingFeatures == FEATURE::AnisotropicHair && flags.instance == FLAG::RoleHair,
            "Anisotropic hair must carry the class feature and the screen-space hair role");

    // 角色卡通は模块の着色の類：錨点（頭の中心）と頂点の環境光を使い、FresnelRim は類の位になる。
    flags = BuildMaterialProgramFlags(
        Program({MaterialProgramCapability::StandardPbr, MaterialProgramCapability::CharacterToon,
                 MaterialProgramCapability::FresnelRim}));
    Require(flags.shadingClass == CLASS::Module &&
                flags.shadingFeatures == CHARACTER_TOON_SHADING_FEATURES::FresnelRim &&
                flags.instance == (FLAG::ShadingAnchor | FLAG::VertexAmbient),
            "Character toon must be the module shading class with its anchor and vertex ambient");
    flags = BuildMaterialProgramFlags(
        Program({MaterialProgramCapability::StandardPbr, MaterialProgramCapability::CharacterToon}));
    Require(flags.shadingClass == CLASS::Module && flags.shadingFeatures == 0u,
            "Character toon without Fresnel Rim has no class features");

    // PbrSurface も応答も無い program は風格化の経路の既定の応答で描く（類を分ける前と同じ）。
    flags = BuildMaterialProgramFlags(Program({}));
    Require(flags.shadingClass == CLASS::Stylized && flags.shadingFeatures == 0u,
            "A program without PbrSurface keeps the stylized default response");

    // 残像（位 20）は画面の役割・描画機能の要求と重ならない（以前は後処理の分類が位 20 を目の役割と読んでいた）。
    constexpr uint32_t screenBits = FLAG::RoleFace | FLAG::RoleHair | FLAG::RenderFeatureGeometryOutline |
                                    FLAG::RenderFeatureScreenOutline | FLAG::RenderFeatureVisibilityOverlay |
                                    FLAG::RenderFeatureFaceHairShadow | FLAG::EditorSelectionOutline;
    static_assert((FLAG::Afterimage & screenBits) == 0u);
}

void ProgramZeroContracts() {
    GpuMaterialProgramBlockStore store;
    Require(store.Initialize(4u, 2u), "Program block store initialization failed");
    const GpuMaterialProgramFlags toon{FLAG::DoubleSided, CLASS::Stylized, FEATURE::RampDiffuse};
    GpuMaterialProgramBinding binding;
    Require(store.Update(1u, kStandardPbrMaterialProgramId, {}, {}, toon, binding), "Program 0 update failed");
    Require(binding.materialProgramIndex == kStandardPbrMaterialProgramIndex &&
                binding.flags.shadingClass == CLASS::Standard && binding.flags.shadingFeatures == 0u &&
                binding.flags.instance == FLAG::DoubleSided,
            "A material drawn with program 0 must shade as the Standard class");

    const std::vector<MATH::Vec4> parameters(1u);
    Require(store.Update(2u, MaterialProgramId{7u}, parameters, {}, toon, binding), "Program block update failed");
    Require(binding.flags.shadingClass == CLASS::Stylized && binding.flags.shadingFeatures == FEATURE::RampDiffuse &&
                binding.flags.instance == (FLAG::DoubleSided | FLAG::UsesProgramBlock),
            "A program block must carry its class and features and mark the block");
}
} // namespace

int main() {
    try {
        ProgramFlagContracts();
        ProgramZeroContracts();
        std::cout << "PASS: material program flags, shading class selection and program 0 class\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}

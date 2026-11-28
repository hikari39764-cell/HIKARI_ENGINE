#include <array>
#include <cmath>
#include <filesystem>
#include <limits>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "HIKARI/Project/GameProjectModuleApi.h"
#include "HIKARI/Project/ShadingClass.h"
#include "Render3D/Material/HIKARI_GpuMaterialProgramBlockStore.h"
#include "Render3D/Material/HIKARI_GpuMaterialTypes.h"
#include "Render3D/Material/Program/HIKARI_MaterialProgramRuntimeDataBuilder.h"
#include "RenderContracts/Material/HIKARI_ShadingClassRegistry.h"
#include "Runtime/Project/Internal/HIKARI_GameProjectImportExtensions.h"

// 材質 program から GPU の印の組（実例の印・着色の類・類の位）への写しと、program 0 が標準の類で描かれること。
// 模块が SDK（HIKARI/Project/ShadingClass.h）で登記した着色の類が引擎の登記表に入り、類の印を決めること。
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

// 模块の RegisterImportExtensions を演じる：渡された desc を SDK の入口で登記する。
const GameProjectShadingClassDesc* gModuleDesc = nullptr;
bool gModuleResult = false;
bool ModuleRegisterImportExtensions(void*, ImportExtensionCatalog* catalog) noexcept {
    gModuleResult = RegisterShadingClass(*catalog, *gModuleDesc);
    return gModuleResult;
}

bool RegisterThroughSdk(const char* moduleId, const GameProjectShadingClassDesc& desc) {
    RUNTIME::GameProjectModuleApi api{};
    api.registerImportExtensions = &ModuleRegisterImportExtensions;
    gModuleDesc = &desc;
    gModuleResult = false;
    (void)PROJECT::INTERNAL::RegisterGameProjectImportExtensions(api, nullptr, moduleId);
    return gModuleResult;
}

void SdkRegistrationContracts() {
    using Type = GameProjectShadingValueType;
    const std::array<GameProjectShadingClassParameter, 3u> parameters{{
        {"Threshold", "parameter.toonThreshold", "Threshold", Type::Float1, {0.30f, 0, 0, 0}, 30u, 3u},
        {"ShadowColor", "parameter.toonShadowColor", "Shadow Color", Type::Float3, {0.5f, 0.47f, 0.74f, 0}, 30u, 0u},
        {"FaceCenter", "parameter.toonFaceCenter", "Face Center", Type::Float3, {0, 0, 0, 0}, 36u, 0u},
    }};
    const std::array<GameProjectShadingClassResource, 2u> resources{{
        {"resource.faceSdf", "Face SDF", GameProjectShadingTextureEncoding::Linear, 3u},
        {"resource.matCap", "MatCap", GameProjectShadingTextureEncoding::Srgb, 2u},
    }};
    const std::array<GameProjectShadingClassFeature, 1u> features{{
        {GameProjectShadingClassEngineNode::FresnelRim, 0u},
    }};
    const std::u8string shader =
        (std::filesystem::temp_directory_path() / "HIKARI_ContractSdkShadingClass.hlsl").u8string();
    GameProjectShadingClassDesc desc{};
    desc.nodeType = "CharacterToon";
    desc.displayName = "Character Toon";
    desc.summary = "Contract toon response.";
    desc.shaderPathUtf8 = std::string_view(reinterpret_cast<const char*>(shader.data()), shader.size());
    desc.classVersion = "1";
    desc.parameters = parameters.data();
    desc.parameterCount = static_cast<uint32_t>(parameters.size());
    desc.resources = resources.data();
    desc.resourceCount = static_cast<uint32_t>(resources.size());
    desc.features = features.data();
    desc.featureCount = static_cast<uint32_t>(features.size());
    desc.vertexAmbient = 1u;
    desc.anchor = 1u;
    desc.screenLayers = 1u;
    desc.overlay = 1u;
    desc.outline = 1u;
    Require(RegisterThroughSdk("HIKARI.Contract.Sdk", desc), "A well-formed SDK shading class must register");
    const auto registered = FindShadingClass();
    Require(registered && registered->moduleId == "HIKARI.Contract.Sdk" && registered->nodeType == "CharacterToon" &&
                registered->version == "1" && registered->vertexAmbient && registered->anchor &&
                registered->screenLayers && registered->overlay && registered->outline &&
                registered->shaderSource.is_absolute(),
            "The SDK description must reach the engine registry with the module id");
    Require(registered->parameters.size() == 3u && registered->parameters[1].type == MaterialValueType::Float3 &&
                registered->parameters[1].slot == 30u && registered->parameters[0].component == 3u &&
                registered->parameters[0].defaultValue.x == 0.30f,
            "SDK parameters must keep their type, slot, component and default");
    Require(registered->resources.size() == 2u && !registered->resources[0].srgb && registered->resources[1].srgb &&
                registered->resources[0].semantic == MaterialResourceSemantic::Custom &&
                registered->resources[0].type == MaterialResourceType::Texture2D,
            "SDK resources are 2D textures read with their registered encoding");
    Require(registered->features.size() == 1u &&
                registered->features[0].capability == MaterialProgramCapability::FresnelRim,
            "SDK engine-node features must map to engine capabilities");
    const MaterialNodeDefinition* node = FindMaterialNodeDefinition(std::string_view("CharacterToon"));
    Require(node != nullptr && node->kind == MaterialNodeKind::ModuleShading && node->inputs.size() == 3u,
            "The registered class must be a material node with one pin per parameter");

    // 断る形：別の模块、引擎の予約の槽、知らない型、数だけある配列。断っても今の類は残る。
    Require(!RegisterThroughSdk("HIKARI.Contract.Other", desc), "A second module must not replace the class");
    auto reserved = parameters;
    reserved[0].slot = 10u;
    GameProjectShadingClassDesc bad = desc;
    bad.parameters = reserved.data();
    Require(!RegisterThroughSdk("HIKARI.Contract.Sdk", bad), "Engine-reserved slots must be rejected");
    auto unknown = parameters;
    unknown[0].type = static_cast<Type>(7u);
    bad.parameters = unknown.data();
    Require(!RegisterThroughSdk("HIKARI.Contract.Sdk", bad), "Unknown value types must be rejected");
    bad = desc;
    bad.resources = nullptr;
    Require(!RegisterThroughSdk("HIKARI.Contract.Sdk", bad), "A counted array without data must be rejected");
    bad = desc;
    bad.shaderPathUtf8 = "Shaders/Relative.hlsl";
    Require(!RegisterThroughSdk("HIKARI.Contract.Sdk", bad), "The class shader path must be absolute");
    // 成分の範囲の回絶（component + 成分の数が回って 0 になる）。
    auto wrapped = parameters;
    wrapped[0].component = 0xFFFFFFFFu;
    bad = desc;
    bad.parameters = wrapped.data();
    Require(!RegisterThroughSdk("HIKARI.Contract.Sdk", bad), "A component index past the slot must be rejected");
    // 保存して読み戻せない節点の名前。
    bad = desc;
    bad.nodeType = "Character Toon";
    Require(!RegisterThroughSdk("HIKARI.Contract.Sdk", bad), "Node types must be valid material node type ids");
    // 類が受ける FresnelRim の槽（6、7）と、引擎が置く資源の槽（4 遮罩、7 髪の影）。
    auto fresnelSlot = parameters;
    fresnelSlot[0].slot = 7u;
    bad = desc;
    bad.parameters = fresnelSlot.data();
    Require(!RegisterThroughSdk("HIKARI.Contract.Sdk", bad), "Slots of accepted engine nodes must be rejected");
    auto maskSlot = resources;
    maskSlot[1].slot = 4u;
    bad = desc;
    bad.resources = maskSlot.data();
    Require(!RegisterThroughSdk("HIKARI.Contract.Sdk", bad), "Engine-placed resource slots must be rejected");
    auto duplicateResource = resources;
    duplicateResource[1].resourceId = "resource.FaceSdf";
    bad = desc;
    bad.resources = duplicateResource.data();
    Require(!RegisterThroughSdk("HIKARI.Contract.Sdk", bad), "Duplicate resource ids must be rejected");
    Require(FindShadingClass() == registered, "Rejected registrations must keep the current class");

    // 同じ模块の登記し直しは置き換える（版が進む）。
    GameProjectShadingClassDesc next = desc;
    next.classVersion = "2";
    Require(RegisterThroughSdk("HIKARI.Contract.Sdk", next) && FindShadingClass()->version == "2",
            "The same module must be able to re-register its class");
    // outline は version 2 からの欄（構造体の末尾の詰め物）：version 1 の記述では立っていても読まない。
    {
        GameProjectShadingClassDesc legacy = next;
        legacy.version = 1u;
        Require(RegisterThroughSdk("HIKARI.Contract.Sdk", legacy) && !FindShadingClass()->outline &&
                    FindShadingClass()->overlay,
                "A version-1 description must not read the outline flag from its tail padding");
        Require(RegisterThroughSdk("HIKARI.Contract.Sdk", next) && FindShadingClass()->outline,
                "Re-registering the version-2 description restores the outline flag");
    }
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

    // 模块の着色の類（上で SDK から登記した類）：錨点と頂点の環境光は類の登記から、FresnelRim は類が決めた位になる。
    flags = BuildMaterialProgramFlags(
        Program({MaterialProgramCapability::StandardPbr, MaterialProgramCapability::ModuleShading,
                 MaterialProgramCapability::FresnelRim}));
    Require(flags.shadingClass == CLASS::Module && flags.shadingFeatures == (1u << 0u) &&
                flags.instance == (FLAG::ShadingAnchor | FLAG::VertexAmbient),
            "A module shading class must select the Module class with its anchor and vertex ambient");
    flags = BuildMaterialProgramFlags(
        Program({MaterialProgramCapability::StandardPbr, MaterialProgramCapability::ModuleShading}));
    Require(flags.shadingClass == CLASS::Module && flags.shadingFeatures == 0u,
            "A module shading class without its accepted engine nodes has no class features");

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
        SdkRegistrationContracts();
        ProgramFlagContracts();
        ProgramZeroContracts();
        // 模块を外すと類も外れる（別の模块の名前では外れない）。類の無い模块の着色の材質は回退で描く類のまま。
        UnregisterShadingClass("HIKARI.Contract.Other");
        Require(FindShadingClass() != nullptr, "Another module id must not unregister the class");
        // 既定値が有限でない引数を持つ類は登記できない（前の類のまま）。
        {
            ShadingClassDescription invalid = *FindShadingClass();
            invalid.parameters.front().defaultValue.x = std::numeric_limits<float>::quiet_NaN();
            std::string error;
            Require(!RegisterShadingClass(invalid, error) && !error.empty() &&
                        std::isfinite(FindShadingClass()->parameters.front().defaultValue.x),
                    "A class with a non-finite default value must be rejected");
        }
        UnregisterShadingClass("HIKARI.Contract.Sdk");
        Require(FindShadingClass() == nullptr &&
                    FindMaterialNodeDefinition(std::string_view("CharacterToon")) == nullptr,
                "Unloading the module must remove its class and node");
        const GpuMaterialProgramFlags orphan = BuildMaterialProgramFlags(
            Program({MaterialProgramCapability::StandardPbr, MaterialProgramCapability::ModuleShading}));
        Require(orphan.shadingClass == CLASS::Module && orphan.shadingFeatures == 0u && orphan.instance == 0u,
                "A module-shading program without a class keeps the Module class with no class flags");
        std::cout << "PASS: SDK shading class registration, material program flags, shading class selection and "
                     "program 0 class\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}

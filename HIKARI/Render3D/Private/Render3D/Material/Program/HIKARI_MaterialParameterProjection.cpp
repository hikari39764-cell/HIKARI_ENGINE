#include "Render3D/Material/Program/HIKARI_MaterialParameterProjection.h"

#include <algorithm>

#include "Render3D/Core/HIKARI_Material.h"
#include "Render3D/Material/HIKARI_GpuMaterialTypes.h"
#include "Render3D/Material/Program/HIKARI_MaterialExpressionProgram.h"
#include "Render3D/Material/Program/HIKARI_MaterialProgramStaticEvaluator.h"
#include "RenderContracts/Material/HIKARI_ShadingClassRegistry.h"

namespace HIKARI::RENDER3D::MATERIAL {
namespace {

std::vector<MATH::Vec4> BuildDefaultResponseParameters(const MaterialProgramIR& program) {
    std::vector<MATH::Vec4> values(kGpuMaterialProgramResponseSlotCount, MATH::Vec4{0.0f, 0.0f, 0.0f, 0.0f});
    values[0] = {0.50f, 0.08f, 0.72f, 1.0f};
    values[1] = {0.56f, 0.62f, 0.78f, 1.0f};
    values[2] = {0.82f, 0.86f, 0.94f, 1.0f};
    values[3] = {1.0f, 1.0f, 1.0f, 1.0f};
    values[4] = {0.10f, 0.025f, 1.0f, 64.0f};
    values[5] = {1.0f, 1.0f, 1.0f, 1.0f};
    values[6] = {0.55f, 0.68f, 1.0f, 1.0f};
    values[7] = {4.0f, 0.22f, 1.0f, 0.0f};
    values[8] = {1.0f, 1.0f, 1.0f, 1.0f};
    values[9] = {0.08f, 0.18f, -0.10f, 1.0f};
    values[10] = {0.04f, 0.0f, 0.65f, 0.0f};
    values[11] = {0.12f, 0.35f, 64.0f, 1.0f};
    values[12] = {0.25f, 0.35f, 0.65f, 0.25f};
    values[13] = {0.28f, 0.72f, 4.0f, 1.0f};
    values[14] = {0.18f, 0.0f, 0.0f, 0.0f};
    values[15] = {1.0f, 0.42f, 0.32f, 1.0f};
    values[16] = {0.5f, 0.0f, 0.5f, 1.0f};
    values[17] = {1.0f, 0.0f, 0.0f, 0.0f};
    values[18] = {0.0f, 0.0f, 1.0f, 0.0f};
    values[19] = {0.025f, 0.030f, 0.045f, 2.0f};
    // Multi-ramp layer weights. Zero keeps the legacy two-ramp path.
    values[20] = {0.0f, 0.0f, 0.0f, 0.0f};
    // Hair dual-lobe powers, secondary intensity, and flow strength.
    values[21] = {96.0f, 48.0f, 0.45f, 1.0f};
    // Analytic eye mask center.xy, radius, and edge softness.
    values[22] = {0.50f, 0.50f, 0.48f, 0.08f};
    // Eye layer mode, opacity, highlight threshold, and softness.
    values[23] = {0.0f, 1.0f, 0.02f, 0.04f};
    // Eye parallax scale, HDR highlight, iris lift, and caustic gain.
    values[24] = {0.10f, 2.0f, 0.18f, 0.25f};
    // MatCap view correction and eye spherical-normal blend.
    values[25] = {1.0f, 0.0f, 0.0f, 0.0f};
    // Eye caustic tint and band width.
    values[26] = {1.0f, 0.72f, 0.38f, 0.28f};
    // Cornea mode, travel, and weighted half-vector inputs.
    values[27] = {2.0f, 0.10f, 0.35f, 0.65f};
    // Cornea curvature, retained brightness, response, and edge fade.
    values[28] = {0.75f, 0.45f, 0.65f, 0.0f};
    // Cornea highlight sharpness and light-color influence.
    values[29] = {12.0f, 0.25f, 0.0f, 0.0f};
    // 模块の着色の類の材質だけ、類の引数の既定値（登記した槽と成分）を置く（他の材質は同じ槽を引擎の応答で使う）。
    const bool moduleShading =
        (program.capabilities & MaterialCapabilityBit(MaterialProgramCapability::ModuleShading)) != 0u;
    if (const auto shadingClass = moduleShading ? FindShadingClass() : nullptr) {
        for (const ShadingClassParameter& parameter : shadingClass->parameters) {
            MATH::Vec4& slot = values[parameter.slot];
            const float defaults[]{parameter.defaultValue.x, parameter.defaultValue.y, parameter.defaultValue.z,
                                   parameter.defaultValue.w};
            float* components[]{&slot.x, &slot.y, &slot.z, &slot.w};
            for (uint32_t component = 0u; component < GetMaterialValueComponentCount(parameter.type); ++component)
                *components[parameter.component + component] = defaults[component];
        }
    }
    return values;
}

} // namespace

std::shared_ptr<const MaterialParameterProjectionRecipe> BuildMaterialParameterProjectionRecipe(
    const MaterialProgramIR& program) {
    if (program.parameters.empty()) {
        return {};
    }
    auto recipe = std::make_shared<MaterialParameterProjectionRecipe>();
    for (uint32_t index = 0u; index < program.parameters.size(); ++index) {
        const MaterialProgramParameterBinding& parameter = program.parameters[index];
        if (!parameter.externalBindingId.empty()) {
            recipe->bindings.push_back({index, parameter.externalBindingId, parameter.type});
        }
    }
    recipe->program = program;
    return recipe;
}

bool BuildMaterialProgramParameterBlock(const MaterialProgramIR& program,
                                        std::span<const MaterialProgramParameterValueOverride> overrides,
                                        std::vector<MATH::Vec4>& outParameters, std::string& outError) {
    outError.clear();
    std::vector<MATH::Vec4> responseParameters = BuildDefaultResponseParameters(program);
    ApplyConnectedMaterialResponseParameters(program, responseParameters, overrides);

    MaterialExpressionRuntimeProgram expression{};
    if (!BuildMaterialExpressionRuntimeProgram(program, expression, outError, overrides)) {
        outParameters = std::move(responseParameters);
        return false;
    }
    if (!expression.active) {
        outParameters = std::move(responseParameters);
        return true;
    }
    if (expression.parameters.size() < responseParameters.size()) {
        outError = "material response head exceeds the expression parameter block";
        outParameters = std::move(responseParameters);
        return false;
    }
    std::copy(responseParameters.begin(), responseParameters.end(), expression.parameters.begin());
    if (expression.parameters.size() > kGpuMaterialProgramParameterSlotCount) {
        outError = "material parameter block exceeds the GPU slot budget";
        outParameters = std::move(responseParameters);
        return false;
    }
    outParameters = std::move(expression.parameters);
    return true;
}

namespace {

// 項目コードの実行時の上書きを、材質程序の引数の型の値にする。束縛表を先に引くので外部値より優先する。
std::vector<MaterialProgramParameterValueOverride> CollectRuntimeOverrides(const HIKARI::Material& material,
                                                                           const MaterialProgramIR& program) {
    std::vector<MaterialProgramParameterValueOverride> overrides{};
    for (const HIKARI::Material::ProgramParameterOverride& entry : material.GetMaterialProgramParameterOverrides()) {
        if (entry.bindingIndex >= program.parameters.size()) {
            continue;
        }
        MaterialValueData value{};
        value.type = program.parameters[entry.bindingIndex].type;
        value.numeric = entry.value;
        value.boolean = entry.value.x != 0.0f;
        overrides.push_back({entry.bindingIndex, value});
    }
    return overrides;
}

// 引数の塊と殻の設定を上書き込みで作る。
bool BuildOverriddenParameters(const MaterialProgramIR& program,
                               std::span<const MaterialProgramParameterValueOverride> overrides,
                               std::vector<MATH::Vec4>& outParameters, MaterialShellSettings& outShell,
                               std::string& outError) {
    if (!BuildMaterialProgramParameterBlock(program, overrides, outParameters, outError)) {
        return false;
    }
    return ResolveMaterialProgramShellSettings(program, outShell, outError, [&](uint32_t binding) {
        return FindMaterialParameterOverride(overrides, binding);
    });
}

} // namespace

bool SetMaterialProgramParameter(HIKARI::Material& material, std::string_view parameterId, const MATH::Vec4& value,
                                 std::string& outError) {
    outError.clear();
    const auto& recipe = material.GetMaterialParameterProjection();
    if (recipe == nullptr) {
        outError = "material has no program parameters";
        return false;
    }
    const std::vector<MaterialProgramParameterBinding>& parameters = recipe->program.parameters;
    auto found = std::find_if(parameters.begin(), parameters.end(),
                              [&](const MaterialProgramParameterBinding& p) { return p.parameterId == parameterId; });
    // 模块の着色の類の引数は、図が別名（大文字小文字と区切りの違う ID）で持っていても類の ID で変えられる。
    const auto shadingClass =
        found == parameters.end() &&
                (recipe->program.capabilities & MaterialCapabilityBit(MaterialProgramCapability::ModuleShading)) != 0u
            ? FindShadingClass()
            : nullptr;
    if (const ShadingClassParameter* wanted =
            shadingClass ? FindShadingClassParameter(*shadingClass, parameterId) : nullptr) {
        found = std::find_if(parameters.begin(), parameters.end(), [&](const MaterialProgramParameterBinding& p) {
            return FindShadingClassParameter(*shadingClass, p.parameterId) == wanted;
        });
    }
    if (found == parameters.end()) {
        outError = "unknown material parameter: " + std::string(parameterId);
        return false;
    }
    material.SetMaterialProgramParameterOverride(static_cast<uint32_t>(found - parameters.begin()), value);
    const std::vector<MaterialProgramParameterValueOverride> overrides =
        CollectRuntimeOverrides(material, recipe->program);
    std::vector<MATH::Vec4> block{};
    MaterialShellSettings shell{};
    if (!BuildOverriddenParameters(recipe->program, overrides, block, shell, outError)) {
        return false;
    }
    material.SetShellSettings(shell);
    // 塊を置くと投影済みの印が外れ、外部値の束縛がある材質は次の投影でこの上に重ね直す。
    material.SetMaterialProgramParameterBlock(std::move(block));
    return true;
}

bool ApplyMaterialExternalValues(HIKARI::Material& material, const MaterialExternalValueSnapshot& snapshot,
                                 std::string& outError) {
    outError.clear();
    if (!material.NeedsMaterialParameterProjection(snapshot.sourceInstanceId, snapshot.revision)) {
        return false;
    }
    const auto& recipe = material.GetMaterialParameterProjection();
    if (recipe == nullptr) {
        return false;
    }

    std::vector<MaterialProgramParameterValueOverride> overrides = CollectRuntimeOverrides(material, recipe->program);
    overrides.reserve(overrides.size() + recipe->bindings.size());
    for (const MaterialParameterProjectionBinding& binding : recipe->bindings) {
        const auto value = snapshot.values.find(binding.externalBindingId);
        if (value == snapshot.values.end() || value->second.type != binding.type) {
            continue;
        }
        overrides.push_back({binding.bindingIndex, value->second});
    }

    std::vector<MATH::Vec4> parameters{};
    MaterialShellSettings shell{};
    if (!BuildOverriddenParameters(recipe->program, overrides, parameters, shell, outError)) {
        return false;
    }
    material.SetShellSettings(shell);
    material.ApplyMaterialParameterProjection(std::move(parameters), snapshot.sourceInstanceId, snapshot.revision);
    return true;
}

} // namespace HIKARI::RENDER3D::MATERIAL

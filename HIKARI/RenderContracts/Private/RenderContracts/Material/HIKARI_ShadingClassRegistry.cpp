#include "RenderContracts/Material/HIKARI_ShadingClassRegistry.h"

#include <algorithm>
#include <array>
#include <mutex>
#include <shared_mutex>
#include <string_view>
#include <unordered_set>

#include "Core/Math/HIKARI_MathValidation.h"
#include "Core/Text/HIKARI_AsciiId.h"

namespace HIKARI {
namespace {

uint32_t ComponentCount(MaterialValueType type) noexcept {
    switch (type) {
    case MaterialValueType::Float1: return 1u;
    case MaterialValueType::Float2: return 2u;
    case MaterialValueType::Float3: return 3u;
    case MaterialValueType::Float4: return 4u;
    default: return 0u;
    }
}

// 引擎の描線（槽 19）と顔に落ちる髪の影（槽 10 の z、w）は類に依らず別の通路が読む。
constexpr std::array<uint32_t, 2u> kReservedSlots{10u, 19u};
// 類と同じ材質に置ける引擎の資源の槽：遮罩（4。類も読める）と顔に落ちる髪の影の見え方（7）。
constexpr std::array<uint32_t, 2u> kReservedResourceSlots{4u, 7u};

// 類が受ける引擎の節点が使う引数の槽（FresnelRim：6 色と強さ、7 Power・幅・光への揃え）。
bool IsFeatureSlot(const ShadingClassDescription& description, uint32_t slot) noexcept {
    for (const ShadingClassFeature& feature : description.features) {
        if (feature.capability == MaterialProgramCapability::FresnelRim && (slot == 6u || slot == 7u))
            return true;
    }
    return false;
}

// 材質の節点の安定名として保存・読み戻しできる名前（MaterialNodeTypeId::IsValid と同じ規則）。
bool IsValidNodeType(std::string_view name) { return MaterialNodeTypeId(name).IsValid(); }

// 登記した類と、それから作った節点の定義（針脚の文字列は類が持つ）。置き換えても古いものは進程の間残す
// （節点の定義を指す生のポインタを持つ者がいてもよい）。
struct RegisteredShadingClass {
    std::shared_ptr<const ShadingClassDescription> description;
    std::vector<MaterialNodePinDefinition> inputs;
    std::vector<std::string_view> parameterIds;
    std::vector<std::string_view> resourceIds;
    MaterialNodeDefinition definition{};
};

std::shared_mutex gMutex;
std::shared_ptr<const RegisteredShadingClass> gCurrent;
std::vector<std::shared_ptr<const RegisteredShadingClass>> gRetired;

bool Validate(const ShadingClassDescription& description, std::string& outError) {
    const auto fail = [&](std::string message) {
        outError = "shading class " + description.nodeType + ": " + std::move(message);
        return false;
    };
    if (description.moduleId.empty() || description.nodeType.empty() || description.displayName.empty() ||
        description.summary.empty())
        return fail("module id, node type, display name and summary are required");
    if (!IsValidNodeType(description.nodeType))
        return fail("node type must start with a letter and use only letters, digits and . _ - :");
    for (const MaterialNodeDefinition& builtin : GetMaterialNodeDefinitions()) {
        if (builtin.stableName == description.nodeType)
            return fail("node type collides with a built-in material node");
    }
    if (description.shaderSource.empty() || !description.shaderSource.is_absolute())
        return fail("shader source must be an absolute path");
    std::array<uint8_t, kShadingClassParameterSlotCount * 4u> used{};
    std::unordered_set<std::string> pins;
    std::unordered_set<std::string> ids;
    bool anchorParameter = false;
    for (const ShadingClassParameter& parameter : description.parameters) {
        const uint32_t count = ComponentCount(parameter.type);
        if (parameter.pin.empty() || parameter.displayName.empty() ||
            parameter.parameterId.rfind("parameter.", 0u) != 0u)
            return fail("parameter needs a pin, a display name and a parameter.* id");
        if (!pins.insert(parameter.pin).second || !ids.insert(TEXT::NormalizeAsciiId(parameter.parameterId)).second)
            return fail("duplicate parameter " + parameter.pin);
        if (count == 0u || parameter.slot >= kShadingClassParameterSlotCount || parameter.component >= 4u ||
            count > 4u - parameter.component)
            return fail("parameter " + parameter.pin + " does not fit its slot");
        if (!MATH::IsFinite(parameter.defaultValue))
            return fail("parameter " + parameter.pin + " needs a finite default value");
        for (const uint32_t reserved : kReservedSlots) {
            if (parameter.slot == reserved)
                return fail("parameter " + parameter.pin + " uses an engine-reserved slot");
        }
        if (IsFeatureSlot(description, parameter.slot))
            return fail("parameter " + parameter.pin + " uses a slot of an engine node the class accepts");
        for (uint32_t component = parameter.component; component < parameter.component + count; ++component) {
            if (used[parameter.slot * 4u + component]++ != 0u)
                return fail("parameter " + parameter.pin + " overlaps another parameter");
        }
        anchorParameter = anchorParameter || (parameter.slot == kShadingClassAnchorSlot && parameter.component == 0u &&
                                              parameter.type == MaterialValueType::Float3);
    }
    if (description.anchor && !anchorParameter)
        return fail("an anchor needs a Float3 parameter at slot 36");
    std::unordered_set<uint32_t> resourceSlots;
    std::unordered_set<std::string> resourceIds;
    for (const ShadingClassResource& resource : description.resources) {
        if (resource.resourceId.rfind("resource.", 0u) != 0u || resource.slot >= kShadingClassResourceSlotCount ||
            !resourceSlots.insert(resource.slot).second)
            return fail("resource " + resource.resourceId + " needs a resource.* id and a free slot below 10");
        if (!resourceIds.insert(TEXT::NormalizeAsciiId(resource.resourceId)).second)
            return fail("duplicate resource " + resource.resourceId);
        for (const uint32_t reserved : kReservedResourceSlots) {
            if (resource.slot == reserved)
                return fail("resource " + resource.resourceId + " uses an engine-reserved resource slot");
        }
    }
    std::unordered_set<uint32_t> featureBits;
    for (const ShadingClassFeature& feature : description.features) {
        if (feature.bit >= 32u || !featureBits.insert(feature.bit).second)
            return fail("feature bits must be below 32 and distinct");
    }
    return true;
}

} // namespace

bool RegisterShadingClass(ShadingClassDescription description, std::string& outError) {
    if (!Validate(description, outError))
        return false;
    // 節点の固定の部分（出力の針脚・行き先・意味の分類）は内置の表の占位を使う。
    const MaterialNodeDefinition& placeholder =
        GetMaterialNodeDefinitions()[static_cast<size_t>(MaterialNodeKind::ModuleShading)];
    auto registered = std::make_shared<RegisteredShadingClass>();
    auto owned = std::make_shared<ShadingClassDescription>(std::move(description));
    for (ShadingClassParameter& parameter : owned->parameters)
        parameter.normalizedParameterId = TEXT::NormalizeAsciiId(parameter.parameterId);
    registered->inputs.reserve(owned->parameters.size());
    for (const ShadingClassParameter& parameter : owned->parameters) {
        MaterialNodePinDefinition pin{};
        pin.id = parameter.pin;
        pin.fixedType = parameter.type;
        registered->inputs.push_back(pin);
        registered->parameterIds.push_back(parameter.parameterId);
    }
    for (const ShadingClassResource& resource : owned->resources)
        registered->resourceIds.push_back(resource.resourceId);
    registered->definition = placeholder;
    registered->definition.stableName = owned->nodeType;
    registered->definition.paletteVisible = true;
    registered->definition.inputs = registered->inputs;
    registered->definition.summary = owned->summary;
    registered->description = std::move(owned);

    std::unique_lock lock(gMutex);
    if (gCurrent && gCurrent->description->moduleId != registered->description->moduleId) {
        outError = "shading class " + registered->description->nodeType + ": module " +
                   gCurrent->description->moduleId + " already registered " + gCurrent->description->nodeType +
                   " (one shading class per process)";
        return false;
    }
    if (gCurrent)
        gRetired.push_back(gCurrent);
    gCurrent = std::move(registered);
    outError.clear();
    return true;
}

void UnregisterShadingClass(std::string_view moduleId) noexcept {
    std::unique_lock lock(gMutex);
    if (!gCurrent || gCurrent->description->moduleId != moduleId)
        return;
    try {
        gRetired.push_back(gCurrent);
    } catch (...) {
        // 残せなければ外さない（節点の定義を指す者がいるかもしれない）。
        return;
    }
    gCurrent.reset();
}

std::shared_ptr<const ShadingClassDescription> FindShadingClass() noexcept {
    std::shared_lock lock(gMutex);
    return gCurrent ? gCurrent->description : nullptr;
}

std::string ShadingClassIdentity(const ShadingClassDescription& shadingClass) {
    return shadingClass.nodeType + '@' + shadingClass.version + '@' + shadingClass.moduleId;
}

std::string_view ShadingClassIdentityNode(std::string_view identity) noexcept {
    return identity.substr(0u, identity.find('@'));
}

void AppendMissingShadingClassBindings(const ShadingClassDescription& shadingClass,
                                       std::vector<MaterialGraphParameterData>& parameters,
                                       std::vector<MaterialGraphResourceData>& resources) {
    const size_t authored = parameters.size();
    for (const ShadingClassParameter& parameter : shadingClass.parameters) {
        const bool present = std::any_of(parameters.begin(), parameters.begin() + authored, [&](const auto& existing) {
            return FindShadingClassParameter(shadingClass, existing.id) == &parameter;
        });
        if (present)
            continue;
        MaterialValueData value{};
        value.type = parameter.type;
        value.numeric = parameter.defaultValue;
        parameters.push_back(MaterialGraphParameterData{parameter.parameterId, parameter.displayName, value, true});
    }
    for (const ShadingClassResource& resource : shadingClass.resources) {
        if (std::any_of(resources.begin(), resources.end(),
                        [&](const auto& existing) { return existing.id == resource.resourceId; }))
            continue;
        MaterialGraphResourceData data{};
        data.id = resource.resourceId;
        data.displayName = resource.displayName;
        data.type = resource.type;
        data.semantic = resource.semantic;
        resources.push_back(std::move(data));
    }
}

const MaterialNodeDefinition* FindShadingClassNodeDefinition() noexcept {
    std::shared_lock lock(gMutex);
    return gCurrent ? &gCurrent->definition : nullptr;
}

std::span<const std::string_view> GetShadingClassParameterIds() noexcept {
    std::shared_lock lock(gMutex);
    return gCurrent ? std::span<const std::string_view>(gCurrent->parameterIds) : std::span<const std::string_view>{};
}

std::span<const std::string_view> GetShadingClassResourceIds() noexcept {
    std::shared_lock lock(gMutex);
    return gCurrent ? std::span<const std::string_view>(gCurrent->resourceIds) : std::span<const std::string_view>{};
}

const ShadingClassParameter* FindShadingClassParameter(const ShadingClassDescription& shadingClass,
                                                       std::string_view parameterId) {
    const std::string normalized = TEXT::NormalizeAsciiId(parameterId);
    for (const ShadingClassParameter& parameter : shadingClass.parameters) {
        if (parameter.normalizedParameterId == normalized)
            return &parameter;
    }
    return nullptr;
}

} // namespace HIKARI

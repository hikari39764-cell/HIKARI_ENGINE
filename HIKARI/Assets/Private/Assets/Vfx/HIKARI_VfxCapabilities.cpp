#include "Assets/Vfx/HIKARI_VfxCapabilities.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Assets/Formats/HIKARI_HvfxcFormat.h"
#include "Assets/Vfx/HIKARI_VfxBudgets.h"
#include "Assets/Vfx/HIKARI_VfxBuiltinTextureCatalog.h"
#include "Assets/Vfx/HIKARI_VfxEnumDescriptions.h"
#include "Assets/Vfx/HIKARI_VfxEnumNames.h"
#include "Assets/Vfx/HIKARI_VfxFieldLimits.h"
#include "Assets/Vfx/HIKARI_VfxGeometryPresetCatalog.h"
#include "Assets/Vfx/HIKARI_VfxPresetRegistry.h"
#include "Assets/Vfx/HIKARI_VfxProgram.h"
#include "Assets/Vfx/HIKARI_VfxPropertySchema.h"
#include "Assets/Vfx/HIKARI_VfxRenderShapeContract.h"
#include "Assets/Vfx/HIKARI_VfxValidation.h"
#include "Assets/Vfx/Serialization/HIKARI_VfxSourceJsonInternal.h"
#include "Core/Content/HIKARI_EngineContentContext.h"
#include "Core/Serialization/Json/HIKARI_JsonFile.h"
#include "Render3D/Material/HIKARI_GpuMaterialTypes.h"
#include "Render3D/Material/Program/HIKARI_MaterialExpressionProgram.h"

namespace HIKARI::VFX {
namespace {

using Json = nlohmann::json;
namespace INTERNAL = SERIALIZATION::INTERNAL;

// 約定の文（表にも目録にも無い事実）。ここが唯一の宣言で、他の場所に写さない。
struct Convention {
    std::string_view key;
    std::string_view text;
};
constexpr Convention kConventions[]{
    {"units",
     "Distances are metres, times are seconds, angles are degrees (rotationEulerDegrees, ring angles, cone angle), "
     "light is lumens (luminousFlux) with its range in metres."},
    {"coordinateSystem",
     "Right-handed, +Y up. A camera looks down -Z by default; a layer's local axes are X right, Y up and Z toward the "
     "viewer. Fixed-orientation shapes face along -(right x up), i.e. local -Z."},
    {"rotation",
     "rotationEulerDegrees are X, Y, Z Euler angles in degrees applied as standard right-handed rotations (positive "
     "turns counter-clockwise when looking down the axis toward the origin)."},
    {"uv",
     "UV origin is the top-left of a texture: U grows to the right and V grows downward. Flipbook frames are laid out "
     "row by row from the top-left cell."},
    {"colour",
     "Colours are linear RGBA floats; values above 1 are HDR. Colour textures are sRGB; textures read as data (mask, "
     "noise, detailNoise and flowMap slots) must be imported Linear, otherwise validation warns "
     "(Vfx.TextureColorSpace)."},
    {"time",
     "A layer is active from startDelay for activeDuration seconds (0 = until the asset ends). Curves, gradients and "
     "parameter tracks run over normalised time 0..1 across that window (particle curves: across each particle's "
     "lifetime)."},
    {"layerPose",
     "Shape, Group and Adjustment layers are posed by emitterTransform (static) together with the animated "
     "modules.position.value, modules.rotation.eulerDegrees and modules.scale.value, which run in the layer's own "
     "time; modules.scale.value is the size of the shape (the built-in presets animate it)."},
    {"effectsAndTextures",
     "A layer's material effects act on its colorTextureAssetGuid texture and the optional mask, noise, "
     "detailNoise and flowMap textures. Layers using materialMode CustomMaterial or CustomLit cannot carry effects."},
};

constexpr std::string_view kFormatRules[]{
    "A .hvfx file is JSON: the object written by the asset writer, saved with the .hvfx extension in the project's "
    "Assets folder. The editor imports it to a cooked HVFXC program.",
    "version must equal versions.vfxSourceVersion; name, durationSeconds, loop, inputs and emitters are required.",
    "Every stable id (layers, modules, effects, curve keys, colour stops, burst keys, special outputs, inputs, input "
    "links, parameter tracks) must be non-empty and unique across the whole asset.",
    "A field marked required must be present whenever its parent object is; an omitted optional field takes the "
    "listed default. Writing every field, as in the example, is always accepted.",
    "Layers refer to each other by id (parentEmitterId, matte.sourceLayerId, connectTarget.targetLayerId, "
    "spawn.eventSourceLayerId, inputLinks[].target.emitterId); the writer sorts layers by order then id.",
    "Enum fields take the exact names listed under enums (case-sensitive); material effect kinds are listed under "
    "materialEffects.kinds.",
    "range entries without a maximum or minimum are open on that side; exclusiveMinimum means the value must be "
    "greater than minimum.",
    "The example is a field reference with every module filled in and all 37 material effects spread over its "
    "layers. It passes validation (hikari validate without --compile), but its effect stacks exceed the material "
    "instruction budget, so it would not compile on import: copy individual fields, not the whole file.",
    "To start a new layer, copy format.layerTemplates.layers[<kind>] (the layer the editor creates for that kind) "
    "into format.layerTemplates.documentSkeleton.emitters, give it unique ids, and change only the fields you need.",
    "hikari validate --compile also assembles the materials like the import does and reports Vfx.MaterialBudget "
    "when a layer's effect stack is too big (info and warning entries show the budget used); run it before "
    "importing a layer with many effects.",
};

// 欄の名前（正規化したパスの末尾）から列挙の ID を引く規則。先に一致したものを使う。
struct EnumRule {
    std::string_view suffix;
    std::string_view enumId;
};
constexpr EnumRule kEnumRules[]{
    {"emitters[].kind", "layerKind"},
    {"inputs[].type", "valueType"},
    {"modules.attachment.mode", "attachmentMode"},
    {"modules.attachment.follow", "followMode"},
    {"connectTarget.mode", "connectTargetMode"},
    {"history.mode", "historyMode"},
    {"modules.spawn.capacityMode", "capacityMode"},
    {"modules.spawn.eventKind", "eventKind"},
    {"modules.shape.type", "emissionShape"},
    {"modules.renderCommon.materialMode", "materialMode"},
    {"modules.renderCommon.blendMode", "blendMode"},
    {"modules.renderCommon.postProcessMode", "postProcessMode"},
    {"modules.renderCommon.depthMode", "depthMode"},
    {"modules.renderShape.type", "renderShapeType"},
    {"modules.renderShape.billboardMode", "billboardMode"},
    {"modules.renderShape.billboardAxis", "billboardAxis"},
    {"modules.renderShape.uvMode", "shapeUvMode"},
    {"specialOutputs[].type", "specialOutputType"},
    {"effects[].kind", "materialEffectKind"},
    {"effects[].space", "materialEffectSpace"},
    {"effects[].textureTarget", "materialEffectTextureTarget"},
    {".interpolation", "curveInterpolation"},
    {".function", "easingFunction"},
    {"position.value.mode", "animatedValueMode"},
    {"rotation.eulerDegrees.mode", "animatedValueMode"},
    {"scale.value.mode", "animatedValueMode"},
    {"color.value.mode", "animatedColorMode"},
    // 残りの mode は全て分布（Constant / RandomRange）。
    {".mode", "distributionMode"},
};

bool EndsWith(std::string_view text, std::string_view suffix) {
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

template <class E, size_t N>
Json EnumValues(const TEXT::EnumName<E> (&names)[N], const std::string_view (&descriptions)[N],
                bool (*retired)(E) = nullptr) {
    Json list = Json::array();
    for (size_t index = 0; index < N; ++index) {
        Json entry = Json::object();
        entry["name"] = names[index].name;
        entry["description"] = descriptions[index];
        if (retired != nullptr && retired(names[index].value))
            entry["retired"] = true;
        list.push_back(std::move(entry));
    }
    return list;
}

Json BuildEnums() {
    Json enums = Json::object();
    enums["layerKind"] = EnumValues(kVfxLayerKindNames, kVfxLayerKindDescriptions);
    enums["valueType"] = EnumValues(kVfxValueTypeNames, kVfxValueTypeDescriptions);
    enums["emissionShape"] = EnumValues(kVfxShapeTypeNames, kVfxShapeTypeDescriptions);
    {
        // 描画形状の説明は renderShapes にある（欄・UV・向き）。
        Json list = Json::array();
        for (const auto& entry : kVfxRenderShapeTypeNames)
            list.push_back(
                {{"name", entry.name}, {"description", "See renderShapes for its fields, UV and orientation."}});
        enums["renderShapeType"] = std::move(list);
    }
    enums["shapeUvMode"] = EnumValues(kVfxShapeUvModeNames, kVfxShapeUvModeDescriptions);
    enums["blendMode"] = EnumValues(kVfxBlendModeNames, kVfxBlendModeDescriptions);
    enums["postProcessMode"] = EnumValues(kVfxPostProcessModeNames, kVfxPostProcessModeDescriptions);
    enums["materialMode"] = EnumValues(kVfxMaterialModeNames, kVfxMaterialModeDescriptions);
    enums["depthMode"] = EnumValues(kVfxParticleDepthModeNames, kVfxParticleDepthModeDescriptions);
    enums["capacityMode"] = EnumValues(kVfxParticleCapacityModeNames, kVfxParticleCapacityModeDescriptions);
    enums["eventKind"] = EnumValues(kVfxParticleEventKindNames, kVfxParticleEventKindDescriptions);
    enums["billboardMode"] = EnumValues(kVfxBillboardModeNames, kVfxBillboardModeDescriptions);
    enums["billboardAxis"] = EnumValues(kVfxBillboardAxisNames, kVfxBillboardAxisDescriptions);
    enums["curveInterpolation"] = EnumValues(kVfxCurveInterpolationNames, kVfxCurveInterpolationDescriptions);
    enums["distributionMode"] = EnumValues(kVfxDistributionModeNames, kVfxDistributionModeDescriptions);
    enums["animatedValueMode"] = EnumValues(kVfxAnimatedValueModeNames, kVfxAnimatedValueModeDescriptions);
    enums["animatedColorMode"] = EnumValues(kVfxAnimatedColorModeNames, kVfxAnimatedColorModeDescriptions);
    enums["easingFunction"] = EnumValues(kVfxEasingFunctionNames, kVfxEasingFunctionDescriptions);
    enums["attachmentMode"] = EnumValues(kVfxAttachmentModeNames, kVfxAttachmentModeDescriptions);
    enums["followMode"] = EnumValues(kVfxFollowModeNames, kVfxFollowModeDescriptions);
    enums["specialOutputType"] = EnumValues<VfxSpecialOutputType, std::size(kVfxSpecialOutputTypeNames)>(
        kVfxSpecialOutputTypeNames, kVfxSpecialOutputTypeDescriptions,
        [](VfxSpecialOutputType type) { return IsRetiredVfxSpecialOutputType(type); });
    enums["historyMode"] = EnumValues(kVfxHistoryModeNames, kVfxHistoryModeDescriptions);
    enums["connectTargetMode"] = EnumValues(kVfxConnectTargetModeNames, kVfxConnectTargetModeDescriptions);
    enums["materialEffectSpace"] = EnumValues(kMaterialEffectSpaceNames, kMaterialEffectSpaceDescriptions);
    {
        Json list = Json::array();
        const auto targets = GetMaterialEffectTextureTargets();
        for (size_t index = 0; index < targets.size(); ++index)
            list.push_back(
                {{"name", targets[index]}, {"description", kMaterialEffectTextureTargetDescriptions[index]}});
        enums["materialEffectTextureTarget"] = std::move(list);
    }
    {
        Json list = Json::array();
        const auto names = GetMaterialEffectKindNames();
        for (size_t index = 0; index < names.size(); ++index)
            list.push_back({{"name", names[index]},
                            {"description", GetMaterialEffectInfo(static_cast<MaterialEffectKind>(index)).overview}});
        enums["materialEffectKind"] = std::move(list);
    }
    return enums;
}

// 材質効果の一つを、資産の書き出し器が書く形の JSON にする（既定の効果の中身）。
Json WriteEffectJson(const MaterialEffectStep& step) {
    VfxAssetData asset{};
    asset.emitters.push_back(MakeDefaultVfxAssetData().emitters.front());
    asset.emitters.front().effects.push_back(step);
    return INTERNAL::WriteVfxSourceDocument(asset)["emitters"][0]["effects"][0];
}

Json ParameterJson(const MaterialEffectParameterInfo& info, const MaterialEffectParameterInfo& alternate,
                   const char* slotPrefix, size_t index) {
    Json entry = Json::object();
    entry["slot"] = std::string(slotPrefix) + "xyzw"[index];
    entry["name"] = info.name;
    entry["minimum"] = info.minimum;
    entry["maximum"] = info.maximum;
    // animatable は別の欄の値で変わる効果がある（Wave の angle は radial が 0 の時、FlowMap の speedVariation は
    // channelBModulation が 1 の時）。その場合は conditional を付ける。
    entry["animatable"] = info.animatable || alternate.animatable;
    if (info.animatable != alternate.animatable)
        entry["animatableConditional"] = true;
    entry["description"] = info.description != nullptr ? info.description : "";
    return entry;
}

Json BuildMaterialEffects() {
    Json result = Json::object();
    Json common = Json::array();
    for (const MaterialEffectFieldInfo& field : GetMaterialEffectCommonFields())
        common.push_back({{"name", field.name}, {"description", field.description}});
    result["commonFields"] = std::move(common);
    Json masks = Json::array();
    const auto layerMasks = GetMaterialEffectMasks(MaterialEffectSpace::LayerUv);
    for (size_t index = 0; index < layerMasks.size(); ++index)
        masks.push_back({{"index", index}, {"name", layerMasks[index]}});
    result["masks"] = std::move(masks);
    result["group3dMaskCount"] = GetMaterialEffectMasks(MaterialEffectSpace::Group3D).size();
    result["colorStopLimit"] = kMaximumMaterialEffectColorStops;
    Json costTiers = Json::array();
    for (const auto cost :
         {MaterialEffectCost::Free, MaterialEffectCost::Low, MaterialEffectCost::Medium, MaterialEffectCost::High})
        costTiers.push_back(MaterialEffectCostName(cost));
    result["costTiers"] = std::move(costTiers);

    Json kinds = Json::array();
    const auto names = GetMaterialEffectKindNames();
    for (size_t index = 0; index < names.size(); ++index) {
        const auto kind = static_cast<MaterialEffectKind>(index);
        const MaterialEffectStep step = MakeMaterialEffect(kind, "fx");
        MaterialEffectStep alternate = step;
        alternate.parameters2.x = 0.0f;
        alternate.parameters2.z = 1.0f;
        const MaterialEffectInfo info = GetMaterialEffectInfo(kind);
        Json entry = Json::object();
        entry["name"] = names[index];
        entry["id"] = static_cast<uint32_t>(kind);
        entry["category"] = MaterialEffectCategoryName(GetMaterialEffectCategory(kind));
        entry["stage"] = MaterialEffectStageName(GetMaterialEffectStage(kind));
        entry["overview"] = info.overview;
        entry["adjustmentLayer"] = IsAdjustmentMaterialEffect(kind);
        Json spaces = Json::array({TEXT::EnumToName(kMaterialEffectSpaceNames, MaterialEffectSpace::LayerUv)});
        if (SupportsSpatialMaterialEffect(kind))
            spaces.push_back(TEXT::EnumToName(kMaterialEffectSpaceNames, MaterialEffectSpace::Group3D));
        entry["spaces"] = std::move(spaces);
        Json targets = Json::array();
        for (const std::string_view target : GetMaterialEffectTextureTargets(kind))
            targets.push_back(target);
        entry["textureTargets"] = std::move(targets);
        Json cost = Json::object();
        cost["tier"] = MaterialEffectCostName(info.cost);
        cost["minimumExtraSamples"] = info.minimumExtraSamples;
        cost["maximumExtraSamples"] = info.maximumExtraSamples;
        if (!info.costNote.empty())
            cost["note"] = info.costNote;
        entry["cost"] = std::move(cost);
        if (MaterialEffectUsesColor(kind))
            entry["colorA"] = info.colorA;
        if (MaterialEffectUsesColor(kind, true))
            entry["colorB"] = info.colorB;
        for (const bool secondary : {false, true}) {
            const auto parameters = GetMaterialEffectParameters(step, secondary);
            const auto others = GetMaterialEffectParameters(alternate, secondary);
            Json list = Json::array();
            for (size_t slot = 0; slot < parameters.size(); ++slot)
                if (parameters[slot].name != nullptr)
                    list.push_back(ParameterJson(parameters[slot], others[slot],
                                                 secondary ? "parameters2." : "parameters.", slot));
            entry[secondary ? "secondaryParameters" : "parameters"] = std::move(list);
        }
        entry["default"] = WriteEffectJson(step);
        kinds.push_back(std::move(entry));
    }
    result["kinds"] = std::move(kinds);
    return result;
}

Json BuildBindableProperties() {
    Json list = Json::array();
    for (const VfxPropertySchema& schema : GetVfxPropertySchemas()) {
        Json entry = Json::object();
        entry["module"] = ToString(schema.moduleKind);
        entry["propertyId"] = schema.propertyId;
        entry["type"] = ToString(schema.valueType);
        entry["bindable"] = schema.bindable;
        entry["runtimeMutable"] = schema.runtimeMutable;
        entry["semantic"] = ToString(schema.runtimeSemantic);
        if (schema.range.hasMinimum)
            entry["minimum"] = schema.range.minimum;
        if (schema.range.hasMaximum)
            entry["maximum"] = schema.range.maximum;
        if (!schema.units.empty())
            entry["unit"] = schema.units;
        entry["description"] = schema.description;
        Json layers = Json::array();
        for (const auto& kindName : kVfxLayerKindNames) {
            VfxEmitterData probe{};
            probe.kind = kindName.value;
            if (IsVfxPropertyApplicable(probe, schema))
                layers.push_back(kindName.name);
        }
        entry["appliesToLayerKinds"] = std::move(layers);
        list.push_back(std::move(entry));
    }
    return list;
}

Json BuildBuiltinTextures() {
    std::map<std::string, Json> manifest{};
    std::string source = "unavailable (engine content is not open, only names are listed)";
    const CONTENT::EngineContentContext& content = CONTENT::GetEngineContentContext();
    if (content.IsOpen()) {
        Json document{};
        const std::filesystem::path manifestPath = content.Resolve("Vfx/BuiltinAssets.json");
        if (::HIKARI::SERIALIZATION::JSON::ReadJsonFile(manifestPath, document) && document.is_object() &&
            document.value("schema", std::string{}) == "hikari.engine_content_assets" && document.contains("assets") &&
            document["assets"].is_array()) {
            for (const Json& asset : document["assets"])
                if (asset.is_object())
                    manifest[asset.value("id", std::string{})] = asset;
            source = "Vfx/BuiltinAssets.json";
        }
    }
    Json list = Json::array();
    for (const VfxBuiltinTextureDescriptor& texture : GetVfxBuiltinTextureCatalog()) {
        Json entry = Json::object();
        entry["id"] = texture.assetId;
        entry["displayName"] = texture.displayName;
        const auto found = manifest.find(std::string(texture.assetId));
        if (found != manifest.end()) {
            const Json& asset = found->second;
            const std::string colorSpace = asset.value("colorSpace", std::string{});
            entry["usage"] = asset.value("usage", std::string{});
            // 貼図の見た目（主色・明るい側・条帯か環か・透明の底か）。宣言は BuiltinAssets.json だけ。
            entry["appearance"] = asset.value("appearance", std::string{});
            entry["colorSpace"] = colorSpace;
            // Linear で取り込む貼図は値をデータとして読む口（mask / noise / detailNoise / flowMap）に向く。
            entry["usedAsData"] = colorSpace == "Linear";
            entry["compression"] = asset.value("compression", std::string{});
            entry["sourceId"] = asset.value("sourceId", std::string{});
            const std::string sourcePath = asset.value("sourcePath", std::string{});
            if (!sourcePath.empty()) {
                entry["sourceImage"] = sourcePath;
                std::error_code ec{};
                const std::filesystem::path image = content.Resolve(sourcePath);
                if (!image.empty() && std::filesystem::is_regular_file(image, ec))
                    entry["sourceImageFile"] = image.generic_string();
            }
        }
        list.push_back(std::move(entry));
    }
    Json result = Json::object();
    result["manifest"] = source;
    result["textures"] = std::move(list);
    return result;
}

// 形状の描画欄（modules.renderShape）を、既定との差だけの JSON にする。資産の書き出し器の出力から取る。
Json RenderShapeJson(const VfxRenderShapeModuleData& shape) {
    VfxAssetData asset{};
    asset.emitters.push_back(MakeDefaultVfxAssetData().emitters.front());
    asset.emitters.front().renderShape = shape;
    return INTERNAL::WriteVfxSourceDocument(asset)["emitters"][0]["modules"]["renderShape"];
}

Json BuildGeometryPresets() {
    const Json defaults = RenderShapeJson(MakeDefaultVfxAssetData().emitters.front().renderShape);
    Json list = Json::array();
    for (const VfxGeometryPresetDescriptor& preset : GetVfxGeometryPresetCatalog()) {
        const Json written = RenderShapeJson(preset.shape);
        Json differs = Json::object();
        for (const auto& [key, value] : written.items())
            if (key != "id" && (!defaults.contains(key) || defaults[key] != value))
                differs[key] = value;
        list.push_back({{"id", preset.id},
                        {"displayName", preset.displayName},
                        {"category", preset.category},
                        {"renderShape", std::move(differs)}});
    }
    return list;
}

Json BuildEffectPresets() {
    Json list = Json::array();
    for (const PRESETS::VfxPresetDescriptor& preset : PRESETS::GetVfxPresetCatalog())
        list.push_back({{"id", preset.id},
                        {"displayName", preset.displayName},
                        {"category", preset.category},
                        {"summary", preset.summary}});
    return list;
}

std::vector<std::string> SplitCommas(std::string_view text) {
    std::vector<std::string> result{};
    while (!text.empty()) {
        const size_t comma = text.find(',');
        result.emplace_back(text.substr(0, comma));
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
    }
    return result;
}

Json BuildRenderShapes() {
    Json result = Json::object();
    Json common = Json::object();
    common["uvFields"] = SplitCommas(kVfxRenderShapeUvFields);
    common["uvOrder"] = kVfxRenderShapeUvOrder;
    result["common"] = std::move(common);
    Json list = Json::array();
    for (const VfxRenderShapeContract& contract : GetVfxRenderShapeContracts()) {
        Json entry = Json::object();
        entry["type"] = ToString(contract.type);
        entry["fields"] = SplitCommas(contract.fields);
        entry["size"] = contract.size;
        Json uv = Json::object();
        uv["u"] = contract.uvU;
        uv["v"] = contract.uvV;
        entry["uv"] = std::move(uv);
        entry["orientation"] = contract.orientation;
        entry["notes"] = contract.notes;
        list.push_back(std::move(entry));
    }
    result["shapes"] = std::move(list);
    // 網格出力：renderShape.type ではなく meshOutput で選ぶ模型の形。
    Json model = Json::object();
    model["type"] = "Model";
    model["fields"] = SplitCommas(kVfxModelOutputContract.fields);
    model["size"] = kVfxModelOutputContract.size;
    model["uv"] = kVfxModelOutputContract.uv;
    model["orientation"] = kVfxModelOutputContract.orientation;
    model["notes"] = kVfxModelOutputContract.notes;
    result["modelOutput"] = std::move(model);
    return result;
}

Json BuildLimits() {
    namespace P = RENDER3D::PARTICLES;
    namespace M = RENDER3D::MATERIAL;
    namespace F = RENDER3D::FLUID;
    Json limits = Json::object();
    limits["emittersPerAsset"] = kMaximumVfxProgramEmitters;
    limits["inputsPerAsset"] = kMaximumVfxProgramInputs;
    limits["inputLinksPerLayer"] = kMaximumVfxProgramLinksPerEmitter;
    limits["effectsPerLayer"] = kMaximumVfxEffectsPerLayer;
    limits["effectColorStopsPerEffect"] = kMaximumMaterialEffectColorStops;
    limits["burstKeysPerLayer"] = kMaximumVfxProgramBurstKeys;
    limits["specialOutputsPerLayer"] = kMaximumVfxProgramSpecialOutputs;
    limits["parameterTracksPerLayer"] = kMaxVfxParameterTracks;
    limits["layerCurveKeys"] = kMaxVfxLayerCurveKeys;
    limits["particleCurveKeys"] = P::kMaxParticleCurveKeys;
    limits["gradientColorStops"] = P::kMaxParticleColorStops;
    limits["particlesPerEvent"] = kVfxParticlesPerEventMax;
    limits["particlePoolCapacity"] = P::kGpuParticlePoolCapacity;
    limits["modelClustersPerLayer"] = P::kMaximumParticleModelClusters;
    Json history = Json::object();
    history["minimumSamples"] = 2;
    history["maximumSamplesTrail"] = kMaxVfxHistorySamples;
    history["maximumSamplesAfterimage"] = kMaxVfxAfterimageSamples;
    limits["history"] = std::move(history);
    limits["fluidDomainsPerAsset"] = F::kMaximumFluidDomainsPerAsset;
    // 域自身の力場が源の表の 1 枠を使うので、源は 1 つ少ない。
    limits["fluidSourcesPerDomain"] = F::kMaximumFluidSourcesPerDomain - 1u;
    Json expression = Json::object();
    expression["note"] = "A layer's effect stack compiles to one material expression program; exceeding a budget makes "
                         "the asset fail to compile on import.";
    expression["instructions"] = M::kGpuMaterialExpressionInstructionCount;
    expression["constantSlots"] = M::kGpuMaterialExpressionValueSlotCount;
    expression["registers"] = M::kGpuMaterialExpressionRegisterCount;
    expression["parameterSlots"] = M::kGpuMaterialProgramParameterSlotCount;
    limits["materialExpression"] = std::move(expression);
    return limits;
}

Json BuildConventions() {
    Json conventions = Json::object();
    for (const Convention& convention : kConventions)
        conventions[std::string(convention.key)] = convention.text;
    return conventions;
}

// ---- format：見本・欄の型と範囲・既定・必須 ----

// "a.{b,c}.d" を ["a.b.d", "a.c.d"] にする。
std::vector<std::string> ExpandAlternatives(const std::string& pattern) {
    const size_t open = pattern.find('{');
    if (open == std::string::npos)
        return {pattern};
    const size_t close = pattern.find('}', open);
    std::vector<std::string> result{};
    for (const std::string& option : SplitCommas(std::string_view(pattern).substr(open + 1, close - open - 1)))
        for (const std::string& rest : ExpandAlternatives(pattern.substr(0, open) + option + pattern.substr(close + 1)))
            result.push_back(rest);
    return result;
}

Json LimitJson(const VfxFieldLimit& limit) {
    Json entry = Json::object();
    if (limit.hasMinimum) {
        entry["minimum"] = limit.minimum;
        if (limit.excludesMinimum)
            entry["exclusiveMinimum"] = true;
    }
    if (limit.hasMaximum) {
        entry["maximum"] = limit.maximum;
        if (limit.excludesMaximum)
            entry["exclusiveMaximum"] = true;
    }
    if (limit.integer)
        entry["integer"] = true;
    if (!limit.unit.empty())
        entry["unit"] = limit.unit;
    return entry;
}

class FormatBuilder {
public:
    explicit FormatBuilder(const Json& example)
        : example_(example), matchedLimits_(GetVfxFieldLimits().size(), false) {}

    // 範囲表の項目のうち、見本のどの欄にも付かなかったもの（表の書き間違いや欄の改名の検出用）。
    Json UnmatchedLimits() const {
        Json list = Json::array();
        const auto limits = GetVfxFieldLimits();
        for (size_t index = 0; index < limits.size(); ++index)
            if (!matchedLimits_[index])
                list.push_back(limits[index].path);
        return list;
    }

    Json Build() {
        Walk({}, {}, example_);
        Json fields = Json::object();
        for (auto& [path, entry] : entries_) {
            Annotate(path, entry);
            Probe(entry);
            fields[path] = std::move(entry.info);
        }
        return fields;
    }

private:
    struct Entry {
        std::string pointer{};
        Json info = Json::object();
    };

    static std::string Join(const std::string& path, const std::string& key) {
        return path.empty() ? key : path + "." + key;
    }

    static bool IsNumberArray(const Json& node) {
        return node.is_array() && !node.empty() &&
               std::all_of(node.begin(), node.end(), [](const Json& item) { return item.is_number(); });
    }

    void Record(const std::string& path, const std::string& pointer, std::string type) {
        if (path.empty() || EndsWith(path, "[]") || entries_.contains(path))
            return;
        Entry entry{};
        entry.pointer = pointer;
        entry.info["type"] = std::move(type);
        entries_.emplace(path, std::move(entry));
    }

    void Walk(const std::string& path, const std::string& pointer, const Json& node) {
        if (node.is_object()) {
            Record(path, pointer, "object");
            for (const auto& [key, child] : node.items())
                Walk(Join(path, key), pointer + "/" + key, child);
        } else if (IsNumberArray(node) && node.size() >= 2 && node.size() <= 4) {
            Record(path, pointer, "vec" + std::to_string(node.size()));
        } else if (node.is_array()) {
            Record(path, pointer, "array");
            for (size_t index = 0; index < node.size(); ++index)
                Walk(path + "[]", pointer + "/" + std::to_string(index), node[index]);
        } else if (node.is_boolean()) {
            Record(path, pointer, "boolean");
        } else if (node.is_string()) {
            Record(path, pointer, "string");
        } else if (node.is_number_integer()) {
            Record(path, pointer, "integer");
        } else {
            Record(path, pointer, "number");
        }
    }

    // 範囲・列挙・説明・廃止の印を付ける。
    void Annotate(const std::string& path, Entry& entry) {
        Json& info = entry.info;
        const std::string_view text = path;
        for (const EnumRule& rule : kEnumRules)
            if (EndsWith(text, rule.suffix)) {
                info["enum"] = rule.enumId;
                break;
            }
        const auto limits = GetVfxFieldLimits();
        for (size_t index = 0; index < limits.size(); ++index)
            for (const std::string& variant : ExpandAlternatives(std::string(limits[index].path)))
                if (MatchLimit(variant, limits[index], path, info))
                    matchedLimits_[index] = true;
        if (EndsWith(text, "AssetGuid"))
            info["note"] = "Asset GUID, or a built-in texture id from builtinTextures; an empty string means none.";
        if (text == "inputs[].defaultValue")
            info["type"] = "value (its shape follows inputs[].type: Bool boolean, Int integer, Float number, Float2 "
                           "vec2, Float3 vec3, Float4 and Color vec4)";
        if (text == "emitters[].effects[].mask") {
            std::string note = "Index into the mask list of the effect's space:";
            const auto masks = GetMaterialEffectMasks(MaterialEffectSpace::LayerUv);
            for (size_t index = 0; index < masks.size(); ++index)
                note += " " + std::to_string(index) + " " + std::string(masks[index]) +
                        (index + 1 < masks.size() ? "," : ".");
            info["note"] = note;
            info["minimum"] = 0;
            info["maximum"] = masks.size() - 1u;
        }
        if (text.find(".weaponPathDistortion") != std::string_view::npos ||
            text.find(".screenImpulse") != std::string_view::npos)
            info["retired"] = true;
        AnnotateFluid(path, info);
    }

    // limit.path（{} を展開した後）が path の欄を指すか。末尾の [n] は成分の範囲。先頭の * は任意の前置き。
    static bool MatchLimit(std::string variant, const VfxFieldLimit& limit, const std::string& path, Json& info) {
        int component = -1;
        if (variant.size() > 3 && variant.back() == ']' &&
            std::isdigit(static_cast<unsigned char>(variant[variant.size() - 2])) &&
            variant[variant.size() - 3] == '[') {
            component = variant[variant.size() - 2] - '0';
            variant.resize(variant.size() - 3);
        }
        const bool wildcard = !variant.empty() && variant.front() == '*';
        const bool matches = wildcard ? EndsWith(path, std::string_view(variant).substr(1)) : variant == path;
        if (!matches)
            return false;
        // items() は一時オブジェクトを借りるので、先に変数へ取る。
        const Json range = LimitJson(limit);
        if (component >= 0)
            info["components"][std::to_string(component)] = range;
        else
            for (const auto& [key, value] : range.items())
                info[key] = value;
        return true;
    }

    void AnnotateFluid(const std::string& path, Json& info) {
        static const auto domain = JSONFIELDS::Describe<VfxFluidDomainModuleData>(kVfxFluidDomainModuleFields);
        static const auto source = JSONFIELDS::Describe<VfxFluidSourceModuleData>(kVfxFluidSourceModuleFields);
        const auto apply = [&](const std::string& prefix, const std::vector<JSONFIELDS::FieldInfo>& fields) {
            if (!path.starts_with(prefix))
                return;
            const std::string key = path.substr(prefix.size());
            for (const JSONFIELDS::FieldInfo& field : fields) {
                if (field.id != key)
                    continue;
                if (field.hasRange) {
                    info["minimum"] = field.minimum;
                    info["maximum"] = field.maximum;
                }
                if (!field.unit.empty())
                    info["unit"] = field.unit;
                if (!field.help.empty())
                    info["description"] = field.help;
                if (!field.enumNames.empty())
                    info["enumNames"] = field.enumNames;
                if (field.hasRange || !field.enumNames.empty() || !field.help.empty())
                    info["source"] = "fluid settings field table";
            }
        };
        apply("emitters[].modules.fluidDomain.", domain);
        apply("emitters[].modules.fluidSource.", source);
    }

    // 欄を 1 つ消して読み直し、必須か（読めなくなる）・既定（読み直して書き直した値）を調べる。読み手が唯一の事実。
    void Probe(Entry& entry) {
        if (entry.pointer.empty())
            return;
        Json copy = example_;
        const Json::json_pointer pointer{entry.pointer};
        copy.at(pointer.parent_pointer()).erase(pointer.back());
        VfxAssetData parsed{};
        std::string error{};
        if (!INTERNAL::ReadVfxSourceDocument(copy, parsed, error, false)) {
            entry.info["required"] = true;
            return;
        }
        const std::string type = entry.info.value("type", std::string{});
        if (type == "object" || type == "array")
            return;
        const Json rewritten = INTERNAL::WriteVfxSourceDocument(parsed);
        if (rewritten.contains(pointer))
            entry.info["default"] = rewritten.at(pointer);
    }

    const Json& example_;
    std::map<std::string, Entry> entries_{};
    std::vector<bool> matchedLimits_{};
};

VfxEmitterData NewLayer(const std::string& id, const std::string& name, VfxLayerKind kind, uint32_t order);

// 層の種類ごとの最小のテンプレート：編集器の「層を足す」と同じ既定（既定の層に、種類の既定を当てたもの）を資産の書き出し器で
// 書いた JSON。値はここで決めず、既定の構築と预设の関数が出したものをそのまま載せる。単独で文書に入れて検証を通るかも実際に確かめる。
Json BuildLayerTemplates() {
    VfxAssetData skeleton = MakeDefaultVfxAssetData();
    skeleton.emitters.clear();
    Json layers = Json::object();
    Json validatesAlone = Json::object();
    for (const auto& kind : kVfxLayerKindNames) {
        std::string id = "layer.";
        for (const char* letter = kind.name; *letter != '\0'; ++letter)
            id += static_cast<char>(std::tolower(static_cast<unsigned char>(*letter)));
        VfxAssetData asset = skeleton;
        asset.emitters.push_back(NewLayer(id, kind.name, kind.value, 0u));
        const Json document = INTERNAL::WriteVfxSourceDocument(asset);
        layers[kind.name] = document["emitters"][0];
        VfxAssetData parsed{};
        std::string error{};
        validatesAlone[kind.name] =
            INTERNAL::ReadVfxSourceDocument(document, parsed, error, false) && !HasVfxErrors(ValidateVfxAsset(parsed));
    }
    Json templates = Json::object();
    templates["note"] =
        "Each entry in layers is the default layer the editor creates for that layer kind (the asset's default layer "
        "with the kind's defaults applied), written by the asset writer with every field. Copy one into "
        "documentSkeleton.emitters and change only the fields you need. Give a copied layer and every module id inside "
        "it new unique ids (here the layer id plus a suffix, e.g. layer.particles.basic) and set order and "
        "parentEmitterId. validatesAlone says that the template placed alone in documentSkeleton passes validation "
        "without errors.";
    templates["documentSkeleton"] = INTERNAL::WriteVfxSourceDocument(skeleton);
    templates["layers"] = std::move(layers);
    templates["validatesAlone"] = std::move(validatesAlone);
    return templates;
}

Json BuildFormat() {
    Json format = Json::object();
    Json rules = Json::array();
    for (const std::string_view rule : kFormatRules)
        rules.push_back(rule);
    format["rules"] = std::move(rules);
    const VfxAssetData asset = MakeVfxFormatExampleAsset();
    const std::vector<VfxDiagnostic> diagnostics = ValidateVfxAsset(asset);
    format["exampleValid"] = !HasVfxErrors(diagnostics);
    if (!diagnostics.empty()) {
        Json problems = Json::array();
        for (const VfxDiagnostic& diagnostic : diagnostics)
            problems.push_back(
                {{"code", diagnostic.code}, {"message", diagnostic.message}, {"subjectId", diagnostic.subjectId}});
        format["exampleDiagnostics"] = std::move(problems);
    }
    const Json example = INTERNAL::WriteVfxSourceDocument(asset);
    FormatBuilder builder(example);
    format["fields"] = builder.Build();
    format["unmatchedLimits"] = builder.UnmatchedLimits();
    format["layerTemplates"] = BuildLayerTemplates();
    format["example"] = example;
    return format;
}

} // namespace

Json DescribeVfxCapabilities() {
    // 見本の読み直しを何百回も行うので、同じ入力から同じ結果になるこの節は一度だけ作る。
    static const Json format = BuildFormat();
    Json capabilities = Json::object();
    capabilities["schema"] = "hikari.vfx.capabilities";
    capabilities["schemaVersion"] = 1;
    capabilities["summary"] =
        "Everything needed to write a .hvfx effect file: layer kinds, render shapes with UV and orientation "
        "conventions, the 37 material effects with parameter ranges and cost, bindable properties, built-in textures, "
        "presets, limits, and a full-field format example. Read it before writing a .hvfx; validate with "
        "'hikari validate <file>'.";
    Json versions = Json::object();
    versions["vfxSourceVersion"] = kVfxSourceVersion;
    versions["hvfxcFormatVersion"] = kHvfxcFormatVersion;
    versions["vfxProgramVersion"] = kVfxProgramVersion;
    capabilities["versions"] = std::move(versions);
    capabilities["conventions"] = BuildConventions();
    capabilities["enums"] = BuildEnums();
    capabilities["renderShapes"] = BuildRenderShapes();
    capabilities["materialEffects"] = BuildMaterialEffects();
    capabilities["bindableProperties"] = BuildBindableProperties();
    capabilities["builtinTextures"] = BuildBuiltinTextures();
    capabilities["geometryPresets"] = BuildGeometryPresets();
    capabilities["effectPresets"] = BuildEffectPresets();
    capabilities["limits"] = BuildLimits();
    capabilities["format"] = format;
    return capabilities;
}

// 全欄を埋めた見本資産。層の種類ごとに 1 層（粒子は事件で生む子の層を足して 2 層）、材質効果は 37 種を 1 つずつ。
// 作るのは資産データ（VfxAssetData）で、書き出しは資産の書き出し器に任せる。欄を足した時はここに値を足す。
namespace {

using MATH::Vec3;
using MATH::Vec4;

VfxFloatDistributionData RandomRange(float minimum, float maximum, uint32_t group = 0u) {
    return {VfxDistributionMode::RandomRange, minimum, maximum, group};
}
VfxVec3DistributionData RandomRange(Vec3 minimum, Vec3 maximum, uint32_t group = 0u) {
    return {VfxDistributionMode::RandomRange, minimum, maximum, group};
}
VfxColorDistributionData RandomRange(Vec4 minimum, Vec4 maximum, uint32_t group = 0u) {
    return {VfxDistributionMode::RandomRange, minimum, maximum, group};
}

// 3 つの鍵を持つ曲線（時刻 0、0.5、1）。randomOffset は層の曲線・パラメーター軌では 0 のままにする。
VfxCurveData ThreeKeyCurve(const std::string& id, float a, float middle, float b, bool smooth,
                           VfxFloatDistributionData randomOffset = MakeVfxFloatConstant(0.0f)) {
    VfxCurveData curve{};
    curve.interpolation = smooth ? VfxCurveInterpolation::Smooth : VfxCurveInterpolation::Linear;
    curve.randomOffset = randomOffset;
    curve.keys = {
        {id + ".k0", 0.0f, a, 0.0f, 0.0f}, {id + ".k1", 0.5f, middle, 0.0f, 0.0f}, {id + ".k2", 1.0f, b, 0.0f, 0.0f}};
    return curve;
}

void FillAnimatedVec3(VfxAnimatedVec3Data& value, const std::string& id, VfxAnimatedValueMode mode, Vec3 a, Vec3 b) {
    value.mode = mode;
    value.fixed = RandomRange(a, b);
    value.pva = {RandomRange(a, b), RandomRange(Vec3{0, 0, 0}, Vec3{0.5f, 0.5f, 0.5f}),
                 RandomRange(Vec3{0, -1, 0}, Vec3{0, 0, 0})};
    value.easing.start = RandomRange(a, a);
    value.easing.middle = RandomRange(a, b);
    value.easing.end = RandomRange(b, b);
    value.easing.function = VfxEasingFunction::EaseOut;
    value.easing.useMiddle = true;
    value.curve.x = ThreeKeyCurve(id + ".x", a.x, (a.x + b.x) * 0.5f, b.x, true);
    value.curve.y = ThreeKeyCurve(id + ".y", a.y, (a.y + b.y) * 0.5f, b.y, true);
    value.curve.z = ThreeKeyCurve(id + ".z", a.z, (a.z + b.z) * 0.5f, b.z, true);
}

void FillColor(VfxAnimatedColorData& value, const std::string& id, VfxAnimatedColorMode mode) {
    const Vec4 warm{1.0f, 0.6f, 0.2f, 1.0f};
    const Vec4 cool{0.3f, 0.5f, 1.0f, 0.0f};
    value.mode = mode;
    // Fixed は定数分布、RandomRange は範囲分布を要求する（検証の契約）。
    value.fixed = mode == VfxAnimatedColorMode::RandomRange ? RandomRange(cool, warm) : MakeVfxColorConstant(warm);
    value.easing.start = MakeVfxColorConstant(warm);
    value.easing.middle = MakeVfxColorConstant({1.0f, 1.0f, 0.8f, 1.0f});
    value.easing.end = MakeVfxColorConstant(cool);
    value.easing.function = VfxEasingFunction::EaseInOut;
    value.easing.useMiddle = true;
    value.curve.r = ThreeKeyCurve(id + ".r", 1.0f, 1.0f, 0.3f, false);
    value.curve.g = ThreeKeyCurve(id + ".g", 0.6f, 0.8f, 0.5f, false);
    value.curve.b = ThreeKeyCurve(id + ".b", 0.2f, 0.6f, 1.0f, false);
    value.curve.a = ThreeKeyCurve(id + ".a", 0.0f, 1.0f, 0.0f, false);
    value.gradient.stops = {{id + ".s0", 0.0f, {1.0f, 0.9f, 0.6f, 0.0f}},
                            {id + ".s1", 0.3f, warm},
                            {id + ".s2", 1.0f, {0.4f, 0.1f, 0.05f, 0.0f}}};
}

// 既定の層（MakeDefaultVfxAssetData）の写しに、層の種類の既定と ID を当てる。
VfxEmitterData NewLayer(const std::string& id, const std::string& name, VfxLayerKind kind, uint32_t order) {
    VfxEmitterData layer = MakeDefaultVfxAssetData().emitters.front();
    PRESETS::ApplyLayerKindDefaults(layer, kind);
    layer.id = id;
    layer.name = name;
    layer.order = order;
    layer.basic.id = id + ".basic";
    layer.emitterTransform.id = id + ".transform";
    layer.attachment.id = id + ".attachment";
    layer.spawn.id = id + ".spawn";
    layer.shape.id = id + ".shape";
    layer.position.id = id + ".position";
    layer.rotation.id = id + ".rotation";
    layer.scale.id = id + ".scale";
    layer.forces.id = id + ".forces";
    layer.color.id = id + ".color";
    layer.renderCommon.id = id + ".render_common";
    layer.renderShape.id = id + ".render_shape";
    if (kind == VfxLayerKind::Fluid)
        layer.fluidDomain.id = id + ".domain";
    if (kind == VfxLayerKind::FluidSource)
        layer.fluidSource.id = id + ".source";
    // 曲線の鍵の ID は資産の中で一意にする。既定の鍵は層ごとの接頭辞で付け直す。
    for (auto& stop : layer.color.value.gradient.stops)
        stop.id = id + "." + stop.id;
    return layer;
}

// 全モジュールに非既定の値を入れる（範囲は検証に通る内側）。
void FillModules(VfxEmitterData& layer) {
    const std::string& id = layer.id;
    layer.anchor = {0.0f, 0.1f, 0.2f};
    layer.basic.lifetime = RandomRange(0.4f, 0.9f);
    layer.basic.localSimulation = false;
    layer.emitterTransform.transform = {{0.0f, 0.5f, 0.0f}, {0.0f, 15.0f, 0.0f}, {1.0f, 1.0f, 1.0f}};
    layer.attachment.mode = VfxAttachmentMode::OwnerSocket;
    layer.attachment.follow = VfxFollowMode::Transform;
    layer.attachment.socketName = "weapon_tip";
    layer.attachment.offset = {{0.0f, 0.0f, 0.1f}, {0.0f, 90.0f, 0.0f}, {1.0f, 1.0f, 1.0f}};
    layer.spawn.ratePerSecond = 40.0f;
    layer.spawn.burstTimeline = {{id + ".burst0", 0.0f, 8u}, {id + ".burst1", 0.5f, 4u}};
    layer.spawn.capacityMode = VfxParticleCapacityMode::Fixed;
    layer.spawn.maximumParticles = 256u;
    layer.shape.type = VfxShapeType::Cone;
    layer.shape.radius = RandomRange(0.05f, 0.1f);
    layer.shape.coneAngleDegrees = 35.0f;
    layer.shape.boxHalfExtents = {0.3f, 0.2f, 0.3f};
    layer.shape.cylinderHeight = 0.5f;
    layer.shape.circleInnerRadius = 0.0f;
    layer.shape.circleEmitOnEdge = true;
    layer.shape.circleArcDegrees = 270.0f;
    layer.shape.edgeLength = 0.8f;
    layer.position.radialSpeed = RandomRange(2.0f, 4.0f);
    FillAnimatedVec3(layer.position.value, id + ".position", VfxAnimatedValueMode::Pva, {0, 0, 0}, {0, 0.5f, 0});
    FillAnimatedVec3(layer.rotation.eulerDegrees, id + ".rotation", VfxAnimatedValueMode::Easing, {0, 0, 0},
                     {0, 0, 180});
    FillAnimatedVec3(layer.scale.value, id + ".scale", VfxAnimatedValueMode::Curve, {0.1f, 0.1f, 0.1f},
                     {0.5f, 0.5f, 0.5f});
    FillColor(layer.color.value, id + ".color", VfxAnimatedColorMode::Gradient);
    layer.forces.gravity = {0.0f, -9.8f, 0.0f};
    layer.forces.drag = 0.2f;
    layer.forces.field = {{0.0f, 0.0f, 0.0f}, 2.0f, {0.0f, 1.0f, 0.0f}, 1.0f, 0.5f, 2.0f, 0.3f, 0.0f};
    layer.forces.collisionPlaneEnabled = true;
    layer.forces.collisionPlaneHeight = 0.0f;
    layer.forces.sceneDepthCollision = true;
    layer.forces.collisionThickness = 0.5f;
    layer.forces.restitution = 0.4f;
    layer.forces.friction = 0.2f;
    layer.forces.fluidFollow = 2.0f;
    layer.forces.fluidSmoke = 5.0f;
    layer.forces.fluidTemperature = 1.5f;
    layer.forces.fluidCoupling = 1.0f;
    layer.forces.fluidRadius = 0.2f;
    auto& common = layer.renderCommon;
    common.materialMode = VfxMaterialMode::StandardUnlit;
    common.colorTextureAssetGuid = AssetGuid{"engine.vfx.texture.flame_flipbook"};
    common.maskTextureAssetGuid = AssetGuid{"engine.vfx.texture.gradient_falloff"};
    common.noiseTextureAssetGuid = AssetGuid{"engine.vfx.texture.noise_fractal_1"};
    common.detailNoiseTextureAssetGuid = AssetGuid{"engine.vfx.texture.noise_fractal_2"};
    common.flowMapTextureAssetGuid = AssetGuid{"engine.vfx.texture.flow_stream"};
    common.blendMode = VfxBlendMode::Additive;
    common.postProcessMode = VfxPostProcessMode::Scene;
    common.depthMode = VfxParticleDepthMode::SoftIntersection;
    common.softIntersectionDistance = 0.2f;
    common.depthBias = 0.001f;
    common.flipbookColumns = 16u;
    common.flipbookRows = 4u;
    common.flipbookFrameCount = 64u;
    common.flipbookFramesPerSecond = 24.0f;
    common.flipbookLoop = true;
    common.flipbookRandomStart = true;
    auto& render = layer.renderShape;
    render.type = VfxRenderShapeType::Sprite;
    render.billboardMode = VfxBillboardMode::DirectionalBillboard;
    render.billboardAxis = VfxBillboardAxis::LocalY;
    render.ribbonSegmentCount = 24u;
    render.ribbonWidth = 0.2f;
    render.ringOuterRadius = 1.0f;
    render.ringInnerRadius = 0.6f;
    render.ringSegmentCount = 48u;
    render.ringStartAngleDegrees = 0.0f;
    render.ringEndAngleDegrees = 270.0f;
    render.uvMode = VfxShapeUvMode::WorldLength;
    render.uvTileLength = 2.0f;
    render.uvTilingU = 2.0f;
    render.uvTilingV = 1.0f;
    render.uvRotationDegrees = 15.0f;
    render.uvSwapAxes = true;
    render.taperStart = 1.0f;
    render.taperEnd = 0.5f;
    render.cylinderTopRadius = 0.4f;
    render.cylinderBottomRadius = 0.5f;
    render.coneBaseRadius = 0.5f;
    render.bendAmount = 0.1f;
    render.twistDegrees = 30.0f;
    render.torusMajorRadius = 0.4f;
    render.torusMinorRadius = 0.12f;
    render.capsuleRadius = 0.3f;
}

void AddEffects(VfxEmitterData& layer, const std::vector<MaterialEffectKind>& kinds) {
    for (const MaterialEffectKind kind : kinds) {
        auto effect = MakeMaterialEffect(kind, layer.id + ".fx." + std::string(MaterialEffectName(kind)));
        // 並びの先頭の効果にだけ混合とマスクを見せる（他は既定値で足りる）。
        if (layer.effects.empty()) {
            effect.mix = 0.8f;
            effect.mask = MaterialEffectMask::Radial;
            effect.maskInvert = true;
            effect.maskParameters = {0.5f, 0.5f, 0.4f, 0.1f};
        }
        if (kind == MaterialEffectKind::TurbulentDisplace) {
            // 3D の空間変形は調整層の下の層の幾何を動かす（UV ではなく）。
            effect.space = MaterialEffectSpace::Group3D;
        }
        layer.effects.push_back(std::move(effect));
    }
}

VfxSpecialOutputData LightOutput(const std::string& id, bool followFluidGlow) {
    VfxSpecialOutputData output{};
    output.id = id;
    output.type = VfxSpecialOutputType::Light;
    output.light.color = {1.0f, 0.55f, 0.2f, 1.0f};
    output.light.luminousFlux = 20000.0f;
    output.light.range = 8.0f;
    output.light.sourceRadius = 0.1f;
    output.light.flickerFrequency = 8.0f;
    output.light.flickerAmplitude = 0.2f;
    output.light.priority = 4u;
    output.light.castsShadows = true;
    output.light.followFluidGlow = followFluidGlow;
    output.light.glowShare = 0.3f;
    return output;
}

} // namespace

VfxAssetData MakeVfxFormatExampleAsset() {
    VfxAssetData asset{};
    asset.name = "Format Example";
    asset.durationSeconds = 2.0f;
    asset.loop = false;
    asset.inputs = {
        {"input.active", "Active", VfxValueType::Bool, {VfxValueType::Bool, true, 0, {}}},
        {"input.seed", "Seed", VfxValueType::Int, {VfxValueType::Int, false, 7, {}}},
        {"input.intensity", "Intensity", VfxValueType::Float, {VfxValueType::Float, false, 0, {1.0f, 0, 0, 0}}},
        {"input.offset2", "Offset 2D", VfxValueType::Float2, {VfxValueType::Float2, false, 0, {0.5f, 0.25f, 0, 0}}},
        {"input.offset3", "Offset 3D", VfxValueType::Float3, {VfxValueType::Float3, false, 0, {0, 1.0f, 0, 0}}},
        {"input.vector4", "Vector 4D", VfxValueType::Float4, {VfxValueType::Float4, false, 0, {1, 2, 3, 4}}},
        {"input.tint", "Tint", VfxValueType::Color, {VfxValueType::Color, false, 0, {1.0f, 0.6f, 0.2f, 1.0f}}},
    };

    // 順序：群 → 粒子（衝突の源）→ 粒子（衝突の事件で生む子）→ 形状 → 調整 → 流体域 → 流体源。
    VfxEmitterData group = NewLayer("layer.group", "Group", VfxLayerKind::Group, 0u);
    FillModules(group);
    group.spawn.burstTimeline.clear();

    VfxEmitterData sparks = NewLayer("layer.sparks", "Sparks", VfxLayerKind::Particles, 1u);
    FillModules(sparks);
    sparks.parentEmitterId = group.id;
    sparks.startDelay = 0.1f;
    sparks.activeDuration = 1.2f;
    sparks.animationTiming = {1.2f, 0.0f, 1.0f};
    sparks.basic.localSimulation = false;
    // 粒子の層は効果をその層のテクスチャに掛ける。調整層で使えない効果（時間依存の 8 種）はここへ集める。
    std::vector<MaterialEffectKind> sparkEffects{};
    std::vector<MaterialEffectKind> shapeEffects{};
    std::vector<MaterialEffectKind> adjustmentEffects{};
    for (size_t index = 0; index < GetMaterialEffectKindNames().size(); ++index) {
        const auto kind = static_cast<MaterialEffectKind>(index);
        (!IsAdjustmentMaterialEffect(kind) ? sparkEffects : (index % 2u == 0u ? adjustmentEffects : shapeEffects))
            .push_back(kind);
    }
    AddEffects(sparks, sparkEffects);

    VfxEmitterData debris = NewLayer("layer.debris", "Debris", VfxLayerKind::Particles, 2u);
    FillModules(debris);
    debris.parentEmitterId = group.id;
    debris.spawn.burstTimeline.clear();
    debris.spawn.ratePerSecond = 0.0f;
    debris.spawn.eventSourceLayerId = sparks.id;
    debris.spawn.eventKind = VfxParticleEventKind::Collision;
    debris.spawn.particlesPerEvent = 3u;
    debris.spawn.inheritVelocity = 0.5f;
    debris.spawn.minimumImpactSpeed = 2.0f;
    debris.basic.localSimulation = false;
    debris.renderCommon.flowMapTextureAssetGuid = {};

    VfxEmitterData slash = NewLayer("layer.slash", "Slash", VfxLayerKind::Shape, 3u);
    FillModules(slash);
    slash.parentEmitterId = group.id;
    slash.spawn.burstTimeline.clear();
    slash.renderShape.type = VfxRenderShapeType::Ring;
    slash.renderShape.billboardMode = VfxBillboardMode::Fixed;
    slash.renderCommon.flowMapTextureAssetGuid = {};
    slash.position.orientAlongPath = true;
    slash.matte = {sparks.id, true, false, false};
    slash.history = {VfxHistoryMode::Trail, 0.3f, 24u, 2.5f, 1.0f, 1.5f, {1.0f, 0.8f, 0.5f, 0.8f}, 2.0f, 6.0f};
    slash.connectTarget = {
        VfxConnectTargetMode::LocalPosition, {}, {0.0f, 1.0f, 2.0f}, 0.5f, 1.0f, 0.1f, 0.1f, true, true};
    slash.meshOutput = {false, {}};
    slash.animationTiming = {1.0f, 0.1f, 1.2f};
    VfxSpecialOutputData afterimage{};
    afterimage.id = "layer.slash.out.afterimage";
    afterimage.type = VfxSpecialOutputType::SkinnedAfterimage;
    afterimage.skinnedAfterimage = {4u, 0.3f, 0.8f, 2.0f, 1.0f, 0.02f, {0.3f, 0.7f, 1.0f, 1.0f}, 1.5f};
    slash.specialOutputs = {afterimage, LightOutput("layer.slash.out.light", false)};
    AddEffects(slash, shapeEffects);
    slash.parameterTracks.push_back({"layer.slash.track.ring", slash.renderShape.id, "ringOuterRadius",
                                     ThreeKeyCurve("layer.slash.track.ring", 0.5f, 1.0f, 2.0f, true)});
    slash.parameterTracks.push_back({"layer.slash.track.mix", slash.effects.front().id, "mix",
                                     ThreeKeyCurve("layer.slash.track.mix", 0.0f, 1.0f, 0.5f, false)});

    VfxEmitterData grade = NewLayer("layer.grade", "Grade", VfxLayerKind::Adjustment, 4u);
    FillModules(grade);
    grade.parentEmitterId = group.id;
    grade.spawn.burstTimeline.clear();
    grade.renderCommon.flowMapTextureAssetGuid = {};
    AddEffects(grade, adjustmentEffects);

    VfxEmitterData fluid = NewLayer("layer.fluid", "Fluid", VfxLayerKind::Fluid, 5u);
    fluid.specialOutputs = {LightOutput("layer.fluid.out.light", true)};
    VfxEmitterData fluidSource = NewLayer("layer.fluid_source", "Fluid Source", VfxLayerKind::FluidSource, 6u);
    fluidSource.parentEmitterId = fluid.id;

    // 入力と層の属性の結び付け（型が合うものだけ）。
    sparks.inputLinks = {
        {"link.sparks.rate", "input.intensity", {sparks.id, sparks.spawn.id, "rateMultiplier"}, 1.0f, 0.0f},
        {"link.sparks.tint", "input.tint", {sparks.id, sparks.color.id, "valueMultiplier"}, 1.0f, 0.0f},
        {"link.sparks.enabled", "input.active", {sparks.id, sparks.basic.id, "enabled"}, 1.0f, 0.0f},
    };
    slash.inputLinks = {
        {"link.slash.radius", "input.intensity", {slash.id, slash.renderShape.id, "ringOuterRadius"}, 1.0f, 0.0f},
    };

    asset.emitters = {group, sparks, debris, slash, grade, fluid, fluidSource};
    return asset;
}

} // namespace HIKARI::VFX

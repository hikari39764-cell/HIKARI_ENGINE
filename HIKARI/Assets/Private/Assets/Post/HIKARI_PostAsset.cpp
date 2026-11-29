#include "Assets/Post/HIKARI_PostAsset.h"
#include "Assets/Post/HIKARI_PostCapabilities.h"

#include <algorithm>
#include <utility>

#include "Core/Content/HIKARI_EngineContentContext.h"
#include "Core/Serialization/Json/HIKARI_JsonFile.h"
#include "Core/Serialization/Json/HIKARI_JsonStrict.h"
#include "Vfx/Parameters/HIKARI_VfxParameterValues.h"
#include "Vfx/Serialization/HIKARI_VfxParameterJson.h"

namespace HIKARI::POST {
namespace {
constexpr BuiltinPostContent kBuiltinPostContent[]{
    {"engine.post.effect.ani", "engine.post.profile.ani", "Ani", "Ani"},
    {"engine.post.effect.crtdy", "engine.post.profile.crtdy", "CRTDY", "CRTDY"},
    {"engine.post.effect.cyber", "engine.post.profile.cyber", "CYBER", "CYBER"},
    {"engine.post.effect.manga", "engine.post.profile.manga", "Manga", "Manga"},
    {"engine.post.effect.pixel", "engine.post.profile.pixel", "Pixel", "Pixel"},
    {"engine.post.effect.painterly", "engine.post.profile.painterly", "Painterly", "Painterly"},
    {"engine.post.effect.sketch", "engine.post.profile.sketch", "Sketch", "Sketch"},
    {"engine.post.effect.outline", "engine.post.profile.outline", "Outline", "Outline"},
    {"engine.post.effect.lens", "engine.post.profile.lens", "Lens", "Lens"},
};

bool ReadPass(const nlohmann::json& node, PostEffectPhase defaultPhase, PostEffectPass& pass, std::string& error,
              const std::string& path) {
    if (!node.is_object()) {
        return JSONSTRICT::Fail(error, path + " must be an object");
    }
    if (!JSONSTRICT::ReadString(node, "name", {}, pass.name, error, path) ||
        !JSONSTRICT::ReadString(node, "programId", {}, pass.programId, error, path) ||
        !JSONSTRICT::ReadString(node, "shaderAssetGuid", {}, pass.shaderAssetGuid.value, error, path) ||
        !JSONSTRICT::ReadString(node, "entryId", "Main", pass.entryId, error, path)) {
        return false;
    }
    if (pass.name.empty() || pass.entryId.empty() || pass.programId.empty() == pass.shaderAssetGuid.value.empty()) {
        return JSONSTRICT::Fail(error, path + " requires name, entryId and exactly one of programId/shaderAssetGuid");
    }
    if (!pass.shaderAssetGuid.value.empty() && !IsValidAssetGuid(pass.shaderAssetGuid.value)) {
        return JSONSTRICT::Fail(error, path + ".shaderAssetGuid must be a project asset GUID");
    }
    std::string phase;
    if (!JSONSTRICT::ReadString(node, "phase", TEXT::EnumToName(kPostEffectPhaseNames, defaultPhase), phase, error,
                                path) ||
        !TEXT::TryParseEnum(kPostEffectPhaseNames, phase, pass.phase)) {
        return JSONSTRICT::Fail(error, path + ".phase must be PreTemporal, Scene or Display");
    }
    return true;
}

bool ReadScreenWarp(const nlohmann::json& node, PostEffectDefinition& effect, std::string& error) {
    PostScreenWarpBinding binding;
    if (!node.is_object()) {
        return JSONSTRICT::Fail(error, "screenWarp must be an object");
    }
    if (!JSONSTRICT::ReadString(node, "strength", {}, binding.strengthParam, error, "screenWarp") ||
        !JSONSTRICT::ReadString(node, "curvature", {}, binding.curvatureParam, error, "screenWarp")) {
        return false;
    }
    if (!FindPostParameter(effect, binding.strengthParam) || !FindPostParameter(effect, binding.curvatureParam)) {
        return JSONSTRICT::Fail(error, "screenWarp must reference declared parameters");
    }
    effect.screenWarp = std::move(binding);
    return true;
}

// inputs の名前に対応する効果の旗（読み書きで同じ対応を使う）。
bool PostEffectDefinition::*InputFlag(PostEffectInput input) noexcept {
    switch (input) {
    case PostEffectInput::SceneDepth: return &PostEffectDefinition::requiresSceneDepth;
    case PostEffectInput::SurfaceFeatureMask: return &PostEffectDefinition::requiresSurfaceFeatureMask;
    case PostEffectInput::ScreenLayers: return &PostEffectDefinition::requiresScreenLayers;
    }
    return nullptr;
}
} // namespace

bool ReadPostEffectDefinition(const nlohmann::json& root, PostEffectDefinition& out, std::string& error) {
    if (!JSONSTRICT::RequireFormatVersion(root, kPostEffectFormatVersion, error)) {
        return false;
    }
    PostEffectDefinition effect;
    if (const auto inputs = root.find("inputs"); inputs != root.end()) {
        if (!inputs->is_array())
            return JSONSTRICT::Fail(error, "inputs must be an array");
        for (const auto& input : *inputs) {
            PostEffectInput kind{};
            if (!input.is_string() || !TEXT::TryParseEnum(kPostEffectInputNames, input.get<std::string>(), kind))
                return JSONSTRICT::Fail(error, "inputs supports SceneDepth, SurfaceFeatureMask and ScreenLayers");
            bool& required = effect.*InputFlag(kind);
            if (required)
                return JSONSTRICT::Fail(error, "inputs lists " + input.get<std::string>() + " more than once");
            required = true;
        }
    }
    std::string phase;
    if (!JSONSTRICT::ReadString(root, "name", {}, effect.name, error, "root") ||
        !JSONSTRICT::ReadString(root, "phase", "Scene", phase, error, "root")) {
        return false;
    }
    PostEffectPhase defaultPhase{};
    if (!TEXT::TryParseEnum(kPostEffectPhaseNames, phase, defaultPhase)) {
        return JSONSTRICT::Fail(error, "root.phase must be PreTemporal, Scene or Display");
    }
    const auto passes = root.find("passes");
    if (passes == root.end() || !passes->is_array() || passes->empty()) {
        return JSONSTRICT::Fail(error, "passes must be a non-empty array");
    }
    for (size_t index = 0; index < passes->size(); ++index) {
        PostEffectPass pass;
        if (!ReadPass((*passes)[index], defaultPhase, pass, error, "passes[" + std::to_string(index) + "]")) {
            return false;
        }
        effect.passes.push_back(std::move(pass));
    }
    if (!VFX::SERIALIZATION::ReadParameterDescriptorsFromJson(root.value("params", nlohmann::json::array()),
                                                              kPostParameterSlotCount, effect.params, error)) {
        return false;
    }
    if (const auto warp = root.find("screenWarp"); warp != root.end() && !ReadScreenWarp(*warp, effect, error)) {
        return false;
    }
    out = std::move(effect);
    return true;
}

bool LoadPostEffectDefinition(const std::filesystem::path& path, PostEffectDefinition& out, std::string& error) {
    nlohmann::json root;
    return SERIALIZATION::JSON::ReadJsonFile(path, root, &error) && ReadPostEffectDefinition(root, out, error);
}

bool ReadPostProfileAsset(const nlohmann::json& root, PostProfileAsset& out, std::string& error) {
    if (!JSONSTRICT::RequireFormatVersion(root, kPostProfileFormatVersion, error)) {
        return false;
    }
    PostProfileAsset profile;
    if (!JSONSTRICT::ReadString(root, "name", profile.name, profile.name, error, "root") ||
        !JSONSTRICT::ReadString(root, "effect", {}, profile.effectId, error, "root")) {
        return false;
    }
    if (profile.effectId.empty()) {
        return JSONSTRICT::Fail(error, "root.effect is required");
    }
    const auto values = root.find("values");
    if (values != root.end()) {
        if (!values->is_object()) {
            return JSONSTRICT::Fail(error, "values must be an object");
        }
        for (const auto& [key, node] : values->items()) {
            PostParameterValue value{};
            if (!node.is_array() || node.empty() || node.size() > 4u) {
                return JSONSTRICT::Fail(error, "values." + key + " must be an array of one to four numbers");
            }
            for (size_t index = 0; index < node.size(); ++index) {
                if (!node[index].is_number() || !JSONSTRICT::IsFloatRange(node[index].get<double>())) {
                    return JSONSTRICT::Fail(error, "values." + key + " must contain finite numbers");
                }
                value[index] = node[index].get<float>();
            }
            profile.values.emplace(key, value);
        }
    }
    out = std::move(profile);
    return true;
}

nlohmann::json WritePostProfileAsset(const PostProfileAsset& profile) {
    nlohmann::json values = nlohmann::json::object();
    for (const auto& [key, value] : profile.values) {
        values[key] = nlohmann::json::array({value[0], value[1], value[2], value[3]});
    }
    return {
        {"formatVersion", kPostProfileFormatVersion},
        {"name", profile.name},
        {"effect", profile.effectId},
        {"values", std::move(values)},
    };
}

bool LoadPostProfileAsset(const std::filesystem::path& path, PostProfileAsset& out, std::string& error) {
    nlohmann::json root;
    return SERIALIZATION::JSON::ReadJsonFile(path, root, &error) && ReadPostProfileAsset(root, out, error);
}

bool SavePostProfileAsset(const std::filesystem::path& path, const PostProfileAsset& profile, std::string& error) {
    return SERIALIZATION::JSON::WriteJsonFile(path, WritePostProfileAsset(profile), &error);
}

std::vector<AssetDependencyDesc> CollectPostProfileDependencies(const PostProfileAsset& profile) {
    if (profile.effectId.empty() || profile.effectId.starts_with(kBuiltinPostEffectPrefix)) {
        return {};
    }
    return {{AssetGuid{profile.effectId}, {}, "PostProfile.Effect"}};
}

std::vector<AssetDependencyDesc> CollectPostEffectDependencies(const PostEffectDefinition& effect) {
    std::vector<AssetDependencyDesc> dependencies;
    for (const auto& pass : effect.passes) {
        if (pass.shaderAssetGuid.IsValid() &&
            std::none_of(dependencies.begin(), dependencies.end(),
                         [&](const auto& dependency) { return dependency.guid == pass.shaderAssetGuid; }))
            dependencies.push_back({pass.shaderAssetGuid, {}, "PostEffect.Shader"});
    }
    return dependencies;
}

bool ValidatePostProfileValues(const PostProfileAsset& profile, const PostEffectDefinition& effect,
                               std::string& error) {
    for (const auto& [key, value] : profile.values) {
        if (!FindPostParameter(effect, key)) {
            return JSONSTRICT::Fail(error, "post profile value '" + key + "' is not a parameter of " + effect.name);
        }
    }
    return true;
}

std::span<const BuiltinPostContent> GetBuiltinPostContent() noexcept { return kBuiltinPostContent; }

std::filesystem::path ResolveBuiltinPostEffectPath(std::string_view effectId) {
    for (const BuiltinPostContent& content : kBuiltinPostContent) {
        if (content.effectId == effectId) {
            return CONTENT::GetEngineContentContext().Resolve(std::filesystem::path("Post") / "Effects" /
                                                              (std::string(content.fileStem) + ".hposteffect"));
        }
    }
    return {};
}

std::filesystem::path ResolveBuiltinPostProfilePath(std::string_view profileId) {
    for (const BuiltinPostContent& content : kBuiltinPostContent) {
        if (content.profileId == profileId) {
            return CONTENT::GetEngineContentContext().Resolve(std::filesystem::path("Post") / "Profiles" /
                                                              (std::string(content.fileStem) + ".hpostprofile"));
        }
    }
    return {};
}

namespace {
using Json = nlohmann::json;

Json ParameterComponents(const float* values, size_t count) {
    Json out = Json::array();
    for (size_t index = 0; index < count; ++index) {
        out.push_back(values[index]);
    }
    return out;
}

constexpr std::string_view kProfileRules[]{
    "A .hpostprofile file is JSON: formatVersion (must equal profileFile.formatVersion), name, effect (an effect id from "
    "effects[].id, or the GUID of a project .hposteffect) and values.",
    "values maps parameter keys of that effect to arrays of one to four finite numbers; give as many numbers as the "
    "parameter has components. A key that is not a parameter of the effect is rejected; omitted keys use the effect's "
    "default.",
    "post.profile.edit clamps values into the declared min and max; a hand-written file is used as written, so keep "
    "its values inside min and max.",
    "Engine profiles (engine.post.profile.*) are read-only. Make a project profile with post.profile.create (copies "
    "an existing one) or save a .hpostprofile file in the project's Assets folder.",
    "A scene applies profiles through its render style, which stacks post layers in order: select the style with "
    "environment.edit {\"patch\":{\"renderStyle\":\"<id>\"}} and edit a project style's layers with renderstyle.edit. "
    "post.query lists the profiles, effects and the scene's current layers.",
};
} // namespace

Json DescribePostParameters(const PostEffectDefinition& effect, const PostProfileAsset* profile) {
    Json parameters = Json::array();
    for (const VFX::ParamDesc& param : effect.params) {
        const size_t count = VFX::GetParameterComponentCount(param.type);
        Json entry = Json::object();
        entry["key"] = param.key;
        entry["label"] = param.label;
        entry["components"] = count;
        entry["default"] = ParameterComponents(param.defaultValues, count);
        entry["min"] = ParameterComponents(param.minValues, count);
        entry["max"] = ParameterComponents(param.maxValues, count);
        if (profile != nullptr) {
            entry["value"] = ParameterComponents(GetPostParameterValue(param, profile).data(), count);
        }
        parameters.push_back(std::move(entry));
    }
    return parameters;
}

Json DescribePostCapabilities() {
    Json capabilities = Json::object();
    capabilities["schema"] = "hikari.post.capabilities";
    capabilities["schemaVersion"] = 1;
    capabilities["summary"] =
        "The engine's built-in full-screen post effects and their parameters (key, components, default, range), the "
        ".hpostprofile file format and how a scene applies a profile. Effects declare their parameters in "
        ".hposteffect files; this list is read from them. Project-defined effects are not listed here: post.query "
        "lists them in the editor.";
    Json rules = Json::array();
    for (const std::string_view rule : kProfileRules) {
        rules.push_back(rule);
    }

    const bool contentOpen = CONTENT::GetEngineContentContext().IsOpen();
    Json effects = Json::array();
    PostProfileAsset example{};
    example.name = "Example";
    for (const BuiltinPostContent& content : kBuiltinPostContent) {
        Json entry = Json::object();
        entry["id"] = content.effectId;
        entry["profileId"] = content.profileId;
        entry["name"] = content.displayName;
        PostEffectDefinition effect{};
        std::string error = "engine content is not open";
        const bool loaded =
            contentOpen && LoadPostEffectDefinition(ResolveBuiltinPostEffectPath(content.effectId), effect, error);
        entry["available"] = loaded;
        if (!loaded) {
            entry["error"] = error;
        } else {
            Json passes = Json::array();
            for (const PostEffectPass& pass : effect.passes) {
                passes.push_back(
                    Json{{"name", pass.name}, {"phase", TEXT::EnumToName(kPostEffectPhaseNames, pass.phase)}});
            }
            entry["passes"] = std::move(passes);
            Json inputs = Json::array();
            for (const auto& input : kPostEffectInputNames) {
                if (effect.*InputFlag(input.value))
                    inputs.push_back(input.name);
            }
            entry["inputs"] = std::move(inputs);
            if (effect.screenWarp) {
                entry["screenWarp"] = Json{{"strength", effect.screenWarp->strengthParam},
                                           {"curvature", effect.screenWarp->curvatureParam}};
            }
            entry["parameters"] = DescribePostParameters(effect, nullptr);
            PostProfileAsset profile{};
            std::string profileError{};
            if (LoadPostProfileAsset(ResolveBuiltinPostProfilePath(content.profileId), profile, profileError)) {
                entry["profile"] = WritePostProfileAsset(profile);
            } else {
                entry["profileError"] = profileError;
            }
            if (example.effectId.empty() && !effect.params.empty()) {
                example.effectId = std::string(content.effectId);
                SetPostParameterValue(effect.params.front(), example,
                                      GetPostParameterValue(effect.params.front(), nullptr));
            }
        }
        effects.push_back(std::move(entry));
    }
    capabilities["effects"] = std::move(effects);

    Json profileFile = Json::object();
    profileFile["extension"] = ".hpostprofile";
    profileFile["formatVersion"] = kPostProfileFormatVersion;
    profileFile["rules"] = std::move(rules);
    if (!example.effectId.empty()) {
        profileFile["example"] = WritePostProfileAsset(example);
    }
    capabilities["profileFile"] = std::move(profileFile);
    return capabilities;
}

} // namespace HIKARI::POST

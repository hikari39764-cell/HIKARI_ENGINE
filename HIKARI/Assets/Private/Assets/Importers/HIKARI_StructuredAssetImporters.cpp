#include "Assets/Environment/HIKARI_EnvironmentAsset.h"
#include "Assets/Importers/HIKARI_StructuredAssetImporters.h"
#include "Assets/Importers/HIKARI_AssetImporterRegistry.h"
#include "RenderContracts/Color/HIKARI_ColorLutAsset.h"
#include "Assets/Lighting/HIKARI_IesProfileAsset.h"
#include "Assets/Post/HIKARI_PostAsset.h"
#include "Assets/RenderStyle/HIKARI_RenderStyleAsset.h"
#include "Core/Serialization/Json/HIKARI_JsonFile.h"
#include "Core/Text/HIKARI_UtfPath.h"
#include "Project/Paths/HIKARI_ProjectPath.h"
#include <array>
#include <cstring>
#include <fstream>
#include <unordered_set>

namespace HIKARI {
namespace {
using ImporterKind = ASSETS::SEMANTICS::AssetImporterKind;

class StructuredAssetImporter final : public IAssetImporter {
public:
    StructuredAssetImporter(ImporterKind kind, const char* loader, StructuredAssetImportFunction import)
        : kind_(kind), loader_(loader), import_(import) {}
    ImporterKind GetImporterKind() const noexcept override { return kind_; }
    AssetMeta CreateDefaultMeta(const std::filesystem::path& path, const AssetGuid& guid) const override {
        auto meta = ASSETS::SEMANTICS::MakeBaseAssetMeta(path, guid, kind_);
        if (loader_)
            meta.importSettingsJson = nlohmann::json{{"runtimeLoader", loader_}, {"sourceAuthoritative", true}}.dump(2);
        return meta;
    }
    AssetImportResult Import(const AssetRecord& record, const AssetImportContext& context) override {
        const auto path = record.sourcePath.is_absolute()
                              ? record.sourcePath
                              : (context.projectRoot / record.sourcePath).lexically_normal();
        try {
            AssetImportResult result = import_(path, record.guid);
            // 取り込み器は絶対パスで依存を返してよい。記録は project 相対にそろえる。
            for (AssetDependencyDesc& dependency : result.dependencies) {
                const std::filesystem::path dependencyPath = TEXT::PathFromUtf8(dependency.path);
                if (dependencyPath.is_absolute())
                    dependency.path =
                        TEXT::PathToUtf8(PROJECT_PATHS::MakeProjectRelativePath(context.projectRoot, dependencyPath));
            }
            return result;
        } catch (const nlohmann::json::exception& error) {
            AssetImportResult result;
            result.message = std::string("Malformed asset: ") + error.what();
            return result;
        }
    }

private:
    ImporterKind kind_;
    const char* loader_;
    StructuredAssetImportFunction import_;
};

// モジュールの資産：JSON として読めることを確かめ、値の中の GUID を依存として集める。
void CollectJsonGuids(const nlohmann::json& node, std::unordered_set<std::string>& outGuids) {
    if (node.is_string()) {
        if (const std::string& text = node.get_ref<const std::string&>(); IsValidAssetGuid(text)) {
            outGuids.insert(text);
        }
    } else if (node.is_structured()) {
        for (const nlohmann::json& child : node) {
            CollectJsonGuids(child, outGuids);
        }
    }
}

AssetImportResult ImportModuleAsset(const std::filesystem::path& path, const AssetGuid& guid) {
    AssetImportResult result;
    nlohmann::json document;
    std::string error;
    result.success = SERIALIZATION::JSON::ReadJsonFile(path, document, &error);
    result.message = result.success ? "Module asset validated" : "Module asset is not readable JSON: " + error;
    if (!result.success) {
        return result;
    }
    std::unordered_set<std::string> guids;
    CollectJsonGuids(document, guids);
    guids.erase(guid.value);
    for (const std::string& reference : guids) {
        result.dependencies.push_back({AssetGuid{reference}, {}, "ModuleAsset.Reference"});
    }
    const auto* type = ASSETS::SEMANTICS::FindModuleAssetTypeForPath(path);
    result.diagnosticsJson =
        nlohmann::json{{"kind", "ModuleAsset"}, {"typeId", type != nullptr ? type->typeId : std::string{}}}.dump();
    return result;
}

AssetImportResult ImportPostEffect(const std::filesystem::path& sourcePath, const AssetGuid&) {
    AssetImportResult result;
    POST::PostEffectDefinition effect;
    result.success = POST::LoadPostEffectDefinition(sourcePath, effect, result.message);
    if (result.success) {
        result.message = "Post effect validated";
        result.dependencies = POST::CollectPostEffectDependencies(effect);
    }
    result.diagnosticsJson = nlohmann::json{
        {"valid", result.success},
        {"passCount", effect.passes.size()},
        {"parameterCount",
         effect.params.size()}}.dump();
    return result;
}

AssetImportResult ImportPostProfile(const std::filesystem::path& sourcePath, const AssetGuid&) {
    AssetImportResult result;
    POST::PostProfileAsset profile;
    result.success = POST::LoadPostProfileAsset(sourcePath, profile, result.message);
    if (result.success) {
        result.message = "Post profile validated";
        result.dependencies = POST::CollectPostProfileDependencies(profile);
    }
    result.diagnosticsJson =
        nlohmann::json{{"valid", result.success}, {"effect", profile.effectId}, {"valueCount", profile.values.size()}}
            .dump();
    return result;
}

AssetImportResult ImportEnvironment(const std::filesystem::path& sourcePath, const AssetGuid&) {
    AssetImportResult result;
    ENVIRONMENT::EnvironmentProfileAsset asset;
    result.success = ENVIRONMENT::LoadEnvironmentProfileAsset(sourcePath, asset, result.message);
    if (result.success) {
        result.message = "Environment profile validated";
        result.dependencies = ENVIRONMENT::CollectEnvironmentProfileDependencies(asset);
    }
    result.diagnosticsJson = nlohmann::json{{"valid", result.success}, {"name", asset.name}}.dump();
    return result;
}

AssetImportResult ImportRenderStyle(const std::filesystem::path& sourcePath, const AssetGuid&) {
    AssetImportResult result;
    RENDERSTYLE::RenderStyleAsset style;
    result.success = RENDERSTYLE::LoadRenderStyleAsset(sourcePath, style, result.message);
    if (result.success) {
        result.message = "Render style validated";
        result.dependencies = RENDERSTYLE::CollectRenderStyleDependencies(style);
    }
    result.diagnosticsJson =
        nlohmann::json{{"valid", result.success}, {"name", style.name}, {"postLayerCount", style.post.size()}}.dump();
    return result;
}

AssetImportResult ImportColorLut(const std::filesystem::path& sourcePath, const AssetGuid&) {
    AssetImportResult result;
    ASSETS::COLOR::ColorLutAsset lut;
    result.success = ASSETS::COLOR::LoadColorLutAsset(sourcePath, lut, result.message);
    if (result.success) {
        result.message = "Color LUT validated";
    }
    result.diagnosticsJson = nlohmann::json{{"valid", result.success}, {"title", lut.title}, {"size", lut.size}}.dump();
    return result;
}

AssetImportResult ImportLightProfile(const std::filesystem::path& sourcePath, const AssetGuid&) {
    AssetImportResult result;
    ASSETS::LIGHTING::IesProfileAsset profile;
    result.success = ASSETS::LIGHTING::LoadIesProfileAsset(sourcePath, profile, result.message);
    if (result.success) {
        result.message = "IES light profile validated";
    }
    result.diagnosticsJson = nlohmann::json{
        {"valid", result.success},
        {"verticalAngles", profile.verticalAngles.size()},
        {"horizontalAngles", profile.horizontalAngles.size()},
        {"maximumCandela",
         profile.maximumCandela}}.dump();
    return result;
}

AssetImportResult ImportWeather(const std::filesystem::path& sourcePath, const AssetGuid&) {
    AssetImportResult result;
    ENVIRONMENT::WeatherPresetAsset asset;
    result.success = ENVIRONMENT::LoadWeatherPresetAsset(sourcePath, asset, result.message);
    if (result.success) {
        result.message = "Weather preset validated";
    }
    result.diagnosticsJson = nlohmann::json{{"valid", result.success}, {"name", asset.name}}.dump();
    return result;
}
// 音声：元の文件をそのまま使い、取り込みでは中身が読める形式かだけを頭の数バイトで確かめる。
AssetImportResult ImportAudio(const std::filesystem::path& sourcePath, const AssetGuid&) {
    AssetImportResult result;
    std::array<unsigned char, 12> head{};
    std::ifstream input(sourcePath, std::ios::binary);
    input.read(reinterpret_cast<char*>(head.data()), static_cast<std::streamsize>(head.size()));
    const auto read = static_cast<size_t>(input.gcount());
    const auto starts = [&](const char* magic, size_t offset) {
        const size_t length = std::strlen(magic);
        return read >= offset + length && std::memcmp(head.data() + offset, magic, length) == 0;
    };
    std::string format;
    if (starts("RIFF", 0) && starts("WAVE", 8))
        format = "wav";
    else if (starts("ID3", 0) || (read >= 2 && head[0] == 0xFF && (head[1] & 0xE0) == 0xE0))
        format = "mp3";
    else if (starts("OggS", 0))
        format = "ogg";
    else if (starts("fLaC", 0))
        format = "flac";
    std::error_code error;
    const auto bytes = std::filesystem::file_size(sourcePath, error);
    result.success = !format.empty() && !error && bytes > 0;
    result.message = result.success
                         ? "Audio file validated"
                         : "Audio file is not a readable wav, mp3, ogg or flac: " + sourcePath.generic_string();
    result.diagnosticsJson = nlohmann::json{{"valid", result.success},
                                            {"format", format},
                                            {"bytes", error ? 0 : static_cast<uint64_t>(bytes)}}
                                 .dump();
    return result;
}
} // namespace

void RegisterStructuredAssetImporter(AssetImporterRegistry& registry, ImporterKind kind, const char* runtimeLoader,
                                     StructuredAssetImportFunction import) {
    registry.Register(std::make_unique<StructuredAssetImporter>(kind, runtimeLoader, import));
}

void RegisterStructuredAssetImporters(AssetImporterRegistry& registry) {
    const auto add = [&](ImporterKind kind, const char* loader, StructuredAssetImportFunction import) {
        RegisterStructuredAssetImporter(registry, kind, loader, import);
    };
    add(ImporterKind::PostEffect, nullptr, ImportPostEffect);
    add(ImporterKind::PostProfile, nullptr, ImportPostProfile);
    add(ImporterKind::Environment, nullptr, ImportEnvironment);
    add(ImporterKind::Weather, nullptr, ImportWeather);
    add(ImporterKind::RenderStyle, nullptr, ImportRenderStyle);
    add(ImporterKind::ColorLut, nullptr, ImportColorLut);
    add(ImporterKind::LightProfile, nullptr, ImportLightProfile);
    add(ImporterKind::Audio, nullptr, ImportAudio);
    add(ImporterKind::ModuleAsset, nullptr, ImportModuleAsset);
}
} // namespace HIKARI

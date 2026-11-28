#include "Assets/Semantics/HIKARI_AssetSourceSemantics.h"
#include "Core/Text/HIKARI_EnumNames.h"

#include <array>
#include <algorithm>
#include <cctype>
#include <string>
#include <utility>
#include <vector>

#include "Core/Text/HIKARI_AsciiCase.h"
#include "Core/Text/HIKARI_UtfPath.h"

namespace HIKARI::ASSETS::SEMANTICS {
std::filesystem::path MakeSourceMetaPath(const std::filesystem::path& sourceMetaRoot,
                                         const std::filesystem::path& relativeSource) {
    if (sourceMetaRoot.empty() || relativeSource.empty()) {
        return {};
    }

    std::filesystem::path metaPath = sourceMetaRoot / relativeSource;
    metaPath += kSourceMetaSuffix;
    return metaPath.lexically_normal();
}

std::filesystem::path MakeArtifactManifestPath(const std::filesystem::path& libraryRoot, const std::string& guid) {
    if (libraryRoot.empty() || guid.empty()) {
        return {};
    }
    return (libraryRoot / "AssetDatabase" / "Artifacts" / (guid + ".artifact.json")).lexically_normal();
}

std::filesystem::path MakeSceneCellDirectoryPath(const std::filesystem::path& scenePath) {
    std::string stem = TEXT::PathToUtf8(scenePath.filename());
    constexpr std::string_view kSceneJsonSuffix = ".scene.json";
    if (TEXT::ToLowerAsciiCopy(stem).ends_with(kSceneJsonSuffix)) {
        stem.resize(stem.size() - kSceneJsonSuffix.size());
    } else {
        stem = TEXT::PathToUtf8(scenePath.stem());
    }
    return scenePath.parent_path() / TEXT::PathFromUtf8(stem + std::string(kSceneCellDirectorySuffix));
}

bool IsSceneCellDirectoryName(std::string_view lowerName) noexcept {
    return lowerName.size() > kSceneCellDirectorySuffix.size() && lowerName.ends_with(kSceneCellDirectorySuffix);
}

std::string MakeAssetFileStem(std::string value, std::string_view fallback) {
    // 英数字・-・_ と UTF-8 の多バイト文字（漢字・かな）は残し、文件名に使えない ASCII の記号と空白は _ にする。
    for (char& character : value) {
        const auto byte = static_cast<unsigned char>(character);
        if (byte < 0x80u && !std::isalnum(byte) && character != '-' && character != '_')
            character = '_';
    }
    value.erase(
        std::unique(value.begin(), value.end(), [](char left, char right) { return left == '_' && right == '_'; }),
        value.end());
    const bool named = std::any_of(value.begin(), value.end(), [](char character) { return character != '_'; });
    return named ? value : std::string(fallback);
}

namespace {

constexpr std::array<AssetImporterSemantics, static_cast<size_t>(AssetImporterKind::Count)> kImporterSemantics{{
    {
        AssetImporterKind::SkyCubemap,
        AssetType::Sky,
        "SkyCubemapImporter",
        3u,
        ".dds under an Assets/Skies or Assets/Sky directory",
    },
    {
        AssetImporterKind::Texture,
        AssetType::Texture,
        "TextureImporter",
        8u,
        ".png, .jpg, .jpeg, .tga, .bmp, .dds, .hdr",
    },
    {AssetImporterKind::Sprite, AssetType::Sprite, "SpriteAssetImporter", 1u, ".hsprite"},
    {AssetImporterKind::SpriteMaterial, AssetType::SpriteMaterial, "SpriteMaterialImporter", 1u, ".hspritematerial"},
    {
        AssetImporterKind::Model,
        AssetType::Model,
        "ModelImporter",
        // 49: FBX などの Assimp 取り込みはファイルの単位を米へ直す（cm 単位の FBX が 100 倍の大きさになっていた）。蒙皮網格の
        // 節点の変換を頂点と逆バインドへ焼く（網格の節点が原点に無い人物が二重に動いて浮いていた）。
        // 50: glTF の蒙皮図元を蒙皮の顶点布局で読む（静的と見なされて光照贴图 UV の展開で顶点と索引が書き換わり、蒙皮顶点と
        // 合わなくなって簇几何の LOD が範囲外へ書き、描画も崩れていた）。glTF も蒙皮網格の節点の変換を焼く。
        // 51: GLB/VRM を読む。bufferView・data URI の埋め込み画像を材質での用途に合わせて HTEX へ焼く（以前は貼り絵が抜けていた）。
        // 52: glTF の形態目標を読み、HMODEL 8 と簇几何（hcmesh 17）へ差分を焼く（以前は基本形だけだった）。
        // 53: hcmesh 18（形態目標の表面の記録に簇頂点の範囲、表面の範囲に形態目標の番号）。
        // 54: HMODEL 9（VRM の表情）。
        // 55: HMODEL 10（VRM の摆動骨）。
        // 56: hcmesh 19（0〜1 に収まる UV を unorm16 で持つ）。
        // 57: HMODEL 11（glTF の拡張の原文とモジュールの処理器の資料）。
        // 58: VRM の表情と摆動骨を核心で読まない（モジュールの取り込み処理器が出す）。
        // 59: HMODEL 12（材質の漫反射の応答）。
        59u,
        ".gltf, .glb, .vrm, .obj, .fbx",
    },
    {
        AssetImporterKind::Scene,
        AssetType::Scene,
        "SceneAssetImporter",
        3u,
        ".hscene, .scene.json, or JSON under Assets/Scenes",
    },
    {AssetImporterKind::Prefab, AssetType::Prefab, "PrefabAssetImporter", 1u, ".hprefab"},
    {
        AssetImporterKind::Sequence,
        AssetType::Sequence,
        "SequenceAssetImporter",
        3u,
        ".hsequence",
    },
    {
        AssetImporterKind::AnimationStateMachine,
        AssetType::AnimationStateMachine,
        "AnimationStateMachineAssetImporter",
        2u,
        ".hanimsm",
    },
    {
        AssetImporterKind::Dialogue,
        AssetType::Dialogue,
        "DialogueAssetImporter",
        4u,
        ".hdialogue",
    },
    {
        AssetImporterKind::Material,
        AssetType::Material,
        "MaterialImporter",
        // 9：模块の着色の類の材質は類の引数・資源を全部 program に持ち、烹饪した類を記録する（類が変われば取り込み直す）。
        9u,
        ".material.json",
    },
    {
        AssetImporterKind::ModelMaterialBinding,
        AssetType::ModelMaterialBinding,
        "ModelMaterialBindingImporter",
        1u,
        ".hmodelmaterial",
    },
    {
        AssetImporterKind::VfxEffect,
        AssetType::VfxEffect,
        "VfxAssetImporter",
        // HVFXC v38：網格出力は粒子 pass の Model 形状（模型は依存に入る）。kHvfxcFormatVersion と一緒に上げる。
        28u,
        ".hvfx",
    },
    {
        AssetImporterKind::Shader,
        AssetType::Shader,
        "ShaderImporter",
        // 2: 引擎の外の着色器は公开着色层（HIKARI/）だけを include できる。旧い産物を全部烹饪し直して規則を通す。
        // 3: 読んだ引擎の頭を取り込みの入力に記録する（引擎を更新すると取り込み直す）。記録の無い旧い産物を烹饪し直す。
        3u,
        ".hshader under Assets/Shaders",
    },
    {AssetImporterKind::GameplayCamera, AssetType::GameplayCamera, "GameplayCameraAssetImporter", 1u, ".hcamera"},
    {AssetImporterKind::Font, AssetType::Font, "FontAssetImporter", 2u, ".ttf, .otf, .ttc"},
    {AssetImporterKind::TextStyle, AssetType::TextStyle, "TextStyleAssetImporter", 1u, ".htextstyle"},
    {AssetImporterKind::PostEffect, AssetType::PostEffect, "PostEffectAssetImporter", 2u, ".hposteffect"},
    {AssetImporterKind::PostProfile, AssetType::PostProfile, "PostProfileAssetImporter", 2u, ".hpostprofile"},
    {AssetImporterKind::Environment, AssetType::Environment, "EnvironmentAssetImporter", 1u, ".henvironment"},
    {AssetImporterKind::Weather, AssetType::Weather, "WeatherAssetImporter", 1u, ".hweather"},
    {AssetImporterKind::RenderStyle, AssetType::RenderStyle, "RenderStyleAssetImporter", 1u, ".hrenderstyle"},
    {AssetImporterKind::ColorLut, AssetType::ColorLut, "ColorLutAssetImporter", 1u, ".cube"},
    {AssetImporterKind::LightProfile, AssetType::LightProfile, "LightProfileAssetImporter", 1u, ".ies"},
    {AssetImporterKind::Audio, AssetType::Audio, "AudioAssetImporter", 1u, ".wav, .mp3, .ogg, .flac"},
    {AssetImporterKind::ModuleAsset, AssetType::ModuleAsset, "ModuleAssetImporter", 1u,
     "extensions registered by a module"},
}};

static_assert(
    [] {
        for (size_t i = 0; i < kImporterSemantics.size(); ++i)
            if (static_cast<size_t>(kImporterSemantics[i].kind) != i)
                return false;
        return true;
    }(),
    "Importer semantics must match AssetImporterKind ordering");

bool IsSkyDirectoryPath(const std::filesystem::path& path) {
    for (const std::filesystem::path& part : path) {
        const std::string name = TEXT::ToLowerAsciiCopy(TEXT::PathToUtf8(part));
        if (name == "skies" || name == "sky") {
            return true;
        }
    }
    return false;
}

bool IsTextureExtension(std::string_view extension) noexcept {
    return extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".tga" ||
           extension == ".bmp" || extension == ".dds" || extension == ".hdr";
}

// 音声は元の文件のまま鳴らす（XAudio2 / Media Foundation が読める形式）。
bool IsAudioExtension(std::string_view extension) noexcept {
    return extension == ".wav" || extension == ".mp3" || extension == ".ogg" || extension == ".flac";
}

bool IsModelExtension(std::string_view extension) noexcept {
    return extension == ".gltf" || extension == ".glb" || extension == ".vrm" || extension == ".obj" ||
           extension == ".fbx";
}

bool IsScenePath(const std::string& lowerPath, const std::string& lowerFilename, std::string_view extension) noexcept {
    return extension == ".hscene" || lowerFilename.ends_with(".scene.json") ||
           (extension == ".json" && lowerPath.find("assets/scenes/") != std::string::npos);
}

bool IsShaderSourcePath(const std::string& lowerPath) noexcept { return lowerPath.rfind("assets/shaders/", 0u) == 0u; }

} // namespace

constexpr TEXT::EnumName<AssetType> kAssetTypeNames[] = {
    {AssetType::Model, "Model"},
    {AssetType::Scene, "Scene"},
    {AssetType::Prefab, "Prefab"},
    {AssetType::Sky, "Sky"},
    {AssetType::Texture, "Texture"},
    {AssetType::Sprite, "Sprite"},
    {AssetType::SpriteMaterial, "SpriteMaterial"},
    {AssetType::Material, "Material"},
    {AssetType::Animation, "Animation"},
    {AssetType::Particle, "Particle"},
    {AssetType::VfxEffect, "VfxEffect"},
    {AssetType::Font, "Font"},
    {AssetType::TextStyle, "TextStyle"},
    {AssetType::PostEffect, "PostEffect"},
    {AssetType::PostProfile, "PostProfile"},
    {AssetType::Environment, "Environment"},
    {AssetType::Weather, "Weather"},
    {AssetType::RenderStyle, "RenderStyle"},
    {AssetType::ColorLut, "ColorLut"},
    {AssetType::LightProfile, "LightProfile"},
    {AssetType::GameplayCamera, "GameplayCamera"},
    {AssetType::Sequence, "Sequence"},
    {AssetType::AnimationStateMachine, "AnimationStateMachine"},
    {AssetType::Dialogue, "Dialogue"},
    {AssetType::ModelMaterialBinding, "ModelMaterialBinding"},
    {AssetType::Shader, "Shader"},
    {AssetType::Audio, "Audio"},
    {AssetType::ModuleAsset, "ModuleAsset"},
    {AssetType::Unknown, "Unknown"},
};
std::string_view ToString(AssetType type) noexcept { return TEXT::EnumToName(kAssetTypeNames, type, "Unknown"); }

AssetType ParseAssetType(std::string_view text) noexcept {
    return TEXT::ParseEnum(kAssetTypeNames, text, AssetType::Unknown);
}

const AssetImporterSemantics& GetAssetImporterSemantics(AssetImporterKind kind) noexcept {
    const size_t index = static_cast<size_t>(kind);
    if (index < kImporterSemantics.size()) {
        return kImporterSemantics[index];
    }
    return kImporterSemantics[static_cast<size_t>(AssetImporterKind::Texture)];
}

const AssetImporterSemantics* FindDefaultAssetImporterSemantics(AssetType assetType) noexcept {
    for (const AssetImporterSemantics& semantics : kImporterSemantics) {
        if (semantics.assetType == assetType) {
            return &semantics;
        }
    }
    return nullptr;
}

const AssetImporterSemantics* ResolveAssetSourceSemantics(const std::filesystem::path& sourcePath) {
    const std::string extension = TEXT::ToLowerAsciiCopy(TEXT::PathToUtf8(sourcePath.extension()));
    const std::string filename = TEXT::ToLowerAsciiCopy(TEXT::PathToUtf8(sourcePath.filename()));
    const std::string genericPath = TEXT::ToLowerAsciiCopy(TEXT::PathToUtf8(sourcePath));

    AssetImporterKind kind = AssetImporterKind::Count;
    if (extension == ".dds" && IsSkyDirectoryPath(sourcePath)) {
        kind = AssetImporterKind::SkyCubemap;
    } else if (IsTextureExtension(extension)) {
        kind = AssetImporterKind::Texture;
    } else if (extension == ".hsprite") {
        kind = AssetImporterKind::Sprite;
    } else if (extension == ".hspritematerial") {
        kind = AssetImporterKind::SpriteMaterial;
    } else if (IsModelExtension(extension)) {
        kind = AssetImporterKind::Model;
    } else if (IsScenePath(genericPath, filename, extension)) {
        kind = AssetImporterKind::Scene;
    } else if (extension == ".hprefab") {
        kind = AssetImporterKind::Prefab;
    } else if (extension == ".ttf" || extension == ".otf" || extension == ".ttc") {
        kind = AssetImporterKind::Font;
    } else if (IsAudioExtension(extension)) {
        kind = AssetImporterKind::Audio;
    } else if (extension == ".htextstyle") {
        kind = AssetImporterKind::TextStyle;
    } else if (extension == ".hcamera") {
        kind = AssetImporterKind::GameplayCamera;
    } else if (extension == ".hposteffect") {
        kind = AssetImporterKind::PostEffect;
    } else if (extension == ".hpostprofile") {
        kind = AssetImporterKind::PostProfile;
    } else if (extension == ".henvironment") {
        kind = AssetImporterKind::Environment;
    } else if (extension == ".hweather") {
        kind = AssetImporterKind::Weather;
    } else if (extension == ".hrenderstyle") {
        kind = AssetImporterKind::RenderStyle;
    } else if (extension == ".cube") {
        kind = AssetImporterKind::ColorLut;
    } else if (extension == ".ies") {
        kind = AssetImporterKind::LightProfile;
    } else if (extension == ".hsequence") {
        kind = AssetImporterKind::Sequence;
    } else if (extension == ".hanimsm") {
        kind = AssetImporterKind::AnimationStateMachine;
    } else if (extension == ".hdialogue") {
        kind = AssetImporterKind::Dialogue;
    } else if (genericPath.ends_with(".material.json")) {
        kind = AssetImporterKind::Material;
    } else if (extension == ".hmodelmaterial") {
        kind = AssetImporterKind::ModelMaterialBinding;
    } else if (extension == ".hvfx") {
        kind = AssetImporterKind::VfxEffect;
    } else if (extension == ".hshader" && IsShaderSourcePath(genericPath)) {
        kind = AssetImporterKind::Shader;
    } else if (FindModuleAssetTypeForPath(sourcePath) != nullptr) {
        kind = AssetImporterKind::ModuleAsset;
    }

    return kind == AssetImporterKind::Count ? nullptr : &GetAssetImporterSemantics(kind);
}

namespace {
std::vector<ModuleAssetTypeDesc>& ModuleAssetTypes() {
    static std::vector<ModuleAssetTypeDesc> types{};
    return types;
}
} // namespace

static bool AddModuleAssetType(ModuleAssetTypeDesc desc, std::string& outError) {
    desc.extension = TEXT::ToLowerAsciiCopy(desc.extension);
    if (desc.typeId.empty() || desc.extension.size() < 2u || desc.extension.front() != '.') {
        outError = "A module asset type needs a type id and an extension such as .hscatter.";
        return false;
    }
    for (const ModuleAssetTypeDesc& existing : ModuleAssetTypes()) {
        if (existing.extension != desc.extension && existing.typeId != desc.typeId) {
            continue;
        }
        if (existing.extension == desc.extension && existing.typeId == desc.typeId) {
            return true;
        }
        outError = "Module asset type " + desc.typeId + " conflicts with " + existing.typeId + " (" +
                   existing.extension + ").";
        return false;
    }
    // 引擎の資産の判定は登記表より先に走るので、重なる拡張子は黙って無視される前に断る。
    const std::filesystem::path probe = std::filesystem::path("probe" + desc.extension);
    if (ResolveAssetSourceSemantics(probe) != nullptr) {
        outError = "Extension " + desc.extension + " already belongs to an engine asset type.";
        return false;
    }
    ModuleAssetTypes().push_back(std::move(desc));
    return true;
}

void ReplaceModuleAssetTypes(std::vector<ModuleAssetTypeDesc> types, std::vector<std::string>& outErrors) {
    ModuleAssetTypes().clear();
    for (ModuleAssetTypeDesc& type : types) {
        std::string error{};
        if (!AddModuleAssetType(std::move(type), error)) {
            outErrors.push_back(std::move(error));
        }
    }
}

const ModuleAssetTypeDesc* FindModuleAssetTypeForPath(const std::filesystem::path& sourcePath) {
    const std::string extension = TEXT::ToLowerAsciiCopy(TEXT::PathToUtf8(sourcePath.extension()));
    for (const ModuleAssetTypeDesc& type : ModuleAssetTypes()) {
        if (type.extension == extension) {
            return &type;
        }
    }
    return nullptr;
}

const ModuleAssetTypeDesc* FindModuleAssetType(std::string_view typeId) {
    for (const ModuleAssetTypeDesc& type : ModuleAssetTypes()) {
        if (type.typeId == typeId) {
            return &type;
        }
    }
    return nullptr;
}

bool MatchesAssetType(AssetType recordType, const std::filesystem::path& sourcePath, AssetType requiredType,
                      std::string_view moduleAssetTypeId) {
    if (moduleAssetTypeId.empty()) {
        return recordType == requiredType;
    }
    const ModuleAssetTypeDesc* type =
        recordType == AssetType::ModuleAsset ? FindModuleAssetTypeForPath(sourcePath) : nullptr;
    return type != nullptr && type->typeId == moduleAssetTypeId;
}

AssetType ClassifyAssetTypeFromPath(const std::filesystem::path& path) {
    if (const AssetImporterSemantics* semantics = ResolveAssetSourceSemantics(path)) {
        return semantics->assetType;
    }

    const std::string extension = TEXT::ToLowerAsciiCopy(TEXT::PathToUtf8(path.extension()));
    return extension == ".hmat" ? AssetType::Material : AssetType::Unknown;
}

bool IsAssetSourceForImporter(const std::filesystem::path& sourcePath, AssetImporterKind kind) {
    const AssetImporterSemantics* semantics = ResolveAssetSourceSemantics(sourcePath);
    return semantics != nullptr && semantics->kind == kind;
}

AssetMeta MakeBaseAssetMeta(const std::filesystem::path& sourcePath, const AssetGuid& guid,
                            AssetImporterKind importerKind) {
    const AssetImporterSemantics& semantics = GetAssetImporterSemantics(importerKind);

    AssetMeta meta{};
    meta.metaVersion = 1;
    meta.guid = guid;
    meta.type = semantics.assetType;
    meta.importerId = semantics.importerId;
    meta.importerVersion = semantics.importerVersion;
    meta.sourcePath = TEXT::PathToUtf8(sourcePath);
    meta.displayName = TEXT::PathToUtf8(sourcePath.stem());
    return meta;
}

bool IsAssetCompanionSource(const std::filesystem::path& path) {
    const std::string extension = TEXT::ToLowerAsciiCopy(TEXT::PathToUtf8(path.extension()));
    return extension == ".bin" || extension == ".mtl" || extension == ".hlsl" || extension == ".hlsli" ||
           extension == ".h";
}

bool IsSourceOnlyAssetDependencyRole(std::string_view role) noexcept {
    return role == "SourceBuffer" || role == "SourceCompanion" || role == "ShaderSource" || role == "ShaderInclude" ||
           role == "SpriteSourcePage";
}

} // namespace HIKARI::ASSETS::SEMANTICS

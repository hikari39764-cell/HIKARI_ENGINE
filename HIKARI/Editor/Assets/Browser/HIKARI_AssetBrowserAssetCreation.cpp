#include "Core/Text/HIKARI_AsciiCase.h"
#include "Core/Text/HIKARI_Localization.h"
#include "Editor/Assets/Browser/HIKARI_AssetBrowserPanel.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <json.hpp>

#include "Assets/HIKARI_AssetDatabase.h"
#include "Assets/HIKARI_AssetImportState.h"
#include "Scene/Assets/HIKARI_AssetUsageAnalyzer.h"
#include "RenderContracts/Material/HIKARI_MaterialAssetData.h"
#include "Assets/Semantics/HIKARI_AssetArtifactSemantics.h"
#include "Scene/HIKARI_SceneDocumentQueries.h"
#include "Assets/Semantics/HIKARI_AssetSourceSemantics.h"
#include "Core/HIKARI_Logger.h"
#include "Core/Serialization/Json/HIKARI_JsonFile.h"
#include "Editor/DragDrop/HIKARI_EditorAssetDragDrop.h"
#include "Editor/HIKARI_EditorContext.h"
#include "Editor/Style/HIKARI_EditorAssetIcons.h"
#include "Editor/Style/HIKARI_EditorGlyphs.h"
#include "Editor/Style/HIKARI_EditorTheme.h"
#include "Editor/Style/HIKARI_EditorWidgets.h"
#include "Platform/HIKARI_Win32Window.h"
#include "Project/HIKARI_ProjectSettings.h"
#include "Scene/HIKARI_SceneDocument.h"
#include "Scene/Serialization/HIKARI_SceneSerializer.h"
#include "Project/Paths/HIKARI_ProjectPath.h"

#include "imgui.h"

#include "Editor/Assets/Browser/HIKARI_AssetBrowserInternal.h"
#include "Assets/Material/Serialization/HIKARI_MaterialAssetFile.h"

namespace HIKARI::EDITOR::ASSET_BROWSER {

std::filesystem::path MakeUniqueCompoundSuffixFilePath(const std::filesystem::path& absoluteDirectory,
                                                       const std::string& baseName, const std::string& compoundSuffix) {
    std::error_code ec{};
    std::filesystem::path candidate = absoluteDirectory / (baseName + compoundSuffix);
    if (!std::filesystem::exists(candidate, ec)) {
        return candidate;
    }

    for (int i = 1; i < 10000; ++i) {
        candidate = absoluteDirectory / (baseName + "_" + std::to_string(i) + compoundSuffix);
        ec.clear();
        if (!std::filesystem::exists(candidate, ec)) {
            return candidate;
        }
    }

    return absoluteDirectory / (baseName + "_9999" + compoundSuffix);
}

std::string SanitizeFileToken(const std::string& raw, const std::string& fallback) {
    std::string out{};
    out.reserve(raw.size());
    for (char ch : raw) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (std::isalnum(c) != 0 || ch == '_' || ch == '-') {
            out.push_back(ch);
        } else if (std::isspace(c) != 0) {
            out.push_back(' ');
        }
    }

    while (!out.empty() && std::isspace(static_cast<unsigned char>(out.front())) != 0) {
        out.erase(out.begin());
    }
    while (!out.empty() && std::isspace(static_cast<unsigned char>(out.back())) != 0) {
        out.pop_back();
    }
    return out.empty() ? fallback : out;
}

std::string GetSceneAssetBaseName(const std::filesystem::path& path) {
    std::string filename = path.filename().string();
    const std::string lower = TEXT::ToLowerAsciiCopy(filename);
    constexpr std::string_view kSceneJsonSuffix = ".scene.json";
    const std::string suffix(kSceneJsonSuffix);
    if (lower.size() >= kSceneJsonSuffix.size() &&
        lower.compare(lower.size() - suffix.size(), suffix.size(), suffix) == 0) {
        filename.resize(filename.size() - kSceneJsonSuffix.size());
        return filename;
    }
    return path.stem().string();
}

bool IsScenesDirectoryPath(const std::filesystem::path& path) {
    const std::string generic = TEXT::ToLowerAsciiCopy(path.lexically_normal().generic_string());
    return generic == "assets/scenes" || generic.rfind("assets/scenes/", 0) == 0;
}

bool IsMaterialsDirectoryPath(const std::filesystem::path& path) {
    const std::string generic = TEXT::ToLowerAsciiCopy(path.lexically_normal().generic_string());
    return generic == "assets/materials" || generic.rfind("assets/materials/", 0) == 0;
}

bool CreateDefaultMaterialAsset(AssetDatabase& assetDatabase, const std::filesystem::path& currentDirectory,
                                std::filesystem::path& outRelativePath, std::string& outError) {
    const std::filesystem::path materialDirectory =
        IsMaterialsDirectoryPath(currentDirectory) ? currentDirectory : std::filesystem::path("Assets/Materials");
    const std::filesystem::path absoluteMaterialDirectory =
        (assetDatabase.GetProjectRoot() / materialDirectory).lexically_normal();
    const std::filesystem::path absoluteMaterialPath =
        MakeUniqueCompoundSuffixFilePath(absoluteMaterialDirectory, "New Material", ".material.json");

    PbrMaterialAssetData data{};
    data.materialName = absoluteMaterialPath.stem().stem().string();
    if (data.materialName.empty()) {
        data.materialName = "New Material";
    }

    // 新規 Material はテクスチャ未割り当てで保存する（Texture は後から GUID で割り当てる）。
    if (!SavePbrMaterialAssetData(absoluteMaterialPath, data, outError)) {
        return false;
    }

    std::error_code relativeEc{};
    outRelativePath =
        std::filesystem::relative(absoluteMaterialPath, assetDatabase.GetProjectRoot(), relativeEc).lexically_normal();
    if (relativeEc) {
        outError = "Failed to resolve material path: " + relativeEc.message();
        return false;
    }
    return true;
}

namespace {
bool CreateEmptySceneAsset(AssetDatabase& assetDatabase, const std::filesystem::path& currentDirectory,
                           std::string_view baseName, const std::vector<SceneSystemData>& systems,
                           std::filesystem::path& outRelativePath, std::string& outError) {
    const std::filesystem::path sceneDirectory =
        IsScenesDirectoryPath(currentDirectory) ? currentDirectory : std::filesystem::path("Assets/Scenes");
    const std::string fileName = SanitizeFileToken(std::string(baseName), "New Scene");
    const std::filesystem::path absoluteScenePath = MakeUniqueFilePath(
        (assetDatabase.GetProjectRoot() / sceneDirectory / (fileName + ".scene.json")).lexically_normal());

    std::error_code ec{};
    std::filesystem::create_directories(absoluteScenePath.parent_path(), ec);
    if (ec) {
        outError = "Failed to create scene directory: " + ec.message();
        return false;
    }

    const std::string sceneName = absoluteScenePath.stem().stem().string();
    SceneDocument document{};
    document.sceneName = sceneName.empty() ? fileName : sceneName;
    // 新規シーンのデフォルト構成として実体のグリッド床を置く。
    document.objects.push_back(BuildDefaultGridFloorSceneObject(document));
    document.systems = systems;
    const SceneSerializer serializer{};
    if (!serializer.SaveToFile(absoluteScenePath.string(), document)) {
        std::filesystem::remove(absoluteScenePath, ec);
        outError = "Failed to write scene file.";
        return false;
    }

    outRelativePath =
        std::filesystem::relative(absoluteScenePath, assetDatabase.GetProjectRoot(), ec).lexically_normal();
    if (ec) {
        outRelativePath = absoluteScenePath.lexically_normal();
    }
    return true;
}
} // namespace

AssetGuid CreateSceneAsset(AssetDatabase& assetDatabase, const std::filesystem::path& directory,
                           std::string_view baseName, const std::vector<SceneSystemData>& systems,
                           std::filesystem::path& outRelativePath, std::string& outError) {
    if (!CreateEmptySceneAsset(assetDatabase, directory, baseName, systems, outRelativePath, outError)) {
        if (outError.empty()) {
            outError = TEXT::Localize("ui.assetBrowser.sceneCreationFailed");
        }
        return {};
    }
    // 一覧に載らなかった場面は、書いたファイルと meta を消して作らなかったことにする。
    const auto discard = [&](const char* errorKey) {
        std::error_code ec{};
        std::filesystem::remove(assetDatabase.GetProjectRoot() / outRelativePath, ec);
        std::filesystem::remove(assetDatabase.GetMetaPathForSource(outRelativePath), ec);
        outError = TEXT::Localize(errorKey);
        return AssetGuid{};
    };
    if (!assetDatabase.ScanAssets(true)) {
        return discard("ui.assetBrowser.assetDatabaseRefreshFailed");
    }
    const AssetRecord* record = assetDatabase.FindByPath(outRelativePath);
    if (record == nullptr) {
        return discard("ui.assetBrowser.sceneCreationFailed");
    }
    return record->guid;
}

bool CreateFolderFromBrowser(AssetDatabase& assetDatabase, std::filesystem::path& currentDirectory,
                             std::string& lastOperationMessage) {
    const std::filesystem::path parentDirectory = assetDatabase.GetProjectRoot() / currentDirectory;
    const std::filesystem::path newFolder = MakeUniqueFolderPath(parentDirectory);
    std::error_code ec{};
    std::filesystem::create_directories(newFolder, ec);
    if (ec) {
        lastOperationMessage = TEXT::Localize("ui.assetBrowser.folderCreationFailed") + ec.message();
        return false;
    }

    std::error_code relativeEc{};
    std::filesystem::path relative = std::filesystem::relative(newFolder, assetDatabase.GetProjectRoot(), relativeEc);
    if (!relativeEc) {
        currentDirectory = relative.lexically_normal();
    }
    if (!assetDatabase.ScanAssets(true)) {
        lastOperationMessage = TEXT::Localize("ui.assetBrowser.assetDatabaseRefreshFailed");
        return false;
    }
    lastOperationMessage = TEXT::Localize("ui.assetBrowser.folderCreated");
    return true;
}

bool CreateSceneFromBrowser(AssetDatabase& assetDatabase, std::filesystem::path& currentDirectory,
                            EditorSelection& selection, std::string& lastOperationMessage) {
    std::filesystem::path scenePath{};
    const AssetGuid guid = CreateSceneAsset(assetDatabase, currentDirectory, "New Scene",
                                            {SceneSystemData{"ModelRenderSystem", true, 100, nlohmann::json::object()}},
                                            scenePath, lastOperationMessage);
    if (!guid.IsValid()) {
        LogSceneAssetWarn("new scene failed: " + lastOperationMessage);
        return false;
    }
    currentDirectory = scenePath.parent_path();
    if (const AssetRecord* sceneRecord = assetDatabase.FindByGuid(guid)) {
        SelectRecord(*sceneRecord, selection);
    }
    lastOperationMessage = TEXT::Localize("ui.assetBrowser.sceneAssetCreated");
    LogSceneAssetInfo("new scene: " + scenePath.generic_string());
    return true;
}

bool CreateMaterialFromBrowser(AssetDatabase& assetDatabase, std::filesystem::path& currentDirectory,
                               EditorSelection& selection, std::string& lastOperationMessage) {
    std::filesystem::path materialPath{};
    std::string error{};
    if (!CreateDefaultMaterialAsset(assetDatabase, currentDirectory, materialPath, error)) {
        lastOperationMessage = error.empty() ? TEXT::Localize("ui.assetBrowser.materialCreationFailed") : error;
        HIKARI_LOG_WARN("[MaterialAsset] new material failed: " + lastOperationMessage);
        return false;
    }

    if (!assetDatabase.ScanAssets(true)) {
        lastOperationMessage = TEXT::Localize("ui.assetBrowser.assetDatabaseRefreshFailed");
        return false;
    }
    currentDirectory = materialPath.parent_path();
    if (const AssetRecord* materialRecord = assetDatabase.FindByPath(materialPath)) {
        SelectRecord(*materialRecord, selection);
    }
    lastOperationMessage = TEXT::Localize("ui.assetBrowser.materialAssetCreated");
    HIKARI_LOG_INFO("[MaterialAsset] new material: " + materialPath.generic_string());
    return true;
}

} // namespace HIKARI::EDITOR::ASSET_BROWSER

#include "Scene/Assets/HIKARI_SceneAssetImporters.h"

#include <set>
#include <unordered_set>

#include <json.hpp>

#include "Assets/Importers/HIKARI_AssetImporterRegistry.h"
#include "Assets/Importers/HIKARI_StructuredAssetImporters.h"
#include "Core/Text/HIKARI_UtfPath.h"
#include "Scene/Camera/HIKARI_GameplayCameraAsset.h"
#include "Scene/HIKARI_SceneDocument.h"
#include "Scene/Prefab/HIKARI_PrefabAssetImporter.h"
#include "Scene/Sequencer/Assets/HIKARI_SequenceAsset.h"
#include "Scene/Serialization/HIKARI_SceneSerializer.h"
#include "Scene/Serialization/HIKARI_WorldInstanceFile.h"

namespace HIKARI {
namespace {
using ImporterKind = ASSETS::SEMANTICS::AssetImporterKind;

AssetImportResult ImportScene(const std::filesystem::path& path, const AssetGuid&) {
    SceneDocument document;
    SceneCellFileState cells;
    AssetImportResult result;
    const bool loaded = SceneSerializer{}.LoadFromFile(path.string(), document, &cells);
    result.success = loaded && cells.unreadableCells.empty();
    // 分区場景の格子ファイルも入力：一つの格子だけが書き直されても取り込みは古くなる。
    std::set<WorldCellCoord> cellFiles = cells.unreadableCells;
    for (const auto& [cell, checksum] : cells.cellChecksums)
        cellFiles.insert(cell);
    for (WorldCellCoord cell : cellFiles)
        result.dependencies.push_back(
            {AssetGuid{}, TEXT::PathToUtf8(MakeSceneCellObjectsPath(path, cell)), "SourceCompanion"});
    // モジュールが場面に添えた内容（地形の瓦片など）。物体の格子ファイル以外は全部入力にする。
    std::error_code cellError{};
    for (const auto& entry :
         std::filesystem::directory_iterator(ASSETS::SEMANTICS::MakeSceneCellDirectoryPath(path), cellError)) {
        const std::string name = TEXT::PathToUtf8(entry.path().filename());
        if (entry.is_regular_file(cellError) && !name.ends_with(kSceneCellObjectsSuffix)) {
            result.dependencies.push_back({AssetGuid{}, TEXT::PathToUtf8(entry.path()), "SourceCompanion"});
        }
    }
    // 実例集の模型は場面の物体から辿れない。依存に書いておけば、書き出しがここから模型を拾う。
    std::vector<GameProjectWorldInstanceSetDesc> instanceSets;
    std::string instanceError;
    std::unordered_set<std::string> instanceModels;
    const std::filesystem::path instanceSetsPath =
        ASSETS::SEMANTICS::MakeSceneCellDirectoryPath(path) / kWorldInstanceSetsFileName;
    std::error_code instanceSetsError;
    if (std::filesystem::is_regular_file(instanceSetsPath, instanceSetsError) &&
        ReadWorldInstanceSetsFile(instanceSetsPath, instanceSets, instanceError)) {
        for (const GameProjectWorldInstanceSetDesc& set : instanceSets) {
            for (const char* model : {set.modelAssetGuid, set.farModelAssetGuid}) {
                if (IsValidAssetGuid(model) && instanceModels.insert(model).second) {
                    result.dependencies.push_back({AssetGuid{model}, {}, "Scene.WorldInstanceModel"});
                }
            }
        }
    }
    result.message = result.success ? "Scene asset validated"
                     : loaded       ? "Scene has " + std::to_string(cells.unreadableCells.size()) +
                                    " unreadable cell file(s): " + path.generic_string()
                              : "Scene asset validation failed: " + path.generic_string();
    result.diagnosticsJson = nlohmann::json{
        {"kind", "Scene"},
        {"valid", result.success},
        {"objectCount", document.objects.size()},
        {"cellCount",
         cellFiles.size()}}.dump();
    return result;
}

AssetImportResult ImportSequence(const std::filesystem::path& sourcePath, const AssetGuid& guid) {
    AssetImportResult result{};
    SequenceAsset asset{};
    std::string error{};

    result.success = LoadSequenceAsset(sourcePath, guid, asset, &error);
    if (result.success)
        result.dependencies = CollectSequenceDependencies(asset.sequence);
    result.message = result.success ? "Sequence asset validated" : "Sequence asset validation failed: " + error;
    result.diagnosticsJson = nlohmann::json{
        {"kind", "Sequence"},
        {"durationSeconds", asset.sequence.durationSeconds},
        {"bindingCount", asset.sequence.bindings.size()},
        {"valid",
         result.success}}.dump(2);
    return result;
}

AssetImportResult ImportGameplayCamera(const std::filesystem::path& sourcePath, const AssetGuid&) {
    AssetImportResult result;
    CAMERA::GameplayCameraProfile profile;

    result.success = LoadGameplayCameraAsset(sourcePath, profile, result.message);
    if (result.success)
        result.message = "Gameplay camera profile validated";
    result.diagnosticsJson = nlohmann::json{{"valid", result.success}, {"modeCount", profile.modes.size()}}.dump();
    return result;
}
} // namespace

void RegisterSceneAssetImporters(AssetImporterRegistry& registry) {
    RegisterStructuredAssetImporter(registry, ImporterKind::Scene, "SceneSerializer", ImportScene);
    RegisterStructuredAssetImporter(registry, ImporterKind::Sequence, "SequenceAssetStore", ImportSequence);
    RegisterStructuredAssetImporter(registry, ImporterKind::GameplayCamera, nullptr, ImportGameplayCamera);
    registry.Register(std::make_unique<PrefabAssetImporter>());
}
} // namespace HIKARI

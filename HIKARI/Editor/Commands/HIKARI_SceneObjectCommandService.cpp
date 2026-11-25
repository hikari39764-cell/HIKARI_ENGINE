#include "Editor/Commands/HIKARI_SceneObjectCommandService.h"
#include "Core/Text/HIKARI_Localization.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "Editor/Authoring/HIKARI_EditorObjectState.h"
#include "Editor/HIKARI_EditorContext.h"
#include "Editor/HIKARI_SelectionSyncService.h"
#include "Scene/HIKARI_ComponentRegistry.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_SceneDocumentQueries.h"
#include "Scene/HIKARI_World.h"
#include "Scene/Prefab/HIKARI_PrefabDocument.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"

namespace HIKARI::EDITOR {
namespace {
constexpr SceneObjectCommandPresentation kPresentations[] = {
    {"editor.scene.rename", "F2"},
    {"editor.scene.duplicate", "Ctrl+D"},
    {"ui.common.delete", "Delete"},
    {"editor.scene.lock", ""},
    {"editor.scene.unlock", ""},
    {"editor.scene.keepLoaded", ""},
    {"editor.scene.streamWithCell", ""},
    {"editor.ui.save.as.prefab.5cb805", ""},
    {"editor.scene.instantiatePrefab", ""},
    {"editor.ui.add.component.08ba89", ""},
    {"ui.inspector.tags", ""},
};

// "Player, Enemy" → {"Player", "Enemy"}。空・重複は除く。
std::vector<std::string> ParseTagList(std::string_view text) {
    std::vector<std::string> tags{};
    while (!text.empty()) {
        const size_t comma = text.find(',');
        std::string_view item = text.substr(0, comma);
        while (!item.empty() && (item.front() == ' ' || item.front() == '\t')) {
            item.remove_prefix(1);
        }
        while (!item.empty() && (item.back() == ' ' || item.back() == '\t')) {
            item.remove_suffix(1);
        }
        if (!item.empty() && std::find(tags.begin(), tags.end(), item) == tags.end()) {
            tags.emplace_back(item);
        }
        if (comma == std::string_view::npos) {
            break;
        }
        text.remove_prefix(comma + 1u);
    }
    return tags;
}

SceneObjectData* FindSelectedDocumentObject(DocumentSceneBase& scene, const EditorContext& context,
                                            const SelectionSyncService& selectionSync) {
    if (context.selection.selectedObject == nullptr) {
        return nullptr;
    }
    return selectionSync.FindDocumentObjectByRuntime(scene, context.selection.selectedObject);
}

std::vector<SceneObjectId> CollectSelectedRootIds(const SceneDocument& document, const EditorSelection& selection) {
    return CollectRootObjectIds(document, selection.GetSelectedObjectIds());
}

SceneObjectAuthoringHistoryRequest MakeHistory(std::string label, std::vector<SceneObjectData> beforeObjects,
                                               SceneCameraSettings beforeCamera, bool dirtyBefore,
                                               const DocumentSceneBase& scene, bool runtimeWorldAffected = true) {
    return SceneObjectAuthoringHistoryRequest{
        std::move(label),        std::move(beforeObjects),        scene.GetSceneDocument().objects,
        std::move(beforeCamera), scene.GetSceneDocument().camera, dirtyBefore,
        runtimeWorldAffected};
}
} // namespace

SceneObjectCommandPresentation GetSceneObjectCommandPresentation(SceneObjectCommandId command) noexcept {
    auto presentation = kPresentations[static_cast<size_t>(command)];
    presentation.label = TEXT::Localize(presentation.label).c_str();
    return presentation;
}

bool SceneObjectCommandService::CanExecute(SceneObjectCommandId command, const DocumentSceneBase& scene,
                                           const EditorContext& context, std::string_view argument) const {
    const std::vector<SceneObjectId>& selectedIds = context.selection.GetSelectedObjectIds();
    switch (command) {
    case SceneObjectCommandId::InstantiatePrefab: return !argument.empty();
    case SceneObjectCommandId::Lock:
        return HasSelectedObjectWithFlag(scene.GetSceneDocument(), selectedIds, &SceneObjectData::editorLocked, false);
    case SceneObjectCommandId::Unlock:
        return HasSelectedObjectWithFlag(scene.GetSceneDocument(), selectedIds, &SceneObjectData::editorLocked, true);
    case SceneObjectCommandId::KeepLoaded:
    case SceneObjectCommandId::StoreWithCell:
        // 常駐は分区場景だけが使う。
        return scene.GetSceneDocument().partition.enabled &&
               HasSelectedObjectWithFlag(scene.GetSceneDocument(), selectedIds, &SceneObjectData::alwaysLoaded,
                                         command == SceneObjectCommandId::StoreWithCell);
    case SceneObjectCommandId::Duplicate:
    case SceneObjectCommandId::Delete:
        return context.selection.GetSelectedObjectCount() != 0u &&
               !HasSelectedObjectWithFlag(scene.GetSceneDocument(), selectedIds, &SceneObjectData::editorLocked, true);
    case SceneObjectCommandId::Rename:
    case SceneObjectCommandId::SaveAsPrefab:
    case SceneObjectCommandId::AddComponent:
    case SceneObjectCommandId::SetTags:
        return context.selection.selectedObject != nullptr &&
               !IsObjectEditorLocked(scene.GetSceneDocument(), context.selection.GetActiveObjectId()) &&
               (command != SceneObjectCommandId::AddComponent || !argument.empty());
    }
    return false;
}

bool SceneObjectCommandService::Execute(SceneObjectCommandId command, DocumentSceneBase& scene, EditorContext& context,
                                        const SelectionSyncService& selectionSync, std::string_view argument) {
    if (!CanExecute(command, scene, context, argument)) {
        SetStatus("Command is unavailable for the current selection.", true);
        return false;
    }

    SceneObjectData* target = FindSelectedDocumentObject(scene, context, selectionSync);
    if (command != SceneObjectCommandId::InstantiatePrefab && target == nullptr) {
        SetStatus("The selected object no longer exists.", true);
        return false;
    }

    const bool dirtyBefore = context.sceneDirty || scene.HasUnsavedSceneChanges();
    std::vector<SceneObjectData> beforeObjects = scene.GetSceneDocument().objects;
    const SceneCameraSettings beforeCamera = scene.GetSceneDocument().camera;

    switch (command) {
    case SceneObjectCommandId::Rename: {
        const std::string newName(argument);
        if (newName.empty() || target->name == newName) {
            return false;
        }
        target->name = newName;
        context.selection.selectedObject->SetName(newName);
        context.sceneDirty = true;
        historyRequest_ = MakeHistory("Rename Object", std::move(beforeObjects), beforeCamera, dirtyBefore, scene);
        SetStatus("Renamed object to " + newName + ".", false);
        return true;
    }
    case SceneObjectCommandId::Duplicate: {
        const std::vector<SceneObjectId> sourceRootIds =
            CollectSelectedRootIds(scene.GetSceneDocument(), context.selection);
        if (sourceRootIds.empty()) {
            SetStatus("The selected objects no longer exist.", true);
            return false;
        }

        std::unordered_set<uint64_t> sourceRootIdValues{};
        std::unordered_set<uint64_t> subtreeIds{};
        for (SceneObjectId sourceRootId : sourceRootIds) {
            sourceRootIdValues.insert(sourceRootId.value);
            const std::unordered_set<uint64_t> subtree =
                CollectObjectSubtreeIds(scene.GetSceneDocument(), sourceRootId);
            subtreeIds.insert(subtree.begin(), subtree.end());
        }
        std::vector<SceneObjectData> sourceObjects;
        sourceObjects.reserve(subtreeIds.size());
        for (const SceneObjectData& source : beforeObjects) {
            if (!subtreeIds.contains(source.id.value)) {
                continue;
            }
            SceneObjectData duplicate = source;
            if (sourceRootIdValues.contains(source.id.value)) {
                duplicate.name += "_Copy";
            }
            sourceObjects.push_back(std::move(duplicate));
        }
        std::unordered_map<uint64_t, uint64_t> remappedIds;
        if (!AppendClonedSceneObjects(sourceObjects, scene.GetSceneDocument(), context.nextSceneObjectId,
                                      remappedIds)) {
            SetStatus("Could not clone the selected hierarchy identities.", true);
            return false;
        }

        std::vector<SceneObjectId> duplicateRootIds{};
        duplicateRootIds.reserve(sourceRootIds.size());
        for (SceneObjectId sourceRootId : sourceRootIds) {
            duplicateRootIds.push_back(SceneObjectId{remappedIds.at(sourceRootId.value)});
        }
        context.sceneDirty = true;
        selectionSync.ApplyRuntimeObjectChangesWithSelectionSync(
            scene, context.selection, context.nextSceneObjectId,
            DiffSceneObjects(beforeObjects, scene.GetSceneDocument().objects));
        context.selection.SelectObjectIds(scene.GetWorld(), duplicateRootIds);
        historyRequest_ = MakeHistory(sourceRootIds.size() == 1u ? "Duplicate Object" : "Duplicate Objects",
                                      std::move(beforeObjects), beforeCamera, dirtyBefore, scene);
        SetStatus(sourceRootIds.size() == 1u
                      ? "Duplicated selected object hierarchy."
                      : "Duplicated " + std::to_string(sourceRootIds.size()) + " selected object hierarchies.",
                  false);
        return true;
    }
    case SceneObjectCommandId::Delete: {
        const std::vector<SceneObjectId> sourceRootIds =
            CollectSelectedRootIds(scene.GetSceneDocument(), context.selection);
        std::unordered_set<uint64_t> deletedIds{};
        for (SceneObjectId sourceRootId : sourceRootIds) {
            const std::unordered_set<uint64_t> subtree =
                CollectObjectSubtreeIds(scene.GetSceneDocument(), sourceRootId);
            deletedIds.insert(subtree.begin(), subtree.end());
        }
        if (deletedIds.empty()) {
            SetStatus("The selected objects no longer exist.", true);
            return false;
        }
        const std::optional<SceneObjectId>& defaultCamera = scene.GetSceneDocument().camera.defaultCameraObjectId;
        if (defaultCamera && deletedIds.contains(defaultCamera->value)) {
            scene.ClearGameDefaultCamera();
        }
        if (scene.IsEditorCameraPreviewActive() && deletedIds.contains(scene.GetEditorCameraPreviewObjectId().value)) {
            scene.EndEditorCameraPreview();
        }
        auto& objects = scene.GetSceneDocument().objects;
        std::erase_if(objects,
                      [&deletedIds](const SceneObjectData& object) { return deletedIds.contains(object.id.value); });
        context.selection.ClearObjects();
        context.selection.ClearAsset();
        context.sceneDirty = true;
        selectionSync.ApplyRuntimeObjectChangesWithSelectionSync(
            scene, context.selection, context.nextSceneObjectId,
            DiffSceneObjects(beforeObjects, scene.GetSceneDocument().objects));
        historyRequest_ = MakeHistory(sourceRootIds.size() == 1u ? "Delete Object" : "Delete Objects",
                                      std::move(beforeObjects), beforeCamera, dirtyBefore, scene);
        SetStatus(sourceRootIds.size() == 1u
                      ? "Deleted selected object hierarchy."
                      : "Deleted " + std::to_string(sourceRootIds.size()) + " selected object hierarchies.",
                  false);
        return true;
    }
    case SceneObjectCommandId::Lock:
    case SceneObjectCommandId::Unlock: {
        const bool locked = command == SceneObjectCommandId::Lock;
        const std::size_t changedCount = SetObjectsFlag(
            scene.GetSceneDocument(), context.selection.GetSelectedObjectIds(), &SceneObjectData::editorLocked, locked);
        if (changedCount == 0u) {
            return false;
        }
        context.sceneDirty = true;
        historyRequest_ = MakeHistory(locked ? "Lock Objects" : "Unlock Objects", std::move(beforeObjects),
                                      beforeCamera, dirtyBefore, scene, false);
        SetStatus(std::string(locked ? "Locked " : "Unlocked ") + std::to_string(changedCount) +
                      (changedCount == 1u ? " object." : " objects."),
                  false);
        return true;
    }
    case SceneObjectCommandId::KeepLoaded:
    case SceneObjectCommandId::StoreWithCell: {
        const bool keep = command == SceneObjectCommandId::KeepLoaded;
        const std::size_t changedCount = SetObjectsFlag(
            scene.GetSceneDocument(), context.selection.GetSelectedObjectIds(), &SceneObjectData::alwaysLoaded, keep);
        if (changedCount == 0u) {
            return false;
        }
        context.sceneDirty = true;
        historyRequest_ = MakeHistory(keep ? "Keep Objects Loaded" : "Store Objects With Cells",
                                      std::move(beforeObjects), beforeCamera, dirtyBefore, scene, false);
        SetStatus(std::string(keep ? "Kept " : "Released ") + std::to_string(changedCount) +
                      (changedCount == 1u ? " object" : " objects") +
                      (keep ? " in the main scene file." : " to their cells."),
                  false);
        return true;
    }
    case SceneObjectCommandId::SaveAsPrefab: {
        const std::string prefabId = argument.empty() ? target->name : std::string(argument);
        PrefabDocument prefab{};
        std::string prefabError;
        if (!CapturePrefabDocument(scene.GetSceneDocument(), target->id, prefabId, prefab, prefabError)) {
            SetStatus(prefabError, true);
            return false;
        }
        AssetGuid prefabGuid{};
        const bool saved = prefabRegistry_.Save(scene.GetAssetDatabase(), prefabId, prefab, prefabSerializer_,
                                                prefabGuid, prefabError);
        SetStatus(saved ? "Saved prefab: " + prefabId + " (" + prefabGuid.value + ")."
                        : "Failed to save prefab: " + prefabId + ". " + prefabError,
                  !saved);
        return saved;
    }
    case SceneObjectCommandId::InstantiatePrefab: {
        PrefabDocument prefab{};
        const AssetGuid prefabGuid{std::string(argument)};
        std::string prefabError;
        if (!prefabRegistry_.Load(scene.GetAssetDatabase(), prefabGuid, prefab, prefabSerializer_, prefabError)) {
            SetStatus("Failed to load prefab: " + prefabGuid.value + ". " + prefabError, true);
            return false;
        }
        SceneObjectId instanceId;
        if (!InstantiatePrefabDocument(prefab, prefabGuid.value, scene.GetSceneDocument(), context.nextSceneObjectId,
                                       instanceId, prefabError)) {
            SetStatus(prefabError, true);
            return false;
        }
        context.sceneDirty = true;
        selectionSync.ApplyRuntimeObjectChangesWithSelectionSync(
            scene, context.selection, context.nextSceneObjectId,
            DiffSceneObjects(beforeObjects, scene.GetSceneDocument().objects));
        context.selection.SelectObject(scene.GetWorld(),
                                       selectionSync.FindRuntimeObjectByDocumentId(scene, instanceId));
        historyRequest_ = MakeHistory("Instantiate Prefab", std::move(beforeObjects), beforeCamera, dirtyBefore, scene);
        SetStatus("Instantiated prefab: " + prefab.prefabName + ".", false);
        return true;
    }
    case SceneObjectCommandId::AddComponent: {
        const ComponentTypeInfo* typeInfo = scene.GetComponentRegistry().Find(argument);
        const ComponentAddResult result =
            componentAuthoringService_.AddComponent(scene.GetComponentRegistry(), *target, argument);
        SetStatus(result.message, !result.success);
        if (!result.success || !result.documentChanged) {
            return false;
        }
        context.sceneDirty = true;
        selectionSync.ApplyRuntimeObjectChangesWithSelectionSync(
            scene, context.selection, context.nextSceneObjectId,
            DiffSceneObjects(beforeObjects, scene.GetSceneDocument().objects));
        historyRequest_ =
            MakeHistory("Add " + (typeInfo != nullptr ? typeInfo->presentation.displayName : std::string(argument)),
                        std::move(beforeObjects), beforeCamera, dirtyBefore, scene);
        return true;
    }
    case SceneObjectCommandId::SetTags: {
        std::vector<std::string> tags = ParseTagList(argument);
        if (tags == target->tags) {
            return false;
        }
        target->tags = std::move(tags);
        if (World* world = context.selection.selectedObject->GetWorld()) {
            (void)world->SetObjectTags(context.selection.selectedObject->GetRuntimeHandle(), target->tags);
        }
        context.sceneDirty = true;
        historyRequest_ = MakeHistory("Set Tags", std::move(beforeObjects), beforeCamera, dirtyBefore, scene);
        SetStatus("Tags updated.", false);
        return true;
    }
    }
    return false;
}

std::vector<PrefabAssetEntry> SceneObjectCommandService::ListPrefabs(const AssetDatabase& assetDatabase) const {
    return prefabRegistry_.List(assetDatabase);
}

const std::string& SceneObjectCommandService::GetStatusMessage() const noexcept { return statusMessage_; }

bool SceneObjectCommandService::IsStatusError() const noexcept { return statusIsError_; }

void SceneObjectCommandService::ClearStatus() noexcept {
    statusMessage_.clear();
    statusIsError_ = false;
}

std::optional<SceneObjectAuthoringHistoryRequest> SceneObjectCommandService::ConsumeHistoryRequest() {
    std::optional<SceneObjectAuthoringHistoryRequest> request = std::move(historyRequest_);
    historyRequest_.reset();
    return request;
}

void SceneObjectCommandService::SetStatus(std::string message, bool error) {
    statusMessage_ = std::move(message);
    statusIsError_ = error;
}

} // namespace HIKARI::EDITOR

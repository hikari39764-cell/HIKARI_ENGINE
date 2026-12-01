#include "Editor/Commands/HIKARI_EditorOperationContext.h"
#include "Editor/Workspaces/Cinematics/HIKARI_CinematicsOperations.h"

#include <string>
#include <algorithm>

#include "Assets/HIKARI_AssetDatabase.h"
#include "Assets/HIKARI_AssetRecord.h"
#include "RenderContracts/Asset/HIKARI_AssetTypes.h"
#include "Editor/Commands/HIKARI_EditorOperationRegistry.h"
#include "Editor/Commands/HIKARI_EditorOperationValue.h"
#include "Editor/Documents/HIKARI_SequenceEditorDocument.h"
#include "Editor/Workspaces/Cinematics/HIKARI_CinematicsWorkspaceController.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"
#include "Scene/HIKARI_CinematicSequence.h"
#include "Scene/Sequencer/Serialization/HIKARI_CinematicSequenceJson.h"

namespace HIKARI::EDITOR {
namespace {

bool RequireSequenceAssetDocument(const CinematicsWorkspaceController& controller, EditorOperationResult& result) {
    if (controller.IsEditingSequenceAsset()) {
        return true;
    }
    result.code = "NO_SEQUENCE_ASSET";
    result.message = "当前没有打开序列资产文档（Scene Cinematics 属于场景文档，"
                     "请使用 scene.save / 场景撤销）。";
    result.hints = {
        "先用 cinematics.list_assets 查询序列资产，"
        "再用 cinematics.open_asset 打开。",
        "场景内嵌时间线请使用 scene.save / scene.undo_last。",
    };
    return false;
}

const char* SourceKindName(SequenceEditorSourceKind kind) {
    switch (kind) {
    case SequenceEditorSourceKind::EmbeddedScene: return "EmbeddedScene";
    case SequenceEditorSourceKind::TransientAsset: return "TransientAsset";
    case SequenceEditorSourceKind::Asset: return "Asset";
    }
    return "Unknown";
}

void AppendSequenceSummary(const CinematicSequence& sequence, EditorOperationResult& result) {
    std::string line = "sequence: " + sequence.name + " (id " + std::to_string(sequence.id.value) + ", duration " +
                       std::to_string(sequence.durationSeconds) + "s, shots " +
                       std::to_string(sequence.cameraCutTrack.clips.size()) + ")";
    result.details.push_back(std::move(line));
}

void AppendDocumentState(const CinematicsWorkspaceController& controller, EditorOperationResult& result) {
    const SequenceEditorDocument& document = controller.GetSequenceDocument();
    result.details.push_back(std::string("sourceKind: ") + SourceKindName(document.GetSourceKind()));
    result.details.push_back("document: " + document.GetDisplayName());
    result.details.push_back(std::string("dirty: ") + (document.IsDirty() ? "true" : "false"));
    result.details.push_back(std::string("canUndo: ") + (document.CanUndo() ? "true" : "false"));
    result.details.push_back(std::string("canRedo: ") + (document.CanRedo() ? "true" : "false"));
    if (document.GetAssetGuid().IsValid()) {
        result.details.push_back("assetGuid: " + document.GetAssetGuid().value);
    }
}

} // namespace

void RegisterCinematicsOperations(EditorOperationRegistry& registry, CinematicsWorkspaceController& controller,
                                  std::function<DocumentSceneBase*()> sceneProvider) {
    EditorOperationDefinition cameraContext{
        "cinematics.camera_edit_context",
        "Select the beginning or end of the shot for preview.",
        "cinematics",
        {EditorOperationParameter{"end", EditorOperationParameterType::Bool, false,
                                  "Select the final pose instead of the first"},
         EditorOperationParameter{"label", EditorOperationParameterType::String, false, "Station name"},
         EditorOperationParameter{"speed", EditorOperationParameterType::Float, false,
                                  "Runtime playback speed for preview"}},
        [&controller, sceneProvider](const nlohmann::json& p) {
            EditorOperationResult result;
            auto* scene = sceneProvider();
            if (!scene)
                return EditorOperationResult{false, "NO_SCENE", "No scene is open."};
            result.ok = controller.ConfigureCameraEditing(*scene, p, result.message);
            result.code = result.ok ? "OK" : "CAMERA_CONTEXT_REJECTED";
            return result;
        }};
    registry.Register(std::move(cameraContext), EditorOperationKind::Session);
    registry.Register(
        {
            "cinematics.document",
            "Read the editable sequence document including shot cameras, curves, motion and screen effects.",
            "cinematics",
            {EditorOperationParameter{"shotId", EditorOperationParameterType::Int, false,
                                      "Read only this shot instead of the whole sequence"}},
            [&controller, sceneProvider](const nlohmann::json& parameters) {
                EditorOperationResult result;
                auto* scene = sceneProvider();
                if (!scene) {
                    result.code = "NO_SCENE";
                    return result;
                }
                result.ok = true;
                result.code = "OK";
                result.message = "Sequence document";
                auto document = controller.DescribeAuthoring(*scene);
                if (parameters.contains("shotId")) {
                    const auto id = parameters["shotId"].get<uint64_t>();
                    const auto& clips = document["tracks"][0]["clips"];
                    const auto found = std::find_if(clips.begin(), clips.end(), [&](const auto& clip) {
                        return clip.value("id", uint64_t{0}) == id;
                    });
                    if (found == clips.end())
                        return EditorOperationResult{false, "SHOT_NOT_FOUND", "Shot does not exist."};
                    result.data["shot"] = *found;
                } else
                    result.data["document"] = std::move(document);
                return result;
            },
        },
        HIKARI::EDITOR::EditorOperationKind::Query);
    EditorOperationDefinition schema{
        "cinematics.schema",
        "Read default shot and sequence structures from the engine serializer, the presentationCue track format "
        "(cue kinds, per-field required/default/range, example), the animation track format (animation clips "
        "overlaid on a bound object's Animator) and the speed field (slow-motion segments and hit-stop holds of the "
        "sequence clock). No engine source is required; the same document is "
        "available from the command line as 'hikari describe-sequence'.",
        "cinematics",
        {},
        [](const nlohmann::json&) {
            return EditorOperationResult{true, "OK", "Editable values; edit_shot merges only supplied fields.",
                                         DescribeCinematicSequenceFormat()};
        }};
    schema.requiresDocumentSession = false;
    schema.kind = EditorOperationKind::Query;
    schema.searchTerms = {"镜头", "演出", "カメラ", "シーケンス", "camera", "cinematic"};
    registry.Register(std::move(schema));
    registry.Register(
        {
            "cinematics.edit",
            "Edit the open Sequence asset atomically. command.action: append_shot, edit_shot (id), remove_shot (id), set_screen_effects, rename, replace_sequence, reduce_keys. edit_shot recursively merges supplied fields, preserving omitted fields. reduce_keys replaces dense (per-frame baked) camera pose keys with few keys a person can edit, without changing the picture beyond a tolerance: optional shotId (omit for every shot), positionToleranceMm (default 2), angleToleranceDeg (0.05), fovToleranceDeg (0.05); data.reduceKeys lists each shot's keysBefore/keysAfter and the largest position/angle/fov error. Do not bake a key per frame when writing shots; write only the keys the composition needs, or run reduce_keys afterwards. Use cinematics.schema for defaults and cinematics.document with shotId for a focused read. Curve keys are [seconds, value, inSlope, outSlope, interpolation, optionalShape] arrays. Edits support undo and never switch the user's workspace.",
            "cinematics",
            {EditorOperationParameter{"command", EditorOperationParameterType::Json, true, "Authoring command object",
                                      CinematicsWorkspaceController::AuthoringCommandSchema()}},
            [&controller, sceneProvider](const nlohmann::json& p) {
                EditorOperationResult result;
                auto* scene = sceneProvider();
                if (!scene) {
                    result.code = "NO_SCENE";
                    return result;
                }
                const auto before = controller.DescribeAuthoring(*scene);
                nlohmann::json receipt = nlohmann::json::object();
                result.ok = controller.ExecuteAuthoring(*scene, p.at("command"), result.message, &receipt);
                if (result.ok) {
                    const auto after = controller.DescribeAuthoring(*scene);
                    for (const auto& item : receipt.items())
                        result.data[item.key()] = item.value();
                    result.data["documentChanged"] = after != before;
                    result.data["assetGuid"] = controller.GetSequenceDocument().GetAssetGuid().value;
                    result.data["documentRevision"] = std::hash<std::string>{}(after.dump());
                    result.data["shotIds"] = nlohmann::json::array();
                    for (const auto& shot : after["tracks"][0]["clips"])
                        result.data["shotIds"].push_back(shot["id"]);
                }
                result.code = result.ok ? "OK" : "EDIT_REJECTED";
                return result;
            },
        },
        HIKARI::EDITOR::EditorOperationKind::Mutation);

    registry.Register(
        {
            "cinematics.query",
            "Return the current sequence document state and sequence summary.",
            "cinematics",
            {},
            [&controller, sceneProvider](const nlohmann::json&) {
                EditorOperationResult result{};
                result.ok = true;
                result.code = "OK";
                result.message = "序列文档状态已返回。";
                AppendDocumentState(controller, result);
                DocumentSceneBase* scene = sceneProvider();
                if (scene == nullptr) {
                    return result;
                }
                const SequenceEditorDocument& document = controller.GetSequenceDocument();
                if (const CinematicSequence* sequence = document.GetAssetSequence()) {
                    AppendSequenceSummary(*sequence, result);
                    return result;
                }
                const SceneCinematicsSettings& settings = scene->GetSceneDocument().cinematics;
                for (const CinematicSequence& sequence : settings.sequences) {
                    AppendSequenceSummary(sequence, result);
                }
                return result;
            },
        },
        HIKARI::EDITOR::EditorOperationKind::Query);

    registry.Register(
        {
            "cinematics.save",
            "Save the currently open Sequence asset.",
            "cinematics",
            {},
            [&controller, sceneProvider](const nlohmann::json&) {
                EditorOperationResult result{};
                if (!RequireSequenceAssetDocument(controller, result)) {
                    return result;
                }
                DocumentSceneBase* scene = nullptr;
                if (!RequireScene(sceneProvider, result, scene)) {
                    return result;
                }
                std::string message;
                const bool saved = controller.SaveSequenceDocument(*scene, message);
                EditorOperationResult saveResult = OperationResult(saved, "SAVE_FAILED", std::move(message));
                if (saved) {
                    // 新しい資産は保存で GUID と置き場所が決まるので、保存の結果から取れるようにする。
                    const SequenceEditorDocument& document = controller.GetSequenceDocument();
                    saveResult.data["guid"] = document.GetAssetGuid().value;
                    saveResult.data["path"] = document.GetSourcePath().generic_string();
                }
                return saveResult;
            },
        },
        HIKARI::EDITOR::EditorOperationKind::Mutation);

    registry.Register(
        {
            "cinematics.undo",
            "Undo the most recent Sequence asset edit.",
            "cinematics",
            {},
            [&controller](const nlohmann::json&) {
                EditorOperationResult result{};
                if (!RequireSequenceAssetDocument(controller, result)) {
                    return result;
                }
                std::string message;
                return OperationResult(controller.UndoSequenceDocument(message), "UNDO_FAILED", std::move(message));
            },
        },
        HIKARI::EDITOR::EditorOperationKind::Mutation);

    registry.Register(
        {
            "cinematics.redo",
            "Redo the most recently undone Sequence asset edit.",
            "cinematics",
            {},
            [&controller](const nlohmann::json&) {
                EditorOperationResult result{};
                if (!RequireSequenceAssetDocument(controller, result)) {
                    return result;
                }
                std::string message;
                return OperationResult(controller.RedoSequenceDocument(message), "REDO_FAILED", std::move(message));
            },
        },
        HIKARI::EDITOR::EditorOperationKind::Mutation);

    auto assetQuery = EditorOperationDefinition{
        "cinematics.list_assets",
        "List Sequence assets in the project (guid, name, source path).",
        "cinematics",
        {},
        [sceneProvider](const nlohmann::json&) {
            EditorOperationResult result{};
            DocumentSceneBase* scene = nullptr;
            if (!RequireScene(sceneProvider, result, scene)) {
                return result;
            }
            const std::vector<const AssetRecord*> records =
                scene->GetAssetDatabase().CollectByType(AssetType::Sequence);
            if (records.empty()) {
                return OperationFailure("NO_SEQUENCE_ASSETS", "项目中还没有 Sequence 资产。");
            }
            result.data["assets"] = nlohmann::json::array();
            for (const AssetRecord* record : records) {
                result.details.push_back("sequence: " + GetAssetRecordDisplayName(*record) + " (guid " +
                                         record->guid.value + ", " + record->sourcePath.generic_string() + ")");
                result.data["assets"].push_back({{"guid", record->guid.value},
                                                 {"name", GetAssetRecordDisplayName(*record)},
                                                 {"path", record->sourcePath.generic_string()}});
            }
            result.ok = true;
            result.code = "OK";
            result.message = "已返回 " + std::to_string(records.size()) + " 个 Sequence 资产。";
            return result;
        },
    };
    assetQuery.requiresDocumentSession = false;
    assetQuery.kind = EditorOperationKind::Query;
    registry.Register(std::move(assetQuery));

    {
        EditorOperationDefinition transition{
            "cinematics.new_asset",
            "Create a new unsaved Sequence asset.",
            "cinematics",
            {},
            [&controller, sceneProvider](const nlohmann::json&) {
                EditorOperationResult result{};
                DocumentSceneBase* scene = nullptr;
                if (!RequireScene(sceneProvider, result, scene)) {
                    return result;
                }
                std::string message;
                if (controller.RequestNewSequenceAsset(*scene, message)) {
                    return OperationOk(std::move(message));
                }
                if (controller.HasPendingSequenceConfirmation()) {
                    result.code = "PENDING_CONFIRMATION";
                    result.message = "当前序列资产有未保存修改，编辑器已弹出确认框；"
                                     "需要用户在编辑器中确认后才能继续。";
                    result.hints = {
                        "先调用 cinematics.save 保存，再重试本操作。",
                    };
                    return result;
                }
                result.code = "NEW_ASSET_FAILED";
                result.message = message;
                return result;
            },
        };
        transition.requiresCleanDocument = true;
        registry.Register(std::move(transition), EditorOperationKind::Session);
    }

    {
        EditorOperationDefinition transition{
            "cinematics.open_asset",
            "Open a Sequence asset by GUID or project path.",
            "cinematics",
            {
                EditorOperationParameter{"assetGuid", EditorOperationParameterType::String, true,
                                         "Sequence 资产：GUID（cinematics.list_assets 可查）或项目路径"},
            },
            [&controller, sceneProvider](const nlohmann::json& parameters) {
                EditorOperationResult result{};
                DocumentSceneBase* scene = nullptr;
                if (!RequireScene(sceneProvider, result, scene)) {
                    return result;
                }
                const std::string guidText = parameters.value("assetGuid", std::string{});
                const AssetRecord* record =
                    FindOperationAsset(scene->GetAssetDatabase(), guidText, AssetType::Sequence);
                if (record == nullptr) {
                    result.code = "ASSET_NOT_FOUND";
                    result.message = "找不到该 Sequence 资产：" + guidText;
                    result.hints = {
                        "先用 cinematics.list_assets 查询可用 guid。",
                    };
                    return result;
                }
                const AssetGuid guid = record->guid;
                std::string message;
                if (controller.RequestOpenSequenceAsset(*scene, guid, message)) {
                    return OperationOk(std::move(message));
                }
                if (controller.HasPendingSequenceConfirmation()) {
                    result.code = "PENDING_CONFIRMATION";
                    result.message = "当前序列资产有未保存修改，编辑器已弹出确认框；"
                                     "需要用户在编辑器中确认后才能继续。";
                    result.hints = {
                        "先调用 cinematics.save 保存，再重试本操作。",
                    };
                    return result;
                }
                result.code = "OPEN_FAILED";
                result.message = message;
                return result;
            },
        };
        transition.requiresCleanDocument = true;
        registry.Register(std::move(transition), EditorOperationKind::Session);
    }

    {
        EditorOperationDefinition transition{
            "cinematics.revert",
            "Revert the open Sequence asset to its saved version.",
            "cinematics",
            {},
            [&controller, sceneProvider](const nlohmann::json&) {
                EditorOperationResult result{};
                if (!RequireSequenceAssetDocument(controller, result)) {
                    return result;
                }
                DocumentSceneBase* scene = nullptr;
                if (!RequireScene(sceneProvider, result, scene)) {
                    return result;
                }
                std::string message;
                if (controller.RequestRevertSequenceAsset(*scene, message)) {
                    return OperationOk(std::move(message));
                }
                if (controller.HasPendingSequenceConfirmation()) {
                    result.code = "PENDING_CONFIRMATION";
                    result.message = "当前序列资产有未保存修改，编辑器已弹出确认框；"
                                     "需要用户在编辑器中确认后才能继续。";
                    result.hints = {
                        "先调用 cinematics.save 保存，再重试本操作。",
                    };
                    return result;
                }
                result.code = "REVERT_FAILED";
                result.message = message;
                return result;
            },
        };
        transition.requiresCleanDocument = true;
        registry.Register(std::move(transition), EditorOperationKind::Session);
    }

    {
        EditorOperationDefinition transition{
            "cinematics.close_to_embedded",
            "Close the external Sequence asset and return to Scene Cinematics.",
            "cinematics",
            {},
            [&controller, sceneProvider](const nlohmann::json&) {
                EditorOperationResult result{};
                DocumentSceneBase* scene = nullptr;
                if (!RequireScene(sceneProvider, result, scene)) {
                    return result;
                }
                std::string message;
                if (controller.RequestCloseSequenceAsset(*scene, message)) {
                    return OperationOk(std::move(message));
                }
                if (controller.HasPendingSequenceConfirmation()) {
                    result.code = "PENDING_CONFIRMATION";
                    result.message = "当前序列资产有未保存修改，编辑器已弹出确认框；"
                                     "需要用户在编辑器中确认后才能继续。";
                    result.hints = {
                        "先调用 cinematics.save 保存，再重试本操作。",
                    };
                    return result;
                }
                result.code = "CLOSE_FAILED";
                result.message = message;
                return result;
            },
        };
        transition.requiresCleanDocument = true;
        transition.exposureMask = EditorOperationExposureMask::Human;
        registry.Register(std::move(transition), EditorOperationKind::Session);
    }
}

} // namespace HIKARI::EDITOR

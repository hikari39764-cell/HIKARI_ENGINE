#include <algorithm>
#include <string>
#include <unordered_map>
#include <utility>

#include <json.hpp>

#include "Assets/Vfx/Serialization/HIKARI_VfxSourceJson.h"
#include "Editor/Assets/HIKARI_AssetFileValidation.h"
#include "Editor/Commands/HIKARI_EditorOperationRegistry.h"
#include "Editor/Workspaces/Vfx/HIKARI_VfxOperationSections.h"
#include "Editor/Workspaces/Vfx/HIKARI_VfxOperationSupport.h"

namespace HIKARI::EDITOR {
namespace {
using Json = nlohmann::json;
using VFXOPERATIONS::ContextData;
using VFXOPERATIONS::RequireDocument;

std::unordered_map<std::string, const Json*> IndexLayers(const Json& document) {
    std::unordered_map<std::string, const Json*> layers{};
    const auto emitters = document.find("emitters");
    if (emitters != document.end() && emitters->is_array())
        for (const Json& layer : *emitters)
            if (layer.is_object() && !layer.value("id", std::string{}).empty())
                layers.emplace(layer["id"].get<std::string>(), &layer);
    return layers;
}

// 適用の前後（どちらも書き出した JSON）から、層ごとの追加・削除・変更と、文書直下で変わった欄を求める。
Json DescribeChanges(const Json& before, const Json& after) {
    const auto beforeLayers = IndexLayers(before);
    const auto afterLayers = IndexLayers(after);
    Json changes{{"layersAdded", Json::array()},
                 {"layersRemoved", Json::array()},
                 {"layersChanged", Json::array()},
                 {"documentFields", Json::array()}};
    for (const Json& layer : after["emitters"]) {
        const std::string id = layer["id"].get<std::string>();
        const auto previous = beforeLayers.find(id);
        if (previous == beforeLayers.end())
            changes["layersAdded"].push_back(id);
        else if (*previous->second != layer)
            changes["layersChanged"].push_back(id);
    }
    for (const Json& layer : before["emitters"]) {
        const std::string id = layer["id"].get<std::string>();
        if (afterLayers.find(id) == afterLayers.end())
            changes["layersRemoved"].push_back(id);
    }
    for (const char* key : {"name", "durationSeconds", "loop", "inputs"})
        if (before[key] != after[key])
            changes["documentFields"].push_back(key);
    return changes;
}

std::string SummarizeChanges(const Json& changes, size_t layerCount) {
    return std::to_string(layerCount) + " layers (added " + std::to_string(changes["layersAdded"].size()) +
           ", changed " + std::to_string(changes["layersChanged"].size()) + ", removed " +
           std::to_string(changes["layersRemoved"].size()) + ")";
}

std::string FirstErrorText(const Json& diagnostics) {
    for (const Json& diagnostic : diagnostics) {
        if (diagnostic.value("severity", std::string{}) != "error")
            continue;
        std::string text = diagnostic.value("message", std::string{});
        if (diagnostic.contains("path"))
            text += " [" + diagnostic["path"].get<std::string>() + "]";
        return text;
    }
    return {};
}

EditorOperationResult ApplyVfxDocument(VfxWorkspaceController& controller, AssetDatabase& database,
                                       const Json& parameters) {
    const bool hasDocument = parameters.contains("document");
    const bool hasPatch = parameters.contains("patch");
    if (hasDocument == hasPatch)
        return OperationFailure("VFX_APPLY_ARGUMENTS",
                                "Pass exactly one of 'document' (a complete .hvfx object) or 'patch' (a merge-patch)");
    const VFX::VfxAssetData* current = controller.GetAsset();
    if (current == nullptr)
        return OperationFailure("VFX_APPLY_FAILED", "No VFX document is open");
    const bool dryRun = parameters.value("dryRun", false);

    // 現在の文書を書き出した JSON が土台。document はそれを丸ごと置き換え、patch は merge-patch で重ねる。
    const Json before = VFX::SERIALIZATION::MakeVfxSourceJson(*current);
    Json source = hasDocument ? parameters.at("document") : before;
    if (hasPatch) {
        std::string error{};
        if (!VFX::SERIALIZATION::ApplyVfxSourcePatch(source, parameters.at("patch"), error))
            return OperationFailure("VFX_APPLY_PATCH_INVALID", error);
    }

    // 読み手と検証は取り込み・ファイル検査と同じ関数。エラーが一つでもあれば文書は変えない。
    VfxSourceCheck check = CheckVfxSource(source, &database);
    Json data = ContextData(controller);
    data["dryRun"] = dryRun;
    data["documentChanged"] = false;
    data["errors"] = check.errors;
    data["warnings"] = check.warnings;
    data["diagnostics"] = std::move(check.diagnostics);
    if (!check.parsed || check.errors != 0u) {
        EditorOperationResult result = OperationFailure(
            "VFX_APPLY_REJECTED", std::string(dryRun ? "Dry run: would be rejected" : "Rejected") +
                                      "; the open document was not changed. " + std::to_string(check.errors) +
                                      " error(s), first: " + FirstErrorText(data["diagnostics"]));
        result.data = std::move(data);
        result.hints.push_back("Each diagnostic's 'path' points into the object you passed (for a patch: the document "
                               "after merging); fix the errors and call vfx.apply again");
        return result;
    }

    const Json changes = DescribeChanges(before, VFX::SERIALIZATION::MakeVfxSourceJson(check.asset));
    const size_t layerCount = check.asset.emitters.size();
    data["layerCount"] = layerCount;
    data["changes"] = changes;
    if (dryRun)
        return OperationOk("Dry run: valid, nothing written. Would produce " + SummarizeChanges(changes, layerCount),
                           std::move(data));

    const uint64_t revisionBefore = controller.GetDocument().GetRevision();
    std::string message{};
    if (!controller.ApplyAsset(std::move(check.asset), message))
        return OperationFailure("VFX_APPLY_FAILED", message);
    const auto& document = controller.GetDocument();
    const bool documentChanged = document.GetRevision() != revisionBefore;
    data["documentChanged"] = documentChanged;
    data["dirty"] = document.IsDirty();
    data["revision"] = document.GetRevision();
    // 引数の評価順に依らないよう、data を動かす前にメッセージを作る。
    std::string summary = documentChanged
                              ? "VFX document updated in one undo step: " + SummarizeChanges(changes, layerCount)
                              : "No VFX changes: the result equals the open document";
    return OperationOk(std::move(summary), std::move(data));
}
} // namespace

void RegisterVfxApplyOperation(EditorOperationRegistry& registry, VfxWorkspaceController& controller,
                               std::function<AssetDatabase*()> databaseProvider) {
    EditorOperationDefinition definition{
        "vfx.apply",
        "Write the open effect in one step: pass 'document' (a complete .hvfx JSON object, replaces the whole effect) or "
        "'patch' (a JSON merge-patch, RFC 7386, merged into the open effect). Runs the same reader and validation as "
        "import and 'hikari validate'; any error rejects the whole call and leaves the document unchanged, otherwise "
        "the result is ONE undo step shown in the inspector, timeline and preview. Warnings (including unknown, ignored "
        "field names) come back in 'diagnostics'. A structure, type or enum-name problem stops the reader at the first "
        "one (reported alone); range and reference problems are all listed together. Read vfx.capabilities for the "
        "format before writing.",
        "vfx",
        {
            {"document",
             EditorOperationParameterType::Json,
             false,
             "A complete .hvfx document object (version, name, durationSeconds, loop, inputs, emitters). Replaces the "
             "open effect. Exactly one of document and patch.",
             {{"type", "object"}}},
            {"patch",
             EditorOperationParameterType::Json,
             false,
             "JSON merge-patch applied to the open effect's .hvfx form: objects merge, null removes a key, other values "
             "and arrays replace whole. The one extension: 'emitters' is an array of layer objects matched by 'id' - an "
             "existing id is merge-patched, a new id is appended as a new (complete) layer, and a layer object with "
             "\"__remove\": true deletes that layer (references to it from other layers are then reported as errors). "
             "Arrays inside a layer (effects, keys, stops, ...) replace as a whole. Exactly one of document and patch.",
             {{"type", "object"}}},
            {"dryRun", EditorOperationParameterType::Bool, false,
             "Only check: return the diagnostics and the layers that would change, write nothing"},
        },
        [&controller, databaseProvider](const nlohmann::json& parameters) {
            EditorOperationResult result{};
            AssetDatabase* database = RequireDocument(controller, databaseProvider, result);
            if (database == nullptr)
                return result;
            return ApplyVfxDocument(controller, *database, parameters);
        }};
    definition.searchTerms = {"vfx apply", "write vfx document", "patch vfx",     "merge patch",
                              "整份写入",  "特效补丁",           "エフェクト一括"};
    registry.Register(std::move(definition), EditorOperationKind::Mutation);
}

} // namespace HIKARI::EDITOR

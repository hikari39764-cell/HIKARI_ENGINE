#include "Animation/StateMachine/HIKARI_AnimationStateMachineAssetImporter.h"

#include <string>
#include <unordered_set>
#include <variant>
#include <vector>

#include <json.hpp>

#include "Animation/StateMachine/HIKARI_AnimationStateMachineAsset.h"
#include "Assets/Importers/HIKARI_AssetImporterRegistry.h"
#include "Assets/Importers/HIKARI_StructuredAssetImporters.h"

namespace HIKARI {
namespace {
AssetImportResult ImportAnimationStateMachine(const std::filesystem::path& sourcePath, const AssetGuid& guid) {
    AssetImportResult result{};
    AnimationStateMachineAsset asset{};
    std::string error{};

    result.success = LoadAnimationStateMachineAsset(sourcePath, guid, asset, &error);
    const auto issues = result.success ? ANIMATION::ValidateAnimationStateMachine(asset.definition)
                                       : std::vector<ANIMATION::AnimationStateMachineValidationIssue>{};
    size_t errorCount = 0u;
    for (const auto& issue : issues) {
        if (!issue.error)
            continue;
        ++errorCount;
        if (error.empty())
            error = issue.message;
    }

    std::unordered_set<std::string> dependencyGuids{};
    const auto addModelDependency = [&result, &dependencyGuids](const AssetGuid& modelAssetId, const char* role) {
        if (modelAssetId.value.empty() || !dependencyGuids.insert(modelAssetId.value).second) {
            return;
        }
        result.dependencies.push_back(AssetDependencyDesc{modelAssetId, {}, role});
    };
    addModelDependency(asset.definition.previewModelAssetId, "Animation Preview Model");
    for (const ANIMATION::AnimationState& state : asset.definition.states) {
        if (const auto* clip = std::get_if<ANIMATION::AnimationClipMotion>(&state.motion)) {
            addModelDependency(clip->clip.modelAssetId, "Animation Clip Model");
            continue;
        }
        const auto& blendTree = std::get<ANIMATION::AnimationBlendTree1DMotion>(state.motion);
        for (const auto& sample : blendTree.samples) {
            addModelDependency(sample.clip.modelAssetId, "Animation Blend Sample Model");
        }
    }
    result.success = result.success && errorCount == 0u;
    result.message = result.success ? "Animation state machine asset validated"
                                    : "Animation state machine validation failed: " + error;
    result.diagnosticsJson = nlohmann::json{
        {"kind", "AnimationStateMachine"},
        {"stateCount", asset.definition.states.size()},
        {"parameterCount", asset.definition.parameters.size()},
        {"transitionCount", asset.definition.transitions.size()},
        {"validationIssueCount", issues.size()},
        {"validationErrorCount", errorCount},
        {"valid",
         result.success}}.dump(2);
    return result;
}
} // namespace

void RegisterAnimationAssetImporters(AssetImporterRegistry& registry) {
    RegisterStructuredAssetImporter(registry, ASSETS::SEMANTICS::AssetImporterKind::AnimationStateMachine,
                                    "AnimationStateMachineAssetStore", ImportAnimationStateMachine);
}
} // namespace HIKARI

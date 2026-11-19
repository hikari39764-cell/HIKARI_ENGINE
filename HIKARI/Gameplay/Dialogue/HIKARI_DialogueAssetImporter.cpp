#include "Gameplay/Dialogue/HIKARI_DialogueAssetImporter.h"

#include <string>
#include <vector>

#include <json.hpp>

#include "Assets/Importers/HIKARI_AssetImporterRegistry.h"
#include "Assets/Importers/HIKARI_StructuredAssetImporters.h"
#include "Gameplay/Dialogue/HIKARI_DialogueAsset.h"

namespace HIKARI {
namespace {
AssetImportResult ImportDialogue(const std::filesystem::path& sourcePath, const AssetGuid& guid) {
    AssetImportResult result{};
    DialogueAsset asset{};
    std::string error{};

    result.success = LoadDialogueAsset(sourcePath, guid, asset, &error);
    const auto issues = result.success ? DIALOGUE::ValidateDialogue(asset.definition)
                                       : std::vector<DIALOGUE::DialogueValidationIssue>{};
    size_t errorCount = 0u;
    for (const auto& issue : issues) {
        if (issue.error) {
            ++errorCount;
            if (error.empty())
                error = issue.message;
        }
    }
    result.success = result.success && errorCount == 0u;
    result.message = result.success ? "Dialogue asset validated" : "Dialogue asset validation failed: " + error;
    result.diagnosticsJson =
        nlohmann::json{
            {"kind", "Dialogue"},
            {"nodeCount", asset.definition.nodes.size()},
            {"validationIssueCount", issues.size()},
            {"validationErrorCount", errorCount},
            {"valid", result.success},
        }
            .dump(2);
    return result;
}
} // namespace

void RegisterDialogueAssetImporters(AssetImporterRegistry& registry) {
    RegisterStructuredAssetImporter(registry, ASSETS::SEMANTICS::AssetImporterKind::Dialogue, "DialogueAssetStore",
                                    ImportDialogue);
}
} // namespace HIKARI

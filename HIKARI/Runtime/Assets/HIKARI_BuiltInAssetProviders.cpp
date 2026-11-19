#include "Runtime/Assets/HIKARI_BuiltInAssetProviders.h"

#include "Animation/StateMachine/HIKARI_AnimationStateMachineAssetImporter.h"
#include "Assets/Importers/HIKARI_AssetImporterRegistry.h"
#include "Gameplay/Dialogue/HIKARI_DialogueAssetProviders.h"
#include "Scene/Assets/HIKARI_AssetUsageAnalyzer.h"
#include "Scene/Assets/HIKARI_SceneAssetImporters.h"

namespace HIKARI::RUNTIME {

void InstallBuiltInAssetProviders() {
    AddAssetImporterProvider(&RegisterSceneAssetImporters);
    AddAssetImporterProvider(&RegisterAnimationAssetImporters);
    AddAssetImporterProvider(&RegisterDialogueAssetImporters);
    AddProjectAssetUsageContributor(&CollectDialogueProjectAssetUsage);
}

} // namespace HIKARI::RUNTIME

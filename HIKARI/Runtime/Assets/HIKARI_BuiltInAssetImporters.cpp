#include "Runtime/Assets/HIKARI_BuiltInAssetImporters.h"

#include "Animation/StateMachine/HIKARI_AnimationStateMachineAssetImporter.h"
#include "Assets/Importers/HIKARI_AssetImporterRegistry.h"
#include "Gameplay/Dialogue/HIKARI_DialogueAssetImporter.h"
#include "Scene/Assets/HIKARI_SceneAssetImporters.h"

namespace HIKARI::RUNTIME {

void InstallBuiltInAssetImporterProviders() {
    AddAssetImporterProvider(&RegisterSceneAssetImporters);
    AddAssetImporterProvider(&RegisterAnimationAssetImporters);
    AddAssetImporterProvider(&RegisterDialogueAssetImporters);
}

} // namespace HIKARI::RUNTIME

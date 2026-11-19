#pragma once

#include "Runtime/SceneSession/Assets/HIKARI_DocumentSceneAssetBindings.h"
#if defined(HIKARI_WITH_EDITOR)
#include "Runtime/SceneSession/Baking/HIKARI_DocumentSceneBakeCoordinator.h"
#endif
#include "Runtime/SceneSession/Camera/HIKARI_DocumentSceneCameraRuntimeState.h"
#include "Runtime/SceneSession/Editor/HIKARI_DocumentSceneEditorState.h"
#include "Runtime/SceneSession/Lighting/HIKARI_DocumentSceneLightingRuntimeState.h"
#include "Runtime/SceneSession/Persistence/HIKARI_DocumentSceneIdentityState.h"
#include "Runtime/SceneSession/Runtime/HIKARI_DocumentSceneRuntimeState.h"

namespace HIKARI {

struct DocumentSceneState {
    DocumentSceneIdentityState identity{};
    DocumentSceneCameraRuntimeState camera{};
    DocumentSceneRuntimeState runtime{};
    DocumentSceneAssetBindings assets{};
    DocumentSceneLightingRuntimeState lighting{};
    DocumentSceneEditorState editor{};
#if defined(HIKARI_WITH_EDITOR)
    DocumentSceneBakeCoordinator baking{};
#endif
};

} // namespace HIKARI

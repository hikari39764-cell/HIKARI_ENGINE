#pragma once

#include <cstdint>
#include <optional>

#include "Render3D/Core/HIKARI_Camera3D.h"
#include "Scene/Sequencer/Runtime/HIKARI_SequencePresentationState.h"
#include "Render3D/Core/HIKARI_RenderView.h"
#include "Render3D/Debug/HIKARI_DebugCameraController3D.h"
#include "Scene/Camera/HIKARI_CameraRigService.h"
#include "Scene/Camera/HIKARI_ViewpointCamera.h"
#include "Scene/HIKARI_CameraDirector.h"
#include "Scene/Sequencer/Runtime/HIKARI_SequencePlaybackTypes.h"
#include "Scene/HIKARI_SceneObjectId.h"
#include "Scene/Sequencer/Runtime/HIKARI_SequencePlaybackService.h"

namespace HIKARI {

struct DocumentSceneCameraRuntimeState {
    Camera3D editorCamera{};
    Camera3D gameplayCamera{};
    CameraDirector director{};
    CAMERA::CameraRigService rigService{};
    SEQUENCER::SequencePlaybackHandle currentCameraSequenceHandle{};
    RENDER3D::ResolvedCameraFrame resolvedFrame{};
    DebugCameraController3D debugCamera{};
    DebugCameraController3D runtimePreviewCamera{};
    // 開発コマンド freecam の自由視点。有効な間、解決したゲームの相机の位置と向きを置き換える（Play の間だけ）。
    DebugCameraController3D freeCamera{};
    // play.run の指定機位。主ビューへ渡す相机だけを置き換える（ゲームの相机・監听・快照・流体の観測者は置き換えない）。
    // Play の間だけ有効。appliedViewCameraOverrideRevision は前のフレームで使った revision（0 は覆盖なし）。
    std::optional<CAMERA::ViewCameraOverride> viewCameraOverride{};
    uint64_t appliedViewCameraOverrideRevision = 0;
    Camera3D editorCameraSnapshot{};
    Camera3D editorCameraPreviewSnapshot{};
    DebugCameraController3D editorDebugCameraSnapshot{};
    SceneObjectId editorCameraPreviewObjectId{};
    CameraOverrideToken editorCameraPreviewToken{};
    SEQUENCER::SequencePresentationState presentation{};
    SEQUENCER::SequencePlaybackService sequencePlayback{};
    SEQUENCER::SequencePlaybackHandle sequencePreview{};
    Camera3D sequencePreviewSnapshot{};
    bool sequencePreviewSnapshotActive = false;
    bool editorCameraCutPending = false;
    bool runtimePreviewCameraActive = false;
    bool runtimeSceneCameraActive = false;
    bool freeCameraActive = false;
};

} // namespace HIKARI

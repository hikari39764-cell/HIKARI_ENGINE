#pragma once
#include "Assets/Vfx/HIKARI_VfxAssetData.h"
#include "Assets/Vfx/HIKARI_VfxValidation.h"
#include "Editor/Views/Director/HIKARI_EditorDirectorCameraController.h"
#include "Render3D/Core/HIKARI_RenderView.h"
#include "Scene/Vfx/HIKARI_VfxPlaybackService.h"
#include "Scene/Vfx/HIKARI_VfxRenderInputMailbox.h"
#include <array>
#include <cstdint>
#include <functional>
#include <json.hpp>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>
namespace HIKARI {
struct SceneEnvironment;
}
namespace HIKARI::RENDER3D::GPUDRIVEN {
struct GpuDrivenSceneSource;
}
namespace HIKARI::RENDER3D::LIGHTING {
struct SceneLightingSet;
}
namespace HIKARI::EDITOR {
struct EditorViewInstance;
struct VfxPreviewBounds;
struct VfxPreviewCameraSpec;
class VfxWorkspaceController;
class VfxPreviewSession final {
public:
    using PreviewNamespaceRetireCallback = std::function<void(uint64_t)>;
    VfxPreviewSession();
    ~VfxPreviewSession();
    void Deactivate(RENDER3D::RenderViewId viewId);
    void BindSource(const VFX::VfxAssetData&, const AssetGuid&, bool runtimeChanged);
    bool CopyFrom(const VfxPreviewSession&, std::string& message);
    void AcknowledgePreviewRenderInput();
    float GetRequestedPreviewSeconds() const noexcept { return previewSeekTarget_.value_or(previewElapsedSeconds_); }
    RENDER3D::RenderViewId GetActivePreviewViewId() const noexcept { return activePreviewViewId_; }

    void ClearSoloEmitter() noexcept;
    nlohmann::json DescribeBackgroundPreview() const;
    bool FocusPreviewAsset(std::string_view emitterId = {});
    float GetPreviewElapsedSeconds() const noexcept;
    float GetPreviewLoopEndSeconds() const noexcept;
    float GetPreviewLoopStartSeconds() const noexcept;
    float GetPreviewPlaybackSpeed() const noexcept;
    float GetPreviewTimelineDuration() const noexcept;
    const std::string& GetSoloEmitterId() const noexcept;
    bool IsBackgroundPreviewSettled() const noexcept;
    bool IsEmitterHidden(std::string_view emitterId) const noexcept;
    bool IsEmitterPreviewVisible(std::string_view emitterId) const noexcept;
    bool IsPreviewLoopEnabled() const noexcept;
    bool IsPreviewPaused() const noexcept;
    bool IsPreviewPlaying() const noexcept;
    void NormalizePreviewTimelineRange() noexcept;

    void NotifyEmitterVisibilityChanged() noexcept;
    void PausePreview(bool paused);
    bool PlayPreview(std::string& outMessage);
    bool PrepareBackgroundPreview(EditorViewInstance& view, float timeSeconds, std::string& outMessage);

    void ResetPreviewInputs();
    bool RestartPreview(std::string& outMessage);

    bool SeekPreview(float seconds, std::string& outMessage);
    void SetEmitterHidden(std::string_view emitterId, bool hidden) noexcept;
    // 網格出力の模型の包囲箱を引く関数（取景に使う）。副本にも写す。
    void SetModelBoundsLookup(std::function<bool(std::string_view, MATH::Vec3&, MATH::Vec3&)> lookup) {
        modelBounds_ = std::move(lookup);
    }
    // 後台撮影の副本に、背景（表示値の RGB）と参照網格の表示を指定する。表示中の工作区には使わない。
    void SetBackdrop(const std::array<float, 3>& rgb) noexcept { previewBackdrop_ = rgb; }
    void SetGuideGrid(bool visible) noexcept {
        showPreviewGrid_ = visible;
        if (visible)
            previewCleanView_ = false;
    }
    bool SetPreviewInput(std::string_view inputId, const VFX::VfxValue& value, std::string& outMessage);
    // 参照網格と座標軸をまとめて消す（分析用の撮影で、覆う面積に網格が混ざらないように）。
    void SetCleanView(bool clean) noexcept {
        previewCleanView_ = clean;
        previewNeedsRedraw_ = true;
    }
    // 後台撮影の副本で、指定した層（とその子孫）だけを描く。表示の設定や文書は動かさない。ClearOnlyLayers で戻す。
    void SetOnlyLayers(const std::vector<std::string>& layerIds);
    void ClearOnlyLayers() noexcept;
    bool HasLayer(std::string_view layerId) const noexcept { return FindEmitter(layerId) != nullptr; }
    std::vector<std::string> LayerIds() const;
    // 特効全体の範囲（取景用）。文書が開いていなければ valid が false。
    VfxPreviewBounds EstimateFramingBounds() const;
    const Camera3D& GetPreviewCamera() const noexcept { return cameraController_.GetCamera(); }
    // 機位を置く。操作用のカメラの状態も合わせるので、続けてマウスで動かせる。
    void SetPreviewCamera(const Camera3D& camera);
    // 預設や明示の機位を、特効の範囲から実際のカメラにして置く（aspect は描画先の縦横比）。
    bool ApplyCameraSpec(const VfxPreviewCameraSpec& spec, float aspect);
    void SetPreviewLoopEnabled(bool enabled) noexcept;
    void SetPreviewLoopRange(float startSeconds, float endSeconds) noexcept;
    void SetPreviewNamespaceRetireCallback(PreviewNamespaceRetireCallback callback);
    void SetPreviewPlaybackSpeed(float speed) noexcept;
    void SetSoloEmitter(std::string_view emitterId) noexcept;
    bool StepPreviewFrame(int frameCount, std::string& outMessage);
    void StopPreview();
    void SubmitPreviewRequest(EditorViewInstance& previewView, bool canvasVisible);
    // 作業用の主光源（固定の太陽）を向きと明るさから作り直す。
    void UpdatePreviewKeyLight();
    void TickBackgroundPreview(EditorViewInstance& view, uint64_t frameIndex);
    void UpdatePreview(uint64_t frameIndex, float deltaSeconds);

private:
    friend class VfxWorkspaceController;
    std::vector<VFX::VfxParameterOverride> BuildPreviewParameters() const;
    bool PublishPreviewRenderInput(
        VFX::VfxRenderInputPublishMode mode = VFX::VfxRenderInputPublishMode::RequireAcknowledged);
    bool RebuildPreviewProgram(std::string& outMessage);
    void ReleasePreviewNamespace();
    bool SeekActivePreview(float seconds, std::string& outMessage, bool supersedePending = false);
    void NotifyEmitterStructureChanged() noexcept;
    const VFX::VfxEmitterData* FindEmitter(std::string_view id) const;
    const VFX::VfxExposedInputData* FindInput(std::string_view id) const;
    std::shared_ptr<const VFX::VfxAssetData> source_;
    AssetGuid sourceGuid_;
    std::string statusMessage_;
    VFX::VfxPlaybackService playbackService_{};
    VFX::VfxPlaybackHandle previewHandle_{};
    std::shared_ptr<const VFX::VfxProgram> previewProgram_{};
    VFX::VfxRenderInputMailbox previewRenderMailbox_{};
    std::unordered_map<std::string, VFX::VfxValue> previewInputOverrides_{};
    bool previewProgramDirty_ = true;
    uint64_t previewFrameIndex_ = 0u;
    float previewAccumulatedDeltaSeconds_ = 0.0f;
    float previewElapsedSeconds_ = 0.0f;
    std::optional<float> previewSeekTarget_{};
    float previewPlaybackSpeed_ = 1.0f;
    bool previewPlaying_ = false;
    bool previewPaused_ = false;
    // 停止中に同じ内容を毎フレーム描き直すと bloom がわずかに揺れる。
    // 変化があったフレームだけ再描画するためのマーカー。
    bool previewNeedsRedraw_ = true;
    bool backgroundFrozenPrepared_ = false;
    uint64_t previewContentRevision_ = 0u;
    bool previewRestartPending_ = false;
    float previewRestartDelaySeconds_ = 0.0f;
    bool previewLoopEnabled_ = true;
    bool previewLoopRangeInitialized_ = false;
    float previewLoopStartSeconds_ = 0.0f;
    float previewLoopEndSeconds_ = 5.0f;
    EditorDirectorCameraController cameraController_{};
    uint64_t cameraRevision_ = 1u;
    bool cameraCutPending_ = true;
    bool previewCleanView_ = false;
    bool previewBypassAdjustments_ = false;
    bool showPreviewGrid_ = true;
    bool showPreviewAxes_ = true;
    RENDER3D::RenderViewId activePreviewViewId_{};
    std::unique_ptr<RENDER3D::GPUDRIVEN::GpuDrivenSceneSource> emptySceneSource_{};
    std::unique_ptr<SceneEnvironment> previewEnvironment_{};
    std::unique_ptr<RENDER3D::LIGHTING::SceneLightingSet> previewLighting_{};
    // 预览の流体域の発光の回読（描画が足し、次に描く前に再生側へ渡す。流体の発光に付いて行く灯が読む）。
    std::shared_ptr<std::vector<RENDER3D::FLUID::FluidGlowReport>> previewGlowReports_ =
        std::make_shared<std::vector<RENDER3D::FLUID::FluidGlowReport>>();
    PreviewNamespaceRetireCallback previewNamespaceRetireCallback_{};
    float previewLightYaw_ = -35.0f;
    // 1 で表示の白に当たる照度の倍率。
    float previewLightIntensity_ = 2.0f;
    // 一様な背景の明るさ（表示参照）。
    std::array<float, 3> previewBackdrop_{0.025f, 0.025f, 0.025f};
    std::function<bool(std::string_view, MATH::Vec3&, MATH::Vec3&)> modelBounds_{};
    std::unordered_set<std::string> hiddenEmitterIds_{};
    // SetOnlyLayers の指定（子孫まで広げたもの）。onlyLayersActive_ が偽なら無視する。
    std::unordered_set<std::string> onlyLayerIds_{};
    bool onlyLayersActive_ = false;
    std::string soloEmitterId_{};
    std::vector<VFX::VfxDiagnostic> diagnostics_{};
};
} // namespace HIKARI::EDITOR

#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "HIKARI_EditorAuthoringPreview.h"
#include "Editor/Views/HIKARI_EditorViewInstance.h"
#include "Editor/Workspaces/Vfx/HIKARI_VfxPreviewCamera.h"
#include "Editor/Workspaces/Vfx/HIKARI_VfxPreviewSession.h"

namespace HIKARI::EDITOR {

// 一枚の後台撮影の指定。いずれもこの一枚の副本にだけ掛かり、元の工作区の設定や文書は動かさない。
struct VfxBackgroundCaptureSetup {
    float timeSeconds = 0.0f;
    uint32_t width = 768u;
    uint32_t height = 768u;
    // 無ければ元の背景のまま。
    std::optional<std::array<float, 3>> backdrop;
    // 無ければ元の網格の設定のまま。
    std::optional<bool> grid;
    // 参照網格と座標軸を消す（分析用）。
    bool cleanView = false;
    // 無ければ元の機位のまま。
    std::optional<VfxPreviewCameraSpec> camera;
    // 無ければ全ての層。あれば、その層（と子孫）だけ描く。
    std::optional<std::vector<std::string>> layers;
};

// 特効プレビューの副本を不変な文書として独立 namespace で再生し、一枚の PNG に撮る。
// 表示中の再生・GPU mailbox・カメラを奪わないので、停止後も撮り直せる。authoring.preview の連続撮影と、
// エディタの分析窓（黒背景と白背景の 2 枚）が同じ仕組みを使う。
class VfxBackgroundCapture {
public:
    VfxBackgroundCapture();
    ~VfxBackgroundCapture();
    VfxBackgroundCapture(const VfxBackgroundCapture&) = delete;
    VfxBackgroundCapture& operator=(const VfxBackgroundCapture&) = delete;

    // source の副本を作って撮影を始める。PNG は libraryRoot/EditorAI/Captures に書く。
    EditorOperationResult Start(const VfxPreviewSession& source, const VfxBackgroundCaptureSetup& setup,
                                const std::filesystem::path& libraryRoot, nlohmann::json metadata);
    // 撮影が終わって結果が読まれるまで、毎フレーム呼ぶ。
    void Tick(uint64_t frameIndex);
    void Fail(std::string error) { capture_.Fail(std::move(error)); }
    EditorOperationResult Poll();
    void Cancel();
    bool IsPending() const noexcept { return capture_.IsPending(); }
    RENDER3D::RenderViewId ViewId() const noexcept { return capture_.ViewId(); }

private:
    EditorViewInstance view_;
    uint64_t previewId_;
    std::unique_ptr<VfxPreviewSession> preview_;
    EditorAuthoringPreview capture_;
};

} // namespace HIKARI::EDITOR

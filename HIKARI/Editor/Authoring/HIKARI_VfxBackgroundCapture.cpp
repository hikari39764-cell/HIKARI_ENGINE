#include "HIKARI_VfxBackgroundCapture.h"

#include <utility>

#include "Render3D/Core/HIKARI_MeshRenderer.h"

namespace HIKARI::EDITOR {

VfxBackgroundCapture::VfxBackgroundCapture() : previewId_(AllocateAuthoringPreviewViewId()), capture_({previewId_}) {
    view_.renderViewId = {previewId_};
}

VfxBackgroundCapture::~VfxBackgroundCapture() { Cancel(); }

EditorOperationResult VfxBackgroundCapture::Start(const VfxPreviewSession& source,
                                                  const VfxBackgroundCaptureSetup& setup,
                                                  const std::filesystem::path& libraryRoot, nlohmann::json metadata) {
    std::string message;
    // 撮影は不変な文書スナップショットを独立 namespace で再生する。
    // 表示中の再生・GPU mailbox・カメラを奪わず、停止後も再撮影できる。
    preview_ = std::make_unique<VfxPreviewSession>();
    preview_->SetPreviewNamespaceRetireCallback([](uint64_t id) { MESHRENDERER::ReleaseParticleNamespace(id); });
    if (!preview_->CopyFrom(source, message)) {
        preview_.reset();
        return {false, "PREVIEW_FAILED", message};
    }
    view_.extent = {setup.width, setup.height};
    // 背景・網格・機位・層の指定はこの後台の副本にだけ掛ける。人の見ている工作区の設定は動かさない。
    if (setup.backdrop)
        preview_->SetBackdrop(*setup.backdrop);
    if (setup.grid)
        preview_->SetGuideGrid(*setup.grid);
    if (setup.cleanView)
        preview_->SetCleanView(true);
    if (setup.camera && !preview_->ApplyCameraSpec(*setup.camera, view_.extent.Aspect())) {
        preview_.reset();
        return {false, "PREVIEW_FAILED", "No VFX document is open"};
    }
    if (setup.layers)
        preview_->SetOnlyLayers(*setup.layers);
    if (!preview_->PrepareBackgroundPreview(view_, setup.timeSeconds, message)) {
        preview_.reset();
        return {false, "PREVIEW_FAILED", message};
    }
    return capture_.Start(libraryRoot, std::move(metadata));
}

void VfxBackgroundCapture::Tick(uint64_t frameIndex) {
    if (!capture_.IsPending() || !preview_)
        return;
    preview_->TickBackgroundPreview(view_, frameIndex);
    capture_.Tick(preview_->IsBackgroundPreviewSettled(), preview_->DescribeBackgroundPreview());
}

EditorOperationResult VfxBackgroundCapture::Poll() {
    auto result = capture_.Poll();
    if (!capture_.IsPending())
        preview_.reset();
    return result;
}

void VfxBackgroundCapture::Cancel() {
    capture_.Cancel();
    preview_.reset();
}

} // namespace HIKARI::EDITOR

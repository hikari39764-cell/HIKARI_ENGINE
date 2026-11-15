#pragma once
#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>
#include "Editor/Commands/HIKARI_EditorOperationRegistry.h"
#include "Editor/Preview/HIKARI_ContactSheet.h"
#include "Render3D/Views/HIKARI_EditorInteractiveViewRenderer.h"

namespace HIKARI {
class DocumentSceneBase;
}

namespace HIKARI::EDITOR {
uint64_t AllocateAuthoringPreviewViewId() noexcept;

// authoring.preview の times（1〜kMaximumAuthoringPreviewTimes 個の有限で 0 以上の秒）、無ければ time、それも無ければ
// fallbackSeconds を一つ読む。形が合わなければ INVALID_TIMES。
EditorOperationResult ReadPreviewTimes(const nlohmann::json& parameters, float fallbackSeconds,
                                       std::vector<float>& times);
// authoring.preview の contactSheet を読む。指定が無ければ layout は空のまま。times と一緒でなければ INVALID_CONTACT_SHEET。
EditorOperationResult ReadPreviewContactSheet(const nlohmann::json& parameters,
                                              std::optional<ContactSheetLayout>& layout);
// 撮れた各時刻の画像を、時刻を添えて一枚の接触表に並べる。images と times は同じ順で同じ数。
// 結果は WriteContactSheet の data、書けなければ {error}。
nlohmann::json WriteTimelineContactSheet(const nlohmann::json& images, const std::vector<float>& times,
                                         const ContactSheetLayout& layout);

// 文書の準備完了と画像読回しの境界を共有する。文書/再生状態は所有しない。
class EditorAuthoringPreview {
public:
    explicit EditorAuthoringPreview(RENDER3D::RenderViewId viewId) : viewId_(viewId) {}
    ~EditorAuthoringPreview();
    EditorOperationResult Start(const std::filesystem::path& libraryRoot, nlohmann::json metadata);
    void Tick(bool documentReady, nlohmann::json diagnostics = nlohmann::json::object());
    void Fail(std::string error) { error_ = std::move(error); }
    EditorOperationResult Poll();
    void Cancel();
    bool IsPending() const noexcept { return pending_; }
    RENDER3D::RenderViewId ViewId() const noexcept { return viewId_; }

private:
    EditorOperationResult Pending() const;
    RENDER3D::RenderViewId viewId_;
    RENDER3D::EDITORVIEW::PreviewCaptureId captureId_ = 0;
    bool pending_ = false;
    std::string error_;
    std::string path_;
    nlohmann::json metadata_;
};

// 文書セッションの画像プレビュー。一枚で済むものも、数フレームかけて複数枚撮るものも同じ入口で扱う。
class EditorDocumentPreview {
public:
    virtual ~EditorDocumentPreview() = default;
    // authoring.preview の追加の選択肢（times、contactSheet、background、grid）のうち、このプレビューが使うもの。
    virtual bool SupportsOption(std::string_view option) const {
        (void)option;
        return false;
    }
    virtual EditorOperationResult Start(DocumentSceneBase& scene, const nlohmann::json& parameters) = 0;
    // 撮影が終わって結果が読まれるまで、毎フレーム呼ばれる。
    virtual void Tick(DocumentSceneBase& scene) { (void)scene; }
    virtual EditorOperationResult Poll() = 0;
    virtual void Cancel() = 0;
    virtual bool IsPending() const noexcept = 0;
};
} // namespace HIKARI::EDITOR

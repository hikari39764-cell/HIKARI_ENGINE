#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "Editor/Preview/HIKARI_PreviewAnalysis.h"
#include "Editor/Preview/HIKARI_PreviewImageFile.h"
#include "Editor/Workspaces/Vfx/HIKARI_VfxPreviewCamera.h"

namespace HIKARI::EDITOR {

class VfxBackgroundCapture;
class VfxPreviewSession;

// エディタのプレビュー窓で、いま見ているコマの覆う面積・明るい面積を数える。
// 低頻度（約 0.25 秒おき）に、窓と同じ機位・時刻・層の副本を黒背景と白背景で後台に撮り、
// authoring.preview の analysis と同じ純関数（AnalyzePreviewBackdrops）で数える。切っているときは何もしない。
class VfxLiveAnalysis {
public:
    VfxLiveAnalysis();
    ~VfxLiveAnalysis();
    VfxLiveAnalysis(const VfxLiveAnalysis&) = delete;
    VfxLiveAnalysis& operator=(const VfxLiveAnalysis&) = delete;

    void SetEnabled(bool enabled);
    bool IsEnabled() const noexcept { return enabled_; }
    // 撮影の途中なら捨てる（作業区を離れるとき、文書が替わったとき）。直近の結果は残す。
    void Cancel();
    // 直近の結果も捨てる。
    void ClearResult();
    // 毎フレーム呼ぶ。canvas は窓のプレビュー領域の大きさ（縦横比を合わせるのに使う）。
    void Update(const VfxPreviewSession& source, uint64_t frameIndex, float deltaSeconds, uint64_t documentRevision,
                const std::filesystem::path& libraryRoot, uint32_t canvasWidth, uint32_t canvasHeight);

    const std::optional<PreviewAnalysisMetrics>& Latest() const noexcept { return latest_; }
    // 直近の撮影が失敗した理由（成功すれば空）。
    const std::string& LastError() const noexcept { return error_; }

private:
    // Reference は何も描かない黒・白背景（背景の白黒が画面でどれだけ離れるかを測る。時々測り直す）。
    enum class Phase : uint8_t { Idle, ReferenceBlack, ReferenceWhite, Black, White };
    bool BeginCapture(const VfxPreviewSession& source, const std::filesystem::path& libraryRoot, bool white,
                      bool reference);

    bool enabled_ = false;
    Phase phase_ = Phase::Idle;
    // 次の撮影までに溜めた秒数。有効にした直後はすぐ撮る。
    float sinceLastSeconds_ = 1.0f;
    uint64_t startedRevision_ = 0;
    // 黒と白の二枚で揃える撮影の条件（途中で窓の操作が動いても二枚は同じにする）。
    float captureSeconds_ = 0.0f;
    uint32_t captureWidth_ = 0;
    uint32_t captureHeight_ = 0;
    std::optional<VfxPreviewCameraSpec> captureCamera_;
    // 測った背景の白黒の離れ具合（0 は未測定）と、測ったときの大きさ・測ってからの経過。
    float backdropContrast_ = 0.0f;
    uint32_t referenceWidth_ = 0;
    uint32_t referenceHeight_ = 0;
    float sinceReferenceSeconds_ = 0.0f;
    PreviewPixelImage black_;
    std::optional<PreviewAnalysisMetrics> latest_;
    std::string error_;
    std::unique_ptr<VfxBackgroundCapture> capture_;
};

} // namespace HIKARI::EDITOR

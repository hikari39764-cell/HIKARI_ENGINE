#include "Editor/Workspaces/Vfx/HIKARI_VfxLiveAnalysis.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <system_error>

#include "Core/Text/HIKARI_UtfPath.h"
#include "Editor/Authoring/HIKARI_VfxBackgroundCapture.h"

namespace HIKARI::EDITOR {
namespace {
// 撮り直しの間隔（秒）。窓の動きに数字が遅れて追いつく程度の低頻度。
constexpr float kIntervalSeconds = 0.25f;
// 背景の白黒の離れ具合（何も描かない画面で測る）を測り直す間隔（秒）。画質の設定を変えたときに追いつく程度。
constexpr float kReferenceIntervalSeconds = 10.0f;
// 分析用の副本は小さく撮る（割合は解像度に依らない）。長辺の上限。
constexpr uint32_t kLongSidePixels = 384u;
constexpr uint32_t kShortSideMinimum = 64u;
constexpr float kRadiansToDegrees = 57.2957795f;
} // namespace

VfxLiveAnalysis::VfxLiveAnalysis() = default;
VfxLiveAnalysis::~VfxLiveAnalysis() = default;

void VfxLiveAnalysis::SetEnabled(bool enabled) {
    if (enabled_ == enabled)
        return;
    enabled_ = enabled;
    if (enabled_) {
        sinceLastSeconds_ = kIntervalSeconds;
        return;
    }
    Cancel();
    ClearResult();
}

void VfxLiveAnalysis::Cancel() {
    if (capture_)
        capture_->Cancel();
    phase_ = Phase::Idle;
    black_ = {};
}

void VfxLiveAnalysis::ClearResult() {
    latest_.reset();
    error_.clear();
}

bool VfxLiveAnalysis::BeginCapture(const VfxPreviewSession& source, const std::filesystem::path& libraryRoot,
                                   bool white, bool reference) {
    if (!capture_)
        capture_ = std::make_unique<VfxBackgroundCapture>();
    VfxBackgroundCaptureSetup setup{};
    setup.timeSeconds = captureSeconds_;
    setup.width = captureWidth_;
    setup.height = captureHeight_;
    const float level = white ? 1.0f : 0.0f;
    setup.backdrop = std::array<float, 3>{level, level, level};
    setup.grid = false;
    setup.cleanView = true;
    setup.camera = captureCamera_;
    // 物差しを測る撮影は、層を空にして何も描かない。
    if (reference)
        setup.layers = std::vector<std::string>{};
    const EditorOperationResult result =
        capture_->Start(source, setup, libraryRoot, {{"label", "VFX live analysis"}, {"time", captureSeconds_}});
    if (!result.ok) {
        error_ = result.message;
        return false;
    }
    return true;
}

void VfxLiveAnalysis::Update(const VfxPreviewSession& source, uint64_t frameIndex, float deltaSeconds,
                             uint64_t documentRevision, const std::filesystem::path& libraryRoot, uint32_t canvasWidth,
                             uint32_t canvasHeight) {
    if (!enabled_)
        return;
    if (phase_ == Phase::Idle) {
        const float elapsed = std::isfinite(deltaSeconds) ? (std::max)(deltaSeconds, 0.0f) : 0.0f;
        sinceLastSeconds_ += elapsed;
        sinceReferenceSeconds_ += elapsed;
        if (sinceLastSeconds_ < kIntervalSeconds || canvasWidth == 0u || canvasHeight == 0u)
            return;
        sinceLastSeconds_ = 0.0f;
        // 黒と白で揃える条件は、黒を撮り始める時点のもの。
        startedRevision_ = documentRevision;
        captureSeconds_ = std::clamp(source.GetRequestedPreviewSeconds(), 0.0f, source.GetPreviewTimelineDuration());
        const float scale = (std::min)(1.0f, static_cast<float>(kLongSidePixels) /
                                                 static_cast<float>((std::max)(canvasWidth, canvasHeight)));
        captureWidth_ = (std::max)(kShortSideMinimum, static_cast<uint32_t>(std::lround(canvasWidth * scale)));
        captureHeight_ = (std::max)(kShortSideMinimum, static_cast<uint32_t>(std::lround(canvasHeight * scale)));
        const Camera3D& camera = source.GetPreviewCamera();
        VfxPreviewCameraSpec spec{};
        spec.position = camera.GetPosition();
        spec.target = camera.GetTarget();
        spec.fovDegrees = camera.GetFovYRad() * kRadiansToDegrees;
        spec.label = "live";
        captureCamera_ = spec;
        const bool measure = backdropContrast_ <= 0.0f || referenceWidth_ != captureWidth_ ||
                             referenceHeight_ != captureHeight_ || sinceReferenceSeconds_ >= kReferenceIntervalSeconds;
        if (BeginCapture(source, libraryRoot, false, measure))
            phase_ = measure ? Phase::ReferenceBlack : Phase::Black;
        return;
    }
    // 撮っている間に文書が替わったら、その数字は捨てて次の周期でやり直す。
    if (documentRevision != startedRevision_) {
        Cancel();
        return;
    }
    capture_->Tick(frameIndex);
    EditorOperationResult result = capture_->Poll();
    if (capture_->IsPending())
        return;
    const Phase finished = phase_;
    phase_ = Phase::Idle;
    if (!result.ok) {
        error_ = result.message;
        black_ = {};
        return;
    }
    const nlohmann::json images = result.data.value("images", nlohmann::json::array());
    const std::filesystem::path path =
        TEXT::PathFromUtf8(!images.empty() && images[0].contains("path") && images[0]["path"].is_string()
                               ? images[0]["path"].get<std::string>()
                               : std::string{});
    PreviewPixelImage image;
    std::string error;
    const bool read = !path.empty() && ReadPreviewPixelImage(path, image, error);
    std::error_code ignored;
    if (!path.empty())
        std::filesystem::remove(path, ignored);
    if (!read) {
        error_ = error.empty() ? "The analysis capture returned no image." : error;
        black_ = {};
        return;
    }
    const auto view = [](const PreviewPixelImage& pixels) {
        PreviewAnalysisImage out;
        out.width = pixels.width;
        out.height = pixels.height;
        out.pixels = pixels.bgra.data();
        out.rowPitchBytes = static_cast<size_t>(pixels.width) * 4u;
        out.order = PreviewAnalysisPixelOrder::Bgra;
        return out;
    };
    switch (finished) {
    case Phase::ReferenceBlack:
    case Phase::Black:
        // 黒背景の画像は、白背景が撮れるまで持っておく。
        black_ = std::move(image);
        phase_ = BeginCapture(source, libraryRoot, true, finished == Phase::ReferenceBlack)
                     ? (finished == Phase::ReferenceBlack ? Phase::ReferenceWhite : Phase::White)
                     : Phase::Idle;
        if (phase_ == Phase::Idle)
            black_ = {};
        return;
    case Phase::ReferenceWhite: {
        float contrast = 0.0f;
        const bool measured = MeasureBackdropContrast(view(black_), view(image), contrast, error);
        black_ = {};
        if (!measured) {
            backdropContrast_ = 0.0f;
            error_ = error;
            return;
        }
        backdropContrast_ = contrast;
        referenceWidth_ = captureWidth_;
        referenceHeight_ = captureHeight_;
        sinceReferenceSeconds_ = 0.0f;
        // 物差しが測れたので、続けて本番の黒背景を撮る。
        phase_ = BeginCapture(source, libraryRoot, false, false) ? Phase::Black : Phase::Idle;
        return;
    }
    case Phase::White: {
        PreviewAnalysisOptions options{};
        options.backdropContrast = backdropContrast_;
        PreviewAnalysisResult analysis;
        if (!AnalyzePreviewBackdrops(view(black_), view(image), options, analysis, error)) {
            error_ = error;
            black_ = {};
            return;
        }
        latest_ = analysis.metrics;
        error_.clear();
        black_ = {};
        return;
    }
    case Phase::Idle: return;
    }
}

} // namespace HIKARI::EDITOR

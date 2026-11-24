#include "HIKARI_EditorAuthoringSessionHost.h"
#include "HIKARI_EditorAuthoringPreview.h"
#include "Render3D/Core/HIKARI_MeshRenderer.h"
#include "HIKARI_EditorWorkspaceSessionProviders.h"
#include "Editor/Workspaces/HIKARI_EditorWorkspaceHost.h"
#include "Editor/Workspaces/Vfx/HIKARI_VfxWorkspaceController.h"
#include "Editor/Workspaces/Vfx/HIKARI_VfxOperations.h"
#include "Render3D/Views/HIKARI_EditorInteractiveViewRenderer.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"
#include "Assets/HIKARI_AssetDatabase.h"
#include "Core/HIKARI_AssetGuid.h"
#include "Core/Math/HIKARI_MathValidation.h"
#include "Editor/Preview/HIKARI_ContactSheet.h"
#include "Editor/Preview/HIKARI_PreviewAnalysis.h"
#include "Editor/Preview/HIKARI_PreviewImageFile.h"
#include "Editor/Workspaces/Vfx/HIKARI_VfxPreviewCamera.h"
#include "HIKARI_VfxBackgroundCapture.h"
#include "Core/Text/HIKARI_UtfPath.h"
#include "Editor/Commands/HIKARI_EditorOperationContext.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace HIKARI::EDITOR {
namespace {
// background は灰度（数）か [r, g, b]。どれも表示値の 0–1。
bool ReadPreviewBackdrop(const nlohmann::json& value, std::array<float, 3>& rgb) {
    const auto read = [](const nlohmann::json& channel, float& out) {
        if (!channel.is_number())
            return false;
        out = channel.get<float>();
        return MATH::IsFinite(out) && out >= 0.0f && out <= 1.0f;
    };
    if (value.is_array())
        return value.size() == rgb.size() && read(value[0], rgb[0]) && read(value[1], rgb[1]) && read(value[2], rgb[2]);
    if (!read(value, rgb[0]))
        return false;
    rgb[1] = rgb[2] = rgb[0];
    return true;
}

constexpr size_t kMaximumPreviewViews = 4;
// 接触表の一辺の上限（HIKARI_ContactSheet.cpp と同じ）と、コマの間の余白。撮り終えてから大きすぎると分かるのを避ける。
constexpr uint64_t kMaximumSheetSide = 8192;
constexpr uint64_t kSheetGap = 4;

// 撮影の一手順の種類。分析なしは彩色だけ。分析ありは、先に何も描かない（層を空にした）黒背景と白背景を撮って
// 背景の白黒が画面でどれだけ離れるかを測り、その後コマごとに彩色、黒背景、白背景の順に三回撮る。
enum class CaptureVariant : uint8_t { Color, Black, White, ReferenceBlack, ReferenceWhite };

const char* CaptureVariantName(CaptureVariant variant) {
    switch (variant) {
    case CaptureVariant::Color: return "color";
    case CaptureVariant::Black: return "black";
    case CaptureVariant::White: return "white";
    case CaptureVariant::ReferenceBlack: return "reference_black";
    case CaptureVariant::ReferenceWhite: return "reference_white";
    }
    return "color";
}

PreviewAnalysisImage AnalysisView(const PreviewPixelImage& image) {
    PreviewAnalysisImage out;
    out.width = image.width;
    out.height = image.height;
    out.pixels = image.bgra.data();
    out.rowPitchBytes = static_cast<size_t>(image.width) * 4u;
    out.order = PreviewAnalysisPixelOrder::Bgra;
    return out;
}

// 一コマ（機位 × 時刻）。
struct CaptureFrame {
    size_t view = 0;
    size_t timeIndex = 0;
};
struct CaptureStep {
    size_t frame = 0;
    CaptureVariant variant = CaptureVariant::Color;
};
struct FrameOutput {
    nlohmann::json image = nlohmann::json::object();
    std::string blackPath;
    std::string whitePath;
};
struct AnalysisChannels {
    bool alpha = false;
    bool luminance = false;
    size_t Count() const { return (alpha ? 1u : 0u) + (luminance ? 1u : 0u); }
};

// camera（機位一つ）か views（機位の配列。見出し付きの接触表になる）を読む。どちらも無ければ three_quarter 一つ。
EditorOperationResult ReadPreviewViews(const nlohmann::json& parameters, std::vector<VfxPreviewCameraSpec>& views,
                                       bool& labelled) {
    views.clear();
    labelled = false;
    const bool hasCamera = parameters.contains("camera");
    const bool hasViews = parameters.contains("views");
    if (hasCamera && hasViews)
        return OperationFailure("INVALID_VIEWS", "Pass camera for one view or views for several, not both.");
    if (!hasCamera && !hasViews) {
        VfxPreviewCameraSpec spec{};
        spec.preset = VfxPreviewCameraPreset::ThreeQuarter;
        spec.label = VfxPreviewCameraPresetName(*spec.preset);
        views.push_back(std::move(spec));
        return OperationOk(std::string{});
    }
    std::string error;
    if (hasCamera) {
        VfxPreviewCameraSpec spec{};
        if (!ReadVfxPreviewCameraSpec(parameters["camera"], spec, error))
            return OperationFailure("INVALID_CAMERA", std::move(error));
        if (spec.label.empty())
            spec.label = "camera";
        views.push_back(std::move(spec));
        return OperationOk(std::string{});
    }
    const nlohmann::json& list = parameters["views"];
    if (!list.is_array() || list.empty() || list.size() > kMaximumPreviewViews)
        return OperationFailure("INVALID_VIEWS",
                                "views must list 1 to " + std::to_string(kMaximumPreviewViews) +
                                    " cameras (preset names or {position, target, fovDegrees?, label?}).");
    for (size_t index = 0; index < list.size(); ++index) {
        VfxPreviewCameraSpec spec{};
        if (!ReadVfxPreviewCameraSpec(list[index], spec, error))
            return OperationFailure("INVALID_VIEWS", "views[" + std::to_string(index) + "]: " + error);
        if (spec.label.empty())
            spec.label = "view" + std::to_string(index + 1);
        views.push_back(std::move(spec));
    }
    labelled = true;
    return OperationOk(std::string{});
}

// analysis（真偽）と channels（"alpha" / "luminance" の配列）を読む。channels は分析ありのときだけ。
EditorOperationResult ReadPreviewAnalysis(const nlohmann::json& parameters, bool& analysis,
                                          AnalysisChannels& channels) {
    analysis = false;
    channels = {};
    if (const auto found = parameters.find("analysis"); found != parameters.end()) {
        if (!found->is_boolean())
            return OperationFailure("INVALID_ANALYSIS", "analysis must be true or false.");
        analysis = found->get<bool>();
    }
    const auto list = parameters.find("channels");
    if (list == parameters.end())
        return OperationOk(std::string{});
    if (!analysis)
        return OperationFailure("INVALID_CHANNELS", "channels needs analysis: true.");
    if (!list->is_array())
        return OperationFailure("INVALID_CHANNELS", "channels must be an array of \"alpha\" and/or \"luminance\".");
    for (const nlohmann::json& item : *list) {
        const std::string name = item.is_string() ? item.get<std::string>() : std::string{};
        if (name == "alpha")
            channels.alpha = true;
        else if (name == "luminance")
            channels.luminance = true;
        else
            return OperationFailure("INVALID_CHANNELS", "channels may only contain \"alpha\" and \"luminance\".");
    }
    return OperationOk(std::string{});
}

// layers（層 id の配列）を読む。文書に無い id があれば、ある id の一覧を添えて失敗。
EditorOperationResult ReadPreviewLayers(const nlohmann::json& parameters, const VfxPreviewSession& preview,
                                        std::optional<std::vector<std::string>>& layers) {
    layers.reset();
    const auto list = parameters.find("layers");
    if (list == parameters.end())
        return OperationOk(std::string{});
    if (!list->is_array() || list->empty())
        return OperationFailure("INVALID_LAYERS", "layers must be a non-empty array of layer ids.");
    std::vector<std::string> ids;
    std::string unknown;
    for (const nlohmann::json& item : *list) {
        if (!item.is_string() || item.get<std::string>().empty())
            return OperationFailure("INVALID_LAYERS", "layers must be a non-empty array of layer ids.");
        const std::string id = item.get<std::string>();
        if (!preview.HasLayer(id))
            unknown += (unknown.empty() ? "" : ", ") + id;
        ids.push_back(id);
    }
    if (!unknown.empty()) {
        std::string available;
        for (const std::string& id : preview.LayerIds())
            available += (available.empty() ? "" : ", ") + id;
        return OperationFailure("INVALID_LAYERS", "Unknown layer id(s): " + unknown + ". Layers in this document: " +
                                                      (available.empty() ? "(none)" : available) + ".");
    }
    layers = std::move(ids);
    return OperationOk(std::string{});
}

// 接触表の大きさが上限に収まるか。収まらなければ、撮影を始める前に分かるよう理由を返す（空なら収まる）。
std::string CheckContactSheetFits(size_t columns, size_t rows, const ContactSheetLayout& layout, uint32_t imageWidth,
                                  uint32_t imageHeight) {
    const double cellHeight = static_cast<double>(layout.cellWidth) *
                              (static_cast<double>(imageHeight) * layout.crop[3]) /
                              (static_cast<double>(imageWidth) * layout.crop[2]);
    const uint64_t width = columns * (layout.cellWidth + kSheetGap) + kSheetGap;
    const uint64_t height = rows * (static_cast<uint64_t>(std::llround(cellHeight)) + kSheetGap) + kSheetGap;
    if (width <= kMaximumSheetSide && height <= kMaximumSheetSide)
        return {};
    return "The contact sheet would be " + std::to_string(width) + "x" + std::to_string(height) +
           " pixels (one row per view, one column per time and analysis channel), over the " +
           std::to_string(kMaximumSheetSide) +
           " pixel limit; use a smaller cellWidth, fewer times or views, or a crop.";
}

std::string TimeLabel(float seconds) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.2fs", seconds);
    return text;
}

// colour の隣に置く灰度画像の名前（<元の名前>_<suffix>.png）。
std::filesystem::path SiblingImagePath(const std::filesystem::path& colour, const wchar_t* suffix) {
    std::filesystem::path path = colour;
    path.replace_filename(colour.stem().wstring() + L"_" + suffix + L".png");
    return path;
}

class VfxAuthoringSession final : public EditorAuthoringSession {
public:
    VfxAuthoringSession(EditorWorkspaceHost& workspaceHost, std::function<DocumentSceneBase*()> scene)
        : workspaceHost_(workspaceHost), scene_(std::move(scene)) {
        controller_.Preview().SetPreviewNamespaceRetireCallback(
            [](uint64_t id) { MESHRENDERER::ReleaseParticleNamespace(id); });
        controller_.SetAssetRefreshCallback([this](const AssetGuid&, std::string& message) {
            auto* scene = scene_();
            if (scene && scene->ReloadAssets())
                return true;
            message = "Source saved; runtime asset refresh failed.";
            return false;
        });
        RegisterVfxOperations(operations_, controller_, [this]() -> AssetDatabase* {
            auto* scene = scene_();
            return scene ? &scene->GetAssetDatabase() : nullptr;
        });
    }
    ~VfxAuthoringSession() override {
        capture_.Cancel();
        controller_.Deactivate(capture_.ViewId());
    }
    bool HasInteractiveEdit() const override { return controller_.HasInteractiveEdit(); }
    EditorOperationRegistry& Operations() override { return operations_; }
    std::any ControllerAddress() override { return &controller_; }
    nlohmann::json Checkpoint() const override { return controller_.GetDocument().MakeRecovery(); }
    EditorOperationResult Restore(const nlohmann::json& snapshot) override {
        auto* scene = scene_();
        if (!scene)
            return {false, "NO_PROJECT", "No project is open."};
        std::string message;
        const bool ok = controller_.RestoreRecoveryDocument(scene->GetAssetDatabase(), snapshot, message);
        return {ok, ok ? "OK" : "RECOVERY_FAILED", message};
    }
    void CancelPreview() override {
        capture_.Cancel();
        ResetJob();
    }
    bool SupportsPreviewOption(std::string_view) const override { return true; }
    void DetachVisible() override { controller_.Deactivate(workspaceHost_.GetVfxPreviewView().renderViewId); }
    EditorOperationResult Open(const nlohmann::json& parameters) override {
        auto* scene = scene_();
        if (!scene)
            return {false, "NO_PROJECT", "No project is open."};
        const AssetGuid guid{parameters.value("assetGuid", std::string{})};
        std::string message;
        if (guid.IsValid()) {
            if (!controller_.OpenAsset(scene->GetAssetDatabase(), guid, message))
                return {false, "OPEN_FAILED", message};
        } else
            controller_.NewAsset(parameters.value("name", std::string("New VFX")));
        return {true, "OK", "Background VFX document is ready."};
    }
    nlohmann::json Describe() const override {
        nlohmann::json state = controller_.DescribeDocumentState();
        state["recoverySupported"] = true;
        state["preview"] = true;
        state["capturePending"] = capture_.IsPending();
        return state;
    }
    EditorOperationResult Reveal() override {
        EditorWorkspaceOpenRequest request{};
        request.workspaceId = EditorWorkspaceId::Vfx;
        workspaceHost_.RequestOpen(request);
        return {true, "OK", "VFX workspace requested."};
    }
    EditorOperationResult Preview(const nlohmann::json& parameters) override {
        if (parameters.value("frameCount", 1) != 1)
            return {false, "USE_TIMED_PREVIEWS",
                    "Pass times with up to " + std::to_string(kMaximumAuthoringPreviewTimes) +
                        " second values to capture a timeline."};
        if (parameters.contains("path") && !parameters.value("path", std::string{}).empty())
            return {
                false, "UNSUPPORTED_PREVIEW_PATH",
                "Background previews are saved in the project Library/EditorAI/Captures; the result returns the actual path."};
        if (capture_.IsPending())
            return {false, "CAPTURE_BUSY", "A capture is already pending for this document."};
        auto* scene = scene_();
        if (!scene)
            return {false, "NO_PROJECT", "No project is open."};
        const uint32_t width = static_cast<uint32_t>(std::clamp(parameters.value("width", 768), 128, 1536));
        const uint32_t height = static_cast<uint32_t>(std::clamp(parameters.value("height", 768), 128, 1536));
        // 前回の設定・画像は引き継がない。いずれもこの一回の後台撮影にだけ効く。
        ResetJob();
        if (auto read = ReadPreviewContactSheet(parameters, contactSheet_, !parameters.contains("views")); !read.ok)
            return read;
        if (const auto background = parameters.find("background"); background != parameters.end()) {
            std::array<float, 3> rgb{};
            if (!ReadPreviewBackdrop(*background, rgb))
                return {false, "INVALID_BACKGROUND", "background must be a grey 0-1 or [r, g, b] with each 0-1."};
            backdrop_ = rgb;
        }
        if (const auto grid = parameters.find("grid"); grid != parameters.end()) {
            if (!grid->is_boolean())
                return {false, "INVALID_GRID", "grid must be true or false."};
            grid_ = grid->get<bool>();
        }
        // times は時間軸上の複数時刻を順に撮影し、全画像をまとめて返す。
        if (auto read = ReadPreviewTimes(parameters, controller_.Preview().GetRequestedPreviewSeconds(), times_);
            !read.ok)
            return read;
        if (auto read = ReadPreviewViews(parameters, views_, labelViews_); !read.ok)
            return read;
        if (auto read = ReadPreviewAnalysis(parameters, analysis_, channels_); !read.ok)
            return read;
        if (auto read = ReadPreviewLayers(parameters, controller_.Preview(), layers_); !read.ok)
            return read;
        const float duration = controller_.Preview().GetPreviewTimelineDuration();
        for (const float time : times_)
            if (time > duration)
                return {false, "PREVIEW_FAILED",
                        "Capture time " + TimeLabel(time) + " is outside the document timeline (0 to " +
                            TimeLabel(duration) + ")."};
        // 接触表の並び。行は機位、列は時刻（分析で灰度画像を頼むと、各時刻の列に彩色の次から並ぶ）。
        // 機位が一つで灰度画像も無ければ、これまで通り columns の指定（無ければ枚数から）に従う。
        const size_t cellsPerFrame = 1u + (analysis_ ? channels_.Count() : 0u);
        if (contactSheet_) {
            if (labelViews_ || cellsPerFrame > 1u)
                contactSheet_->columns = static_cast<uint32_t>(times_.size() * cellsPerFrame);
            const size_t cells = times_.size() * views_.size() * cellsPerFrame;
            size_t columns = contactSheet_->columns != 0u
                                 ? contactSheet_->columns
                                 : static_cast<size_t>(std::ceil(std::sqrt(static_cast<double>(cells))));
            columns = std::clamp<size_t>(columns, size_t{1}, cells);
            const std::string problem =
                CheckContactSheetFits(columns, (cells + columns - 1u) / columns, *contactSheet_, width, height);
            if (!problem.empty())
                return {false, "CONTACT_SHEET_TOO_LARGE", problem};
        }
        for (size_t view = 0; view < views_.size(); ++view)
            for (size_t timeIndex = 0; timeIndex < times_.size(); ++timeIndex)
                frames_.push_back({view, timeIndex});
        if (analysis_) {
            steps_.push_back({0, CaptureVariant::ReferenceBlack});
            steps_.push_back({0, CaptureVariant::ReferenceWhite});
        }
        for (size_t frame = 0; frame < frames_.size(); ++frame) {
            steps_.push_back({frame, CaptureVariant::Color});
            if (analysis_) {
                steps_.push_back({frame, CaptureVariant::Black});
                steps_.push_back({frame, CaptureVariant::White});
            }
        }
        outputs_.resize(frames_.size());
        width_ = width;
        height_ = height;
        capturedRevision_ = controller_.GetDocument().GetRevision();
        return StartNextStep(*scene);
    }
    // 次の一枚を撮り始める。分析ありのコマは彩色・黒背景・白背景の順に、同じ時刻・機位・乱数の種で三枚。
    EditorOperationResult StartNextStep(DocumentSceneBase& scene) {
        if (controller_.GetDocument().GetRevision() != capturedRevision_) {
            ResetJob();
            return {false, "CAPTURE_FAILED", "Document changed during capture; request a fresh preview."};
        }
        const CaptureStep step = steps_[stepIndex_++];
        currentStep_ = step;
        const CaptureFrame& frame = frames_[step.frame];
        const VfxPreviewCameraSpec& view = views_[frame.view];
        const float time = times_[frame.timeIndex];
        VfxBackgroundCaptureSetup setup{};
        setup.timeSeconds = time;
        setup.width = width_;
        setup.height = height_;
        setup.camera = view;
        setup.layers = layers_;
        setup.backdrop = backdrop_;
        setup.grid = grid_;
        // 分析ありでは、覆う面積に網格と座標軸が混ざらないよう三枚とも消す。
        if (analysis_) {
            setup.grid = false;
            setup.cleanView = true;
        }
        if (step.variant == CaptureVariant::Black || step.variant == CaptureVariant::ReferenceBlack)
            setup.backdrop = std::array<float, 3>{0.0f, 0.0f, 0.0f};
        else if (step.variant == CaptureVariant::White || step.variant == CaptureVariant::ReferenceWhite)
            setup.backdrop = std::array<float, 3>{1.0f, 1.0f, 1.0f};
        if (step.variant == CaptureVariant::ReferenceBlack || step.variant == CaptureVariant::ReferenceWhite)
            setup.layers = std::vector<std::string>{};
        const char* variantName = CaptureVariantName(step.variant);
        auto result = capture_.Start(controller_.Preview(), setup, scene.GetAssetDatabase().GetLibraryRoot(),
                                     {{"label", "VFX · " + view.label + " · " + TimeLabel(time)},
                                      {"time", time},
                                      {"view", view.label},
                                      {"variant", variantName},
                                      {"documentRevision", controller_.GetDocument().GetRevision()}});
        if (!result.ok)
            ResetJob();
        else
            AttachProgress(result);
        return result;
    }
    void AttachProgress(EditorOperationResult& result) const {
        if (!result.data.is_object())
            result.data = nlohmann::json::object();
        result.data["progress"] = {{"step", stepIndex_}, {"steps", steps_.size()}};
    }
    void Tick(uint64_t frameIndex, float) override {
        if (!capture_.IsPending())
            return;
        if (controller_.GetDocument().GetRevision() != capturedRevision_) {
            capture_.Fail("Document changed during capture; request a fresh preview.");
            return;
        }
        capture_.Tick(frameIndex);
    }
    EditorOperationResult PreviewStatus(const nlohmann::json&) override {
        auto result = capture_.Poll();
        if (capture_.IsPending()) {
            AttachProgress(result);
            return result;
        }
        if (!result.ok) {
            ResetJob();
            return result;
        }
        if (!StoreStepResult(result)) {
            ResetJob();
            return {false, "CAPTURE_FAILED", "The preview capture returned no image."};
        }
        if (stepIndex_ < steps_.size()) {
            auto* scene = scene_();
            if (!scene) {
                ResetJob();
                return {false, "NO_PROJECT", "No project is open."};
            }
            return StartNextStep(*scene);
        }
        return FinishJob();
    }

private:
    // 撮れた一枚を、そのコマの出力に入れる。分析ありのコマは白背景まで揃ったところで数値にする。
    bool StoreStepResult(const EditorOperationResult& result) {
        const nlohmann::json& images = result.data.contains("images") ? result.data["images"] : nlohmann::json{};
        if (!images.is_array() || images.empty() || !images[0].contains("path") || !images[0]["path"].is_string())
            return false;
        const std::string path = images[0]["path"].get<std::string>();
        if (currentStep_.variant == CaptureVariant::ReferenceBlack) {
            referenceBlackPath_ = path;
            return true;
        }
        if (currentStep_.variant == CaptureVariant::ReferenceWhite) {
            referenceWhitePath_ = path;
            CalibrateBackdrop();
            return true;
        }
        FrameOutput& output = outputs_[currentStep_.frame];
        const CaptureFrame& frame = frames_[currentStep_.frame];
        switch (currentStep_.variant) {
        case CaptureVariant::Color: {
            nlohmann::json image = images[0];
            image["time"] = times_[frame.timeIndex];
            image["view"] = views_[frame.view].label;
            image["viewIndex"] = frame.view;
            // 実際に使われた機位（撮影が返したカメラ）。
            if (const auto camera = result.data.find("camera"); camera != result.data.end() && camera->is_object()) {
                image["camera"] = {{"position", camera->value("position", nlohmann::json::array())},
                                   {"target", camera->value("target", nlohmann::json::array())},
                                   {"fovDegrees", camera->value("verticalFovRadians", 0.0f) * 57.2957795f}};
            }
            output.image = std::move(image);
            colourData_ = result.data;
            break;
        }
        case CaptureVariant::Black: output.blackPath = path; break;
        case CaptureVariant::White:
            output.whitePath = path;
            AnalyzeFrame(output);
            break;
        case CaptureVariant::ReferenceBlack:
        case CaptureVariant::ReferenceWhite: break;
        }
        return true;
    }

    // 何も描かない黒背景・白背景の二枚から、背景の白黒の離れ具合（分析の物差し）を測る。二枚は測ったら消す。
    void CalibrateBackdrop() {
        PreviewPixelImage black;
        PreviewPixelImage white;
        std::string error;
        float contrast = 0.0f;
        const bool ok = ReadPreviewPixelImage(TEXT::PathFromUtf8(referenceBlackPath_), black, error) &&
                        ReadPreviewPixelImage(TEXT::PathFromUtf8(referenceWhitePath_), white, error) &&
                        MeasureBackdropContrast(AnalysisView(black), AnalysisView(white), contrast, error);
        std::error_code ignored;
        std::filesystem::remove(TEXT::PathFromUtf8(referenceBlackPath_), ignored);
        std::filesystem::remove(TEXT::PathFromUtf8(referenceWhitePath_), ignored);
        referenceBlackPath_.clear();
        referenceWhitePath_.clear();
        if (ok)
            backdropContrast_ = contrast;
        else
            calibrationError_ = error;
    }

    // 黒背景と白背景の画像から metrics を作る。灰度画像を頼まれていれば彩色画像の隣に書く。
    // 二枚は数え終えたら消す（Library/EditorAI/Captures に中間画像を溜めない）。
    void AnalyzeFrame(FrameOutput& output) const {
        PreviewPixelImage black;
        PreviewPixelImage white;
        std::string error;
        PreviewAnalysisResult analysis;
        PreviewAnalysisOptions options{};
        options.produceAlphaImage = channels_.alpha;
        options.produceLuminanceImage = channels_.luminance;
        options.backdropContrast = backdropContrast_;
        // 背景の物差しが測れていなければ数えない（二枚は消す）。
        if (!calibrationError_.empty())
            error = "Backdrop calibration failed: " + calibrationError_;
        const bool ok = calibrationError_.empty() &&
                        ReadPreviewPixelImage(TEXT::PathFromUtf8(output.blackPath), black, error) &&
                        ReadPreviewPixelImage(TEXT::PathFromUtf8(output.whitePath), white, error) &&
                        AnalyzePreviewBackdrops(AnalysisView(black), AnalysisView(white), options, analysis, error);
        std::error_code ignored;
        std::filesystem::remove(TEXT::PathFromUtf8(output.blackPath), ignored);
        std::filesystem::remove(TEXT::PathFromUtf8(output.whitePath), ignored);
        if (!ok) {
            output.image["metrics"] = {{"error", error}};
            return;
        }
        output.image["metrics"] = PreviewAnalysisMetricsToJson(analysis.metrics);
        const std::filesystem::path colour = TEXT::PathFromUtf8(output.image.value("path", std::string{}));
        nlohmann::json channels = nlohmann::json::object();
        const auto write = [&](const char* name, const wchar_t* suffix, const std::vector<uint8_t>& gray) {
            const std::filesystem::path path = SiblingImagePath(colour, suffix);
            if (WritePreviewGrayImage(path, black.width, black.height, gray, error))
                channels[name] = TEXT::PathToUtf8(path);
            else
                channels[std::string(name) + "Error"] = error;
        };
        if (channels_.alpha)
            write("alpha", L"alpha", analysis.alphaImage);
        if (channels_.luminance)
            write("luminance", L"luminance", analysis.luminanceImage);
        if (!channels.empty())
            output.image["channels"] = std::move(channels);
    }

    // 全部撮れた。画像（彩色のみ。灰度画像は各画像の channels から読める）と接触表を、最後の彩色の結果に載せて返す。
    EditorOperationResult FinishJob() {
        EditorOperationResult result{true, "OK", "Preview ready", colourData_};
        nlohmann::json images = nlohmann::json::array();
        std::vector<ContactSheetCell> cells;
        for (size_t index = 0; index < outputs_.size(); ++index) {
            const nlohmann::json& image = outputs_[index].image;
            images.push_back(image);
            if (!image.contains("path") || !image["path"].is_string())
                continue;
            const CaptureFrame& frame = frames_[index];
            // 見出しは「機位 · 時刻」（機位の配列を渡したとき）。機位一つなら時刻だけ。
            std::string label = TimeLabel(times_[frame.timeIndex]);
            if (labelViews_)
                label = views_[frame.view].label + " · " + label;
            cells.push_back({TEXT::PathFromUtf8(image["path"].get<std::string>()), label});
            const nlohmann::json channels = image.contains("channels") ? image["channels"] : nlohmann::json::object();
            for (const auto& [name, suffix] : {std::pair<const char*, const char*>{"alpha", " alpha"},
                                               std::pair<const char*, const char*>{"luminance", " luminance"}})
                if (channels.contains(name) && channels[name].is_string())
                    cells.push_back({TEXT::PathFromUtf8(channels[name].get<std::string>()), label + suffix});
        }
        if (contactSheet_)
            result.data["contactSheet"] = WriteLabelledContactSheet(cells, *contactSheet_);
        result.data["images"] = std::move(images);
        if (analysis_)
            result.data["analysis"] = {
                {"coverageThreshold", PreviewAnalysisOptions{}.coverageThreshold},
                {"brightThreshold", PreviewAnalysisOptions{}.brightThreshold},
                {"backdropContrast", backdropContrast_},
                {"note",
                 "Fractions are 0-1 of the image. Display-referred 8-bit estimates: opacity = 1 - (white-backdrop "
                 "luminance - black-backdrop luminance) / backdropContrast, where backdropContrast is that "
                 "difference measured on empty renders (the white backdrop does not reach 1.0 after tone mapping). "
                 "coverage counts pixels whose opacity exceeds coverageThreshold, so emissive glow counts as "
                 "covering; brightArea is the black-backdrop luminance above brightThreshold, an LDR approximation "
                 "of the bloom area, not an HDR value."}};
        ResetJob();
        return result;
    }

    // この一回の authoring.preview の状態を全部捨てる。
    void ResetJob() {
        times_.clear();
        views_.clear();
        labelViews_ = false;
        analysis_ = false;
        channels_ = {};
        layers_.reset();
        contactSheet_.reset();
        backdrop_.reset();
        grid_.reset();
        frames_.clear();
        steps_.clear();
        stepIndex_ = 0;
        outputs_.clear();
        colourData_ = nlohmann::json::object();
        referenceBlackPath_.clear();
        referenceWhitePath_.clear();
        backdropContrast_ = 1.0f;
        calibrationError_.clear();
    }

    EditorWorkspaceHost& workspaceHost_;
    std::function<DocumentSceneBase*()> scene_;
    VfxWorkspaceController controller_;
    uint64_t capturedRevision_ = 0;
    // 直近の authoring.preview が指定した、その撮影にだけ効く設定。
    std::vector<float> times_;
    std::vector<VfxPreviewCameraSpec> views_;
    bool labelViews_ = false;
    bool analysis_ = false;
    AnalysisChannels channels_;
    std::optional<std::vector<std::string>> layers_;
    std::optional<ContactSheetLayout> contactSheet_;
    std::optional<std::array<float, 3>> backdrop_;
    std::optional<bool> grid_;
    uint32_t width_ = 768;
    uint32_t height_ = 768;
    // 撮る順（機位ごとに時刻順）のコマと手順、いま撮っている手順、コマごとの出力。
    std::vector<CaptureFrame> frames_;
    std::vector<CaptureStep> steps_;
    size_t stepIndex_ = 0;
    CaptureStep currentStep_{};
    std::vector<FrameOutput> outputs_;
    // 何も描かない黒・白背景の画像（測ったら消す）と、それで測った背景の白黒の離れ具合。測れなければ理由。
    std::string referenceBlackPath_;
    std::string referenceWhitePath_;
    float backdropContrast_ = 1.0f;
    std::string calibrationError_;
    // 最後に撮れた彩色画像の結果（カメラなど撮影ごとの付帯情報の元）。
    nlohmann::json colourData_ = nlohmann::json::object();
    EditorOperationRegistry operations_;
    VfxBackgroundCapture capture_;
};
} // namespace

void RegisterVfxAuthoringSessions(EditorAuthoringSessionHost& host, EditorWorkspaceHost& workspaceHost,
                                  std::function<DocumentSceneBase*()> scene) {
    host.RegisterWorkspace({"vfx", "VFX", [&workspaceHost, scene = std::move(scene)] {
                                return std::make_unique<VfxAuthoringSession>(workspaceHost, scene);
                            }});
}
} // namespace HIKARI::EDITOR

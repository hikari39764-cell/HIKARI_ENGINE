#include "HIKARI_EditorAuthoringSessionHost.h"
#include "HIKARI_EditorAuthoringPreview.h"
#include "Render3D/Core/HIKARI_MeshRenderer.h"
#include "HIKARI_EditorWorkspaceSessionProviders.h"
#include "Editor/Workspaces/HIKARI_EditorWorkspaceHost.h"
#include "Editor/Workspaces/Vfx/HIKARI_VfxWorkspaceController.h"
#include "Editor/Workspaces/Vfx/HIKARI_VfxOperations.h"
#include "Render3D/Views/HIKARI_EditorInteractiveViewRenderer.h"
#include "Scene/Document/HIKARI_DocumentSceneBase.h"
#include "Assets/HIKARI_AssetDatabase.h"
#include "Core/HIKARI_AssetGuid.h"
#include "Core/Math/HIKARI_MathValidation.h"
#include "Core/Text/HIKARI_UtfPath.h"
#include "Editor/Preview/HIKARI_ContactSheet.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <optional>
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

// 撮れた各時刻の画像を、時刻を添えて一枚の接触表に並べる。images と times は同じ順で同じ数。
// 結果は WriteContactSheet の data、書けなければ {error}。
nlohmann::json WriteTimelineContactSheet(const nlohmann::json& images, const std::vector<float>& times,
                                         const ContactSheetLayout& layout) {
    std::vector<ContactSheetCell> cells;
    std::filesystem::path folder;
    for (size_t index = 0; index < images.size() && index < times.size(); ++index) {
        if (!images[index].contains("path") || !images[index]["path"].is_string())
            continue;
        char label[32];
        std::snprintf(label, sizeof(label), "%.2fs", times[index]);
        cells.push_back({TEXT::PathFromUtf8(images[index]["path"].get<std::string>()), label});
        if (folder.empty())
            folder = cells.back().image.parent_path();
    }
    const EditorOperationResult written =
        WriteContactSheet(cells, layout, folder / (GenerateAssetGuid().value + "_sheet.png"));
    if (!written.ok)
        return {{"error", written.code + ": " + written.message}};
    return written.data;
}

class VfxAuthoringSession final : public EditorAuthoringSession {
public:
    VfxAuthoringSession(EditorWorkspaceHost& workspaceHost, std::function<DocumentSceneBase*()> scene)
        : workspaceHost_(workspaceHost), scene_(std::move(scene)), previewId_(AllocateAuthoringPreviewViewId()),
          capture_({previewId_}) {
        view_.renderViewId = {previewId_};
        controller_.Preview().SetPreviewNamespaceRetireCallback(
            [](uint64_t id) { MESHRENDERER::ReleaseParticleNamespace(id); });
        controller_.SetAssetRefreshCallback([this](const AssetGuid&, std::string& message) {
            auto* scene = scene_();
            if (scene && scene->ReloadAssets())
                return true;
            message = "Source saved; runtime asset refresh failed.";
            return false;
        });
        view_.extent = {768, 768};
        RegisterVfxOperations(operations_, controller_, [this]() -> AssetDatabase* {
            auto* scene = scene_();
            return scene ? &scene->GetAssetDatabase() : nullptr;
        });
    }
    ~VfxAuthoringSession() override {
        capture_.Cancel();
        controller_.Deactivate(view_.renderViewId);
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
        capturePreview_.reset();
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
        const std::string timesMessage =
            "times must list 1 to " + std::to_string(kMaximumAuthoringPreviewTimes) + " non-negative seconds values.";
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
        view_.extent.width = std::clamp(parameters.value("width", 768), 128, 1536);
        view_.extent.height = std::clamp(parameters.value("height", 768), 128, 1536);
        // times は時間軸上の複数時刻を順に撮影し、全画像をまとめて返す。
        pendingTimes_.clear();
        capturedImages_ = nlohmann::json::array();
        capturedTimes_.clear();
        // 前回の背景・網格・接触表は引き継がない。いずれもこの一回の後台撮影にだけ効く。
        contactSheet_.reset();
        backdrop_.reset();
        grid_.reset();
        if (const auto sheet = parameters.find("contactSheet"); sheet != parameters.end()) {
            ContactSheetLayout layout{};
            std::string error;
            if (!parameters.contains("times"))
                return {false, "INVALID_CONTACT_SHEET", "contactSheet needs times."};
            if (!ReadContactSheetLayout(*sheet, layout, error))
                return {false, "INVALID_CONTACT_SHEET", std::move(error)};
            contactSheet_ = layout;
        }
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
        if (parameters.contains("times")) {
            const nlohmann::json& times = parameters["times"];
            if (!times.is_array() || times.empty() || times.size() > kMaximumAuthoringPreviewTimes)
                return {false, "INVALID_TIMES", timesMessage};
            for (const nlohmann::json& time : times) {
                if (!time.is_number() || !MATH::IsFinite(time.get<float>()) || time.get<float>() < 0.0f)
                    return {false, "INVALID_TIMES", timesMessage};
                pendingTimes_.push_back(time.get<float>());
            }
        } else {
            pendingTimes_.push_back(parameters.value("time", controller_.Preview().GetRequestedPreviewSeconds()));
        }
        return StartCapture(*scene);
    }
    EditorOperationResult StartCapture(DocumentSceneBase& scene) {
        time_ = pendingTimes_.front();
        pendingTimes_.erase(pendingTimes_.begin());
        std::string message;
        // 撮影は不変な文書スナップショットを独立 namespace で再生する。
        // 表示中の再生・GPU mailbox・カメラを奪わず、停止後も再撮影できる。
        capturePreview_ = std::make_unique<VfxPreviewSession>();
        capturePreview_->SetPreviewNamespaceRetireCallback(
            [](uint64_t id) { MESHRENDERER::ReleaseParticleNamespace(id); });
        if (!capturePreview_->CopyFrom(controller_.Preview(), message))
            return {false, "PREVIEW_FAILED", message};
        // 背景と網格の指定はこの後台の副本にだけ掛ける。人の見ている工作区の設定は動かさない。
        if (backdrop_)
            capturePreview_->SetBackdrop(*backdrop_);
        if (grid_)
            capturePreview_->SetGuideGrid(*grid_);
        if (!capturePreview_->PrepareBackgroundPreview(view_, time_, message))
            return {false, "PREVIEW_FAILED", message};
        capturedRevision_ = controller_.GetDocument().GetRevision();
        return capture_.Start(scene.GetAssetDatabase().GetLibraryRoot(),
                              {{"label", "VFX · " + std::to_string(time_) + " s"},
                               {"time", time_},
                               {"documentRevision", controller_.GetDocument().GetRevision()}});
    }
    void Tick(uint64_t frameIndex, float) override {
        if (!capture_.IsPending())
            return;
        if (controller_.GetDocument().GetRevision() != capturedRevision_) {
            capture_.Fail("Document changed during capture; request a fresh preview.");
            return;
        }
        capturePreview_->TickBackgroundPreview(view_, frameIndex);
        capture_.Tick(capturePreview_->IsBackgroundPreviewSettled(), capturePreview_->DescribeBackgroundPreview());
    }
    EditorOperationResult PreviewStatus(const nlohmann::json&) override {
        auto result = capture_.Poll();
        if (capture_.IsPending())
            return result;
        capturePreview_.reset();
        if (!result.ok) {
            pendingTimes_.clear();
            capturedImages_ = nlohmann::json::array();
            capturedTimes_.clear();
            return result;
        }
        // 撮れた画像ごとにその時刻を同じ順で持つ（接触表の標識に使う）。time_ は今撮れた一枚の時刻。
        for (const nlohmann::json& image : result.data.value("images", nlohmann::json::array())) {
            capturedImages_.push_back(image);
            capturedTimes_.push_back(time_);
        }
        if (!pendingTimes_.empty()) {
            auto* scene = scene_();
            if (!scene) {
                pendingTimes_.clear();
                capturedImages_ = nlohmann::json::array();
                capturedTimes_.clear();
                return {false, "NO_PROJECT", "No project is open."};
            }
            return StartCapture(*scene);
        }
        if (contactSheet_)
            result.data["contactSheet"] = WriteTimelineContactSheet(capturedImages_, capturedTimes_, *contactSheet_);
        result.data["images"] = std::move(capturedImages_);
        capturedImages_ = nlohmann::json::array();
        capturedTimes_.clear();
        return result;
    }

private:
    EditorWorkspaceHost& workspaceHost_;
    std::function<DocumentSceneBase*()> scene_;
    VfxWorkspaceController controller_;
    std::unique_ptr<VfxPreviewSession> capturePreview_;
    uint64_t capturedRevision_ = 0;
    std::vector<float> pendingTimes_;
    nlohmann::json capturedImages_ = nlohmann::json::array();
    // capturedImages_ と同じ順の撮影時刻（秒）。
    std::vector<float> capturedTimes_;
    // 直近の authoring.preview が指定した、その撮影にだけ効く設定。
    std::optional<ContactSheetLayout> contactSheet_;
    std::optional<std::array<float, 3>> backdrop_;
    std::optional<bool> grid_;
    EditorOperationRegistry operations_;
    EditorViewInstance view_;
    uint64_t previewId_;
    EditorAuthoringPreview capture_;
    float time_ = 0;
};
} // namespace

void RegisterVfxAuthoringSessions(EditorAuthoringSessionHost& host, EditorWorkspaceHost& workspaceHost,
                                  std::function<DocumentSceneBase*()> scene) {
    host.RegisterWorkspace({"vfx", "VFX", [&workspaceHost, scene = std::move(scene)] {
                                return std::make_unique<VfxAuthoringSession>(workspaceHost, scene);
                            }});
}
} // namespace HIKARI::EDITOR

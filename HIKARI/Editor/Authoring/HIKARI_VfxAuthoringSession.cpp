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
#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <vector>

namespace HIKARI::EDITOR {
namespace {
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
        constexpr size_t kMaximumTimelineCaptures = 6u;
        if (parameters.value("frameCount", 1) != 1)
            return {false, "USE_TIMED_PREVIEWS", "Pass times with up to 6 second values to capture a timeline."};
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
        if (parameters.contains("times")) {
            const nlohmann::json& times = parameters["times"];
            if (!times.is_array() || times.empty() || times.size() > kMaximumTimelineCaptures)
                return {false, "INVALID_TIMES", "times must list 1 to 6 non-negative seconds values."};
            for (const nlohmann::json& time : times) {
                if (!time.is_number() || !std::isfinite(time.get<float>()) || time.get<float>() < 0.0f)
                    return {false, "INVALID_TIMES", "times must list 1 to 6 non-negative seconds values."};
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
        if (!capturePreview_->CopyFrom(controller_.Preview(), message) ||
            !capturePreview_->PrepareBackgroundPreview(view_, time_, message))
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
            return result;
        }
        for (const nlohmann::json& image : result.data.value("images", nlohmann::json::array()))
            capturedImages_.push_back(image);
        if (!pendingTimes_.empty()) {
            auto* scene = scene_();
            if (!scene) {
                pendingTimes_.clear();
                capturedImages_ = nlohmann::json::array();
                return {false, "NO_PROJECT", "No project is open."};
            }
            return StartCapture(*scene);
        }
        result.data["images"] = std::move(capturedImages_);
        capturedImages_ = nlohmann::json::array();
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

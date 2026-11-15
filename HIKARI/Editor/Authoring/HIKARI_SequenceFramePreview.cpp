#include "Editor/Authoring/HIKARI_SequenceFramePreview.h"

#include <algorithm>
#include <cstdio>

#include "Assets/HIKARI_AssetDatabase.h"
#include "Editor/Authoring/HIKARI_SequencePreviewBindingResolver.h"
#include "Editor/Commands/HIKARI_EditorOperationContext.h"
#include "Editor/Workspaces/Cinematics/HIKARI_CinematicsWorkspaceController.h"
#include "Render3D/Views/HIKARI_EditorInteractiveViewRenderer.h"
#include "Scene/Document/HIKARI_DocumentSceneBase.h"
#include "Scene/HIKARI_CameraDirector.h"
#include "Scene/HIKARI_World.h"
#include "Scene/Sequencer/Drivers/HIKARI_CameraSequenceTrackDriver.h"
#include "Scene/Sequencer/Drivers/HIKARI_ObjectTrackDriver.h"
#include "Scene/Sequencer/Runtime/HIKARI_SequencePlaybackService.h"
#include "imgui.h"

namespace HIKARI::EDITOR {
namespace {
// この視点の描画を待って物体を書いたままにする上限（Tick の回数）。越えたら戻して失敗にする。
constexpr uint32_t kMaximumAppliedTicks = 240u;

// 物体轨だけを残した写し。結び先は必須にしない（結ばれていない轨は動かさないだけで、他の轨は評価する）。
CinematicSequence ObjectTracksOnly(const CinematicSequence& sequence) {
    CinematicSequence reduced;
    reduced.id = sequence.id;
    reduced.name = sequence.name;
    reduced.durationSeconds = sequence.durationSeconds;
    reduced.bindings = sequence.bindings;
    for (auto& binding : reduced.bindings)
        binding.required = false;
    reduced.objectTracks = sequence.objectTracks;
    return reduced;
}
} // namespace

SequenceFramePreview::SequenceFramePreview(const CinematicsWorkspaceController& controller,
                                           std::function<DocumentSceneBase*()> scene)
    : controller_(controller), currentScene_(std::move(scene)),
      capture_(RENDER3D::RenderViewId{AllocateAuthoringPreviewViewId()}) {}

SequenceFramePreview::~SequenceFramePreview() { Cancel(); }

EditorOperationResult SequenceFramePreview::Start(DocumentSceneBase& scene, const nlohmann::json& parameters) {
    if (state_ != State::Idle)
        return OperationFailure("CAPTURE_BUSY", "A preview is already pending.");
    const CinematicSequence* sequence = controller_.GetSequenceDocument().GetAssetSequence();
    if (sequence == nullptr)
        return OperationFailure("NO_SEQUENCE_ASSET", "Open a Sequence asset before requesting a preview.");
    std::vector<float> times;
    if (EditorOperationResult read = ReadPreviewTimes(parameters, 0.0f, times); !read.ok)
        return read;
    std::optional<ContactSheetLayout> contactSheet;
    if (EditorOperationResult read = ReadPreviewContactSheet(parameters, contactSheet); !read.ok)
        return read;
    for (const float time : times)
        if (!(time >= 0.0f) || time > sequence->durationSeconds) {
            EditorOperationResult failure =
                OperationFailure("INVALID_PREVIEW_TIME", "Preview times must lie within the sequence duration.");
            failure.data = {{"time", time}, {"durationSeconds", sequence->durationSeconds}};
            return failure;
        }
    sequence_ = *sequence;
    assetGuid_ = controller_.GetSequenceDocument().GetAssetGuid();
    documentRevision_ = std::hash<std::string>{}(controller_.DescribeAuthoring(scene).dump());
    sceneRevision_ = scene.GetSceneDocumentRevision();
    bindings_.Clear();
    RestoreSequencePreviewBindings(scene.GetSceneDocument(), assetGuid_, sequence_, bindings_);
    width_ = static_cast<uint32_t>(std::clamp(parameters.value("width", 960), 128, 1536));
    height_ = static_cast<uint32_t>(std::clamp(parameters.value("height", 540), 128, 1536));
    libraryRoot_ = scene.GetAssetDatabase().GetLibraryRoot();
    times_ = std::move(times);
    contactSheet_ = contactSheet;
    index_ = 0;
    frames_ = nlohmann::json::array();
    images_ = nlohmann::json::array();
    scene_ = &scene;
    worldIdentity_ = scene.GetWorld().GetRuntimeIdentity();
    // 物体轨を世界へ書けるのは編集中だけ。Play 中と、人が電影機ワークスペースで同じ世界へプレビューを流している間
    // （その駆動器が毎フレーム同じ物体を書く）は書かない。
    const auto* scenePlayback = scene.GetWorld().Services().Find<SEQUENCER::SequencePlaybackService>();
    objectTrackSkipReason_ =
        scene.IsRuntimePlayActive() ? "play"
        : scenePlayback != nullptr &&
                scenePlayback->FindActiveByChannel(SEQUENCER::kEditorSequencePreviewChannel).IsValid()
            ? "userSequencePreview"
            : "";
    const bool keyed = std::any_of(sequence_.objectTracks.begin(), sequence_.objectTracks.end(),
                                   [](const auto& track) { return track.enabled && !track.keys.empty(); });
    objectPlayback_.reset();
    if (keyed && objectTrackSkipReason_.empty()) {
        objectPlayback_ = std::make_unique<SEQUENCER::SequencePlaybackService>();
        (void)objectPlayback_->RegisterDriver(std::make_unique<SEQUENCER::ObjectTrackDriver>(scene.GetWorld()));
        objectSequence_ = ObjectTracksOnly(sequence_);
    }
    state_ = State::Capturing;
    EditorOperationResult begun = BeginTime(scene);
    if (!begun.ok)
        Cancel();
    return begun;
}

EditorOperationResult SequenceFramePreview::BeginTime(DocumentSceneBase& scene) {
    const float time = times_[index_];
    // 1) 物体轨：この時刻の姿勢を世界へ書く（镜头が動く物体に結ばれていても同じ時刻で追える）。
    if (objectPlayback_) {
        SEQUENCER::SequencePlaybackOptions options;
        options.holdAtEnd = true;
        objectHandle_ = objectPlayback_->PlayInline(objectSequence_, bindings_, options, time);
        if (!objectHandle_.IsValid()) {
            EditorOperationResult failure =
                OperationFailure("OBJECT_TRACK_REJECTED", "The object tracks of this sequence could not be evaluated.");
            failure.data = {{"time", time}};
            return failure;
        }
        SEQUENCER::SequenceEvaluationContext context;
        context.previousTimeSeconds = time;
        context.currentTimeSeconds = time;
        context.durationSeconds = objectSequence_.durationSeconds;
        context.reason = SEQUENCER::SequenceEvaluationReason::Seek;
        context.mode = SEQUENCER::SequenceEvaluationMode::Preview;
        (void)objectPlayback_->EvaluateExternal(objectHandle_, context);
        appliedTicks_ = 0;
    }
    // 2) 镜头（物体を書いた後の世界で求める）。镜头に相機の結びが無い片段は、Play と同じく場面の既定の相機を使う。
    RENDER3D::EDITORVIEW::EditorInteractiveViewRequest request;
    request.viewId = capture_.ViewId();
    request.purpose = RENDER3D::RenderViewPurpose::ToolPreview;
    request.width = width_;
    request.height = height_;
    CameraDirector resolver;
    resolver.SetBaseCamera(scene.GetSceneDocument().camera.defaultCameraObjectId.value_or(SceneObjectId{}));
    CinematicCameraEvaluation evaluation;
    if (!SEQUENCER::EvaluateSequenceCameraView(sequence_, bindings_, scene.GetWorld(), resolver, time,
                                               static_cast<float>(width_) / static_cast<float>(height_), evaluation,
                                               request.cameraFrame.camera)) {
        EditorOperationResult failure = OperationFailure(
            "CAMERA_EVALUATION_FAILED", "No valid shot camera or required binding resolves at this time.");
        failure.data = {{"time", time}};
        return failure;
    }
    // 3) この時刻の画面効果。
    auto effects = std::make_shared<std::vector<SEQUENCER::ScreenEffectSample>>();
    SEQUENCER::SampleSequenceScreenEffects(sequence_, evaluation, time, *effects);
    request.sequenceEffects = effects;
    request.cameraFrame.valid = true;
    request.cameraFrame.sourceCameraObjectId = evaluation.cameraObjectId.value;
    request.sceneRevision = scene.GetSceneDocumentRevision();
    request.contentRevision = std::hash<std::string>{}(std::to_string(documentRevision_) + ":" + std::to_string(time));
    request.cameraFrame.revision = request.contentRevision;
    request.visible = true;
    request.drawDebug = false;
    RENDER3D::EDITORVIEW::SubmitRequest(request);
    appliedOutputRevision_ = RENDER3D::EDITORVIEW::GetOutput(capture_.ViewId()).outputRevision;
    // 4) この時刻の回執。
    const MATH::Vec3 eye = request.cameraFrame.camera.GetPosition();
    const MATH::Vec3 target = request.cameraFrame.camera.GetTarget();
    nlohmann::json effectList = nlohmann::json::array();
    for (const auto& effect : *effects)
        effectList.push_back(
            {{"kind", static_cast<int>(effect.kind)}, {"amount", effect.amount}, {"weight", effect.weight}});
    frames_.push_back({{"time", time},
                       {"shotId", evaluation.shotId},
                       {"eye", {eye.x, eye.y, eye.z}},
                       {"target", {target.x, target.y, target.z}},
                       {"objectTracks", DescribeObjectTracks(scene.GetWorld())},
                       {"screenEffects", std::move(effectList)},
                       {"audioCues", DescribeAudioCues(time)}});
    char label[32];
    std::snprintf(label, sizeof(label), "t=%.2fs", static_cast<double>(time));
    EditorOperationResult started = capture_.Start(libraryRoot_, {{"label", label}});
    if (!started.ok)
        return started;
    capture_.Tick(true);
    return Pending();
}

void SequenceFramePreview::Tick(DocumentSceneBase& scene) {
    if (state_ != State::Capturing)
        return;
    if (!SceneUnchanged()) {
        // 世界が作り直された。元の姿勢は作り直しで戻っているので書き戻さない。
        objectPlayback_.reset();
        objectHandle_ = {};
        Finish(
            OperationFailure("SCENE_CHANGED", "The scene was rebuilt while rendering the preview; capture it again."));
        return;
    }
    if (objectHandle_.IsValid()) {
        // この視点の描画が済んだら（出力の版が進んだら）すぐ物体を戻す。画像の読み戻しは待たない。
        if (RENDER3D::EDITORVIEW::GetOutput(capture_.ViewId()).outputRevision != appliedOutputRevision_) {
            RestoreObjects();
        } else if (++appliedTicks_ > kMaximumAppliedTicks) {
            Finish(OperationFailure("PREVIEW_RENDER_TIMEOUT",
                                    "The preview view did not render in time; object poses were restored."));
            return;
        }
    }
    if (capture_.IsPending()) {
        EditorOperationResult polled = capture_.Poll();
        if (capture_.IsPending())
            return;
        RestoreObjects();
        if (!polled.ok) {
            Finish(std::move(polled));
            return;
        }
        const nlohmann::json image = polled.data["images"][0];
        frames_[index_]["image"] = image.value("path", std::string{});
        images_.push_back(image);
        ++index_;
    }
    if (index_ >= times_.size()) {
        Finish(BuildResult());
        return;
    }
    // 人がマウスで何かを動かしている間は、次の時刻の姿勢を世界へ書かない（離すまで待つ）。
    if (objectPlayback_ && ImGui::GetCurrentContext() != nullptr && ImGui::IsMouseDown(ImGuiMouseButton_Left))
        return;
    EditorOperationResult begun = BeginTime(scene);
    if (!begun.ok)
        Finish(std::move(begun));
}

EditorOperationResult SequenceFramePreview::Poll() {
    if (state_ == State::Idle)
        return OperationFailure("NO_CAPTURE", "No capture is pending.");
    if (state_ == State::Capturing)
        return Pending();
    state_ = State::Idle;
    return std::move(result_);
}

void SequenceFramePreview::Cancel() {
    RestoreObjects();
    objectPlayback_.reset();
    capture_.Cancel();
    result_ = {};
    state_ = State::Idle;
}

void SequenceFramePreview::Finish(EditorOperationResult result) {
    RestoreObjects();
    objectPlayback_.reset();
    capture_.Cancel();
    result_ = std::move(result);
    state_ = State::Finished;
}

bool SequenceFramePreview::SceneUnchanged() const {
    DocumentSceneBase* current = currentScene_ ? currentScene_() : nullptr;
    return current != nullptr && current == scene_ && current->GetWorld().GetRuntimeIdentity() == worldIdentity_;
}

void SequenceFramePreview::RestoreObjects() {
    // 止めると物体轨の駆動器が元の姿勢と灯の明るさへ戻す（その後に誰かが動かした物体には触らない）。
    if (objectPlayback_ && objectHandle_.IsValid() && SceneUnchanged())
        (void)objectPlayback_->Stop(objectHandle_);
    objectHandle_ = {};
    appliedTicks_ = 0;
}

EditorOperationResult SequenceFramePreview::Pending() const {
    return {true,
            "PENDING",
            "正在渲染演出预览",
            {{"pending", true},
             {"completed", index_},
             {"total", times_.size()},
             {"poll", {{"operation", "authoring.capture_status"}, {"parameters", nlohmann::json::object()}}}}};
}

nlohmann::json SequenceFramePreview::DescribeObjectTracks(const World& world) const {
    if (!objectTrackSkipReason_.empty())
        return {{"applied", 0}, {"skipped", objectTrackSkipReason_}};
    size_t applied = 0;
    nlohmann::json missing = nlohmann::json::array();
    for (const auto& track : sequence_.objectTracks) {
        if (!track.enabled || track.keys.empty())
            continue;
        SceneObjectId id;
        if (bindings_.Resolve(sequence_.bindings, track.target, id) && world.FindObject(id) != nullptr)
            ++applied;
        else
            missing.push_back(track.name);
    }
    return {{"applied", applied}, {"missingTargets", std::move(missing)}};
}

nlohmann::json SequenceFramePreview::DescribeAudioCues(float seconds) const {
    nlohmann::json cues = nlohmann::json::array();
    if (!sequence_.presentationCueTrack.enabled)
        return cues;
    for (const auto& clip : sequence_.presentationCueTrack.clips) {
        const float local = seconds - clip.startSeconds;
        if (clip.kind != SEQUENCER::PresentationCueKind::Audio || !(local >= 0.0f && local < clip.durationSeconds))
            continue;
        cues.push_back({{"id", clip.id},
                        {"name", clip.name},
                        {"soundPath", clip.soundPath},
                        {"localSeconds", local},
                        {"volume", clip.audio.volume * SEQUENCER::GetPresentationCueFadeGain(clip, local)}});
    }
    return cues;
}

EditorOperationResult SequenceFramePreview::BuildResult() const {
    nlohmann::json data = {{"label", "Sequence preview"},
                           {"assetGuid", assetGuid_.value},
                           {"documentRevision", documentRevision_},
                           {"sceneRevision", sceneRevision_},
                           {"width", width_},
                           {"height", height_},
                           {"images", images_},
                           {"frames", frames_},
                           {"coverage",
                            {{"cameraAnimation", true},
                             {"transitions", true},
                             {"objectTracks", objectTrackSkipReason_.empty()},
                             {"sequenceScreenEffects", true},
                             {"audioCuesListed", true},
                             {"vfxCues", false},
                             {"sequenceText", false},
                             {"audio", false},
                             {"sceneSimulation", false},
                             {"globalPost", false}}}};
    if (contactSheet_)
        data["contactSheet"] = WriteTimelineContactSheet(images_, times_, *contactSheet_);
    return OperationOk("演出预览已就绪。", std::move(data));
}
} // namespace HIKARI::EDITOR

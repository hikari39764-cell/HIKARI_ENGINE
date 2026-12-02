#include "Editor/Authoring/HIKARI_SequenceFramePreview.h"

#include <algorithm>
#include <cstdio>

#include "Assets/HIKARI_AssetDatabase.h"
#include "Editor/Authoring/HIKARI_SequencePreviewBindingResolver.h"
#include "Editor/Commands/HIKARI_EditorOperationContext.h"
#include "Editor/Workspaces/Cinematics/HIKARI_CinematicsWorkspaceController.h"
#include "Render3D/Views/HIKARI_EditorInteractiveViewRenderer.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"
#include "Scene/HIKARI_CameraDirector.h"
#include "Scene/HIKARI_World.h"
#include "Animation/Sequencer/HIKARI_AnimationTrackDriver.h"
#include "Scene/Sequencer/Drivers/HIKARI_CameraSequenceTrackDriver.h"
#include "Scene/Sequencer/Drivers/HIKARI_ObjectTrackDriver.h"
#include "Scene/Sequencer/Runtime/HIKARI_SequencePlaybackService.h"
#include "Scene/Sequencer/Tracks/HIKARI_ObjectTrack.h"

namespace HIKARI::EDITOR {
namespace {
// この視点の描画を待つ上限。最初の提出から数える（照明の焼き込みの間は提出しないので、その時間は入らない）。
constexpr std::chrono::seconds kRenderTimeout{10};
constexpr std::string_view kBlockLightingBake = "lightingBake";
constexpr std::string_view kBlockPlay = "play";
constexpr std::string_view kBlockUserPreview = "userSequencePreview";
constexpr std::string_view kWaitingPoseBusy = "objectPoseBusy";

// 物体姿勢を世界へ書いている会話（プロセスで同時に一つだけ）。二つが同じ物体へ書くと、元の姿勢の記録が互いの姿勢になる。
const SequenceFramePreview* g_poseOwner = nullptr;

// 物体轨と动画轨だけを残した写し。結び先は必須にしない（結ばれていない轨は動かさないだけで、他の轨は評価する）。
CinematicSequence ObjectTracksOnly(const CinematicSequence& sequence) {
    CinematicSequence reduced;
    reduced.id = sequence.id;
    reduced.name = sequence.name;
    reduced.durationSeconds = sequence.durationSeconds;
    reduced.bindings = sequence.bindings;
    for (auto& binding : reduced.bindings)
        binding.required = false;
    reduced.objectTracks = sequence.objectTracks;
    reduced.animationTracks = sequence.animationTracks;
    return reduced;
}

// この時刻に物体を書けない・書かない理由（空なら書ける）。書く前に毎回見る：Start の時だけでは、後から始まる
// 焼き込み・Play・人のプレビューを見逃す。焼き込みは待つ（描画のフレームが先に返る）、他の二つは書かずに撮る。
std::string_view PoseBlockReason(DocumentSceneBase& scene, const std::function<bool()>& lightingBakeRunning) {
    if (lightingBakeRunning && lightingBakeRunning())
        return kBlockLightingBake;
    if (scene.IsRuntimePlayActive())
        return kBlockPlay;
    // 人が電影機ワークスペースで同じ世界へプレビューを流している間は、その駆動器が毎フレーム同じ物体を書く。
    const auto* scenePlayback = scene.GetWorld().Services().Find<SEQUENCER::SequencePlaybackService>();
    if (scenePlayback != nullptr &&
        scenePlayback->FindActiveByChannel(SEQUENCER::kEditorSequencePreviewChannel).IsValid())
        return kBlockUserPreview;
    return {};
}
} // namespace

SequenceFramePreview::SequenceFramePreview(const CinematicsWorkspaceController& controller,
                                           std::function<DocumentSceneBase*()> scene,
                                           std::function<bool()> lightingBakeRunning)
    : controller_(controller), currentScene_(std::move(scene)), lightingBakeRunning_(std::move(lightingBakeRunning)),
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
    // 物体轨を世界へ書く再生器。不正な物体轨は、この預覧の物体轨だけを諦める（镜头と画面効果は撮る）。
    keyed_ = std::any_of(sequence_.objectTracks.begin(), sequence_.objectTracks.end(),
                         [](const auto& track) { return track.enabled && !track.keys.empty(); }) ||
             std::any_of(sequence_.animationTracks.begin(), sequence_.animationTracks.end(),
                         [](const auto& track) { return track.enabled && !track.clips.empty(); });
    objectPlayback_.reset();
    objectHandle_ = {};
    objectRejection_.clear();
    objectSkippedAny_ = false;
    if (keyed_) {
        objectSequence_ = ObjectTracksOnly(sequence_);
        NormalizeCinematicSequence(objectSequence_);
        if (SEQUENCER::ValidateObjectTracks(objectSequence_.objectTracks, objectRejection_) &&
            SEQUENCER::ValidateAnimationTracks(objectSequence_.animationTracks, objectSequence_.bindings,
                                               objectRejection_)) {
            objectPlayback_ = std::make_unique<SEQUENCER::SequencePlaybackService>();
            (void)objectPlayback_->RegisterDriver(std::make_unique<SEQUENCER::ObjectTrackDriver>(scene.GetWorld()));
            (void)objectPlayback_->RegisterDriver(std::make_unique<SEQUENCER::AnimationTrackDriver>(scene.GetWorld()));
        }
    }
    submitted_ = false;
    submittedWithPose_ = false;
    drawn_ = false;
    waiting_ = {};
    // 姿勢はここでは書かない：智能体の操作や画面が読む前に、EndUiFrame（このフレームの末尾）で書く。
    state_ = State::Capturing;
    return Pending();
}

void SequenceFramePreview::BeginUiFrame() {
    // 画面と操作が見る前に、毎フレーム必ず戻す（描画が済んだかどうかに関わらない）。
    ReleasePose();
}

void SequenceFramePreview::EndUiFrame(DocumentSceneBase& scene) {
    if (state_ != State::Capturing || drawn_)
        return;
    const std::string_view block = PoseBlockReason(scene, lightingBakeRunning_);
    if (block == kBlockLightingBake) {
        // 焼き込みの間は描画のフレームが先に返る。出していた要求は取り下げ、終わってから姿勢と一緒に出し直す
        // （終わったフレームで姿勢なしの絵を撮らないように。待ちの時間も上限に数えない）。
        Retract(block);
        return;
    }
    // 姿勢を要らない提出は、描画を待つだけ。
    if (submitted_ && !submittedWithPose_)
        return;
    waiting_ = {};
    const float time = times_[index_];
    std::string_view skipped = !keyed_ ? std::string_view{} : !objectRejection_.empty() ? "rejected" : block;
    bool wrote = false;
    if (objectPlayback_ && skipped.empty()) {
        const PoseWrite write = WritePose(time);
        if (write == PoseWrite::Occupied) {
            Retract(kWaitingPoseBusy);
            return;
        }
        wrote = write == PoseWrite::Written;
        if (!wrote)
            skipped = "rejected";
    }
    // 姿勢を前提に出した要求を、姿勢なしで描かせない（取り下げて、姿勢を飛ばした理由つきで出し直す）。
    if (submitted_ && !wrote)
        Retract({});
    if (submitted_)
        return; // 姿勢を書き直しただけ：同じ要求がこの姿勢で描かれる。
    if (EditorOperationResult submitted = SubmitTime(scene, time, skipped); !submitted.ok)
        Finish(std::move(submitted));
}

SequenceFramePreview::PoseWrite SequenceFramePreview::WritePose(float time) {
    if (g_poseOwner != nullptr && g_poseOwner != this)
        return PoseWrite::Occupied;
    SEQUENCER::SequencePlaybackOptions options;
    options.holdAtEnd = true;
    objectHandle_ = objectPlayback_->PlayInline(objectSequence_, bindings_, options, time);
    if (!objectHandle_.IsValid()) {
        // PlayInline は拒否の診断を返さない。ValidateObjectTracks（Start で済ませた）が拾えなかった理由は分からない。
        objectRejection_ = "The playback service rejected the object tracks.";
        objectPlayback_.reset();
        return PoseWrite::Rejected;
    }
    g_poseOwner = this;
    SEQUENCER::SequenceEvaluationContext context;
    context.previousTimeSeconds = time;
    context.currentTimeSeconds = time;
    context.durationSeconds = objectSequence_.durationSeconds;
    context.reason = SEQUENCER::SequenceEvaluationReason::Seek;
    context.mode = SEQUENCER::SequenceEvaluationMode::Preview;
    (void)objectPlayback_->EvaluateExternal(objectHandle_, context);
    return PoseWrite::Written;
}

EditorOperationResult SequenceFramePreview::SubmitTime(DocumentSceneBase& scene, float time, std::string_view skipped) {
    // 1) 镜头（物体を書いた後の世界で求める：動く物体に結ばれていても同じ時刻で追える）。镜头に相機の結びが無い片段は、
    //    Play と同じく場面の既定の相機を使う。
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
    // 2) この時刻の画面効果。
    auto effects = std::make_shared<std::vector<SEQUENCER::ScreenEffectSample>>();
    SEQUENCER::SampleSequenceScreenEffects(sequence_, evaluation, time, *effects);
    request.sequenceEffects = effects;
    request.cameraFrame.valid = true;
    request.cameraFrame.sourceCameraObjectId = evaluation.cameraObjectId.value;
    request.sceneRevision = scene.GetSceneDocumentRevision();
    // 続けて同じ視点へ出すので、同じ時刻が並んでも前の要求と区別できるよう通し番号を入れる。
    request.contentRevision = std::hash<std::string>{}(std::to_string(documentRevision_) + ":" +
                                                       std::to_string(index_) + ":" + std::to_string(time));
    request.cameraFrame.revision = request.contentRevision;
    request.visible = true;
    request.drawDebug = false;
    RENDER3D::EDITORVIEW::SubmitRequest(request);
    submittedRevision_ = RENDER3D::EDITORVIEW::GetOutput(capture_.ViewId()).outputRevision;
    // 3) この時刻の回執。
    const MATH::Vec3 eye = request.cameraFrame.camera.GetPosition();
    const MATH::Vec3 target = request.cameraFrame.camera.GetTarget();
    nlohmann::json effectList = nlohmann::json::array();
    for (const auto& effect : *effects)
        effectList.push_back(
            {{"kind", static_cast<int>(effect.kind)}, {"amount", effect.amount}, {"weight", effect.weight}});
    nlohmann::json frame = {{"time", time},
                            {"shotId", evaluation.shotId},
                            {"eye", {eye.x, eye.y, eye.z}},
                            {"target", {target.x, target.y, target.z}},
                            {"objectTracks", DescribeObjectTracks(scene.GetWorld(), skipped)},
                            {"screenEffects", std::move(effectList)},
                            {"audioCues", DescribeAudioCues(time)}};
    if (frames_.size() > index_)
        frames_[index_] = std::move(frame); // 取り下げて出し直した時刻
    else
        frames_.push_back(std::move(frame));
    objectSkippedAny_ = objectSkippedAny_ || !skipped.empty();
    // 4) 画像の撮影を頼む（この要求を最初に描いたフレームから読む）。
    char label[32];
    std::snprintf(label, sizeof(label), "t=%.2fs", static_cast<double>(time));
    EditorOperationResult started = capture_.Start(libraryRoot_, {{"label", label}});
    if (!started.ok)
        return started;
    capture_.Tick(true);
    submitted_ = true;
    submittedWithPose_ = objectHandle_.IsValid();
    drawn_ = false;
    submittedAt_ = std::chrono::steady_clock::now();
    return OperationOk(std::string{});
}

void SequenceFramePreview::Retract(std::string_view waiting) {
    waiting_ = waiting;
    if (!submitted_)
        return;
    capture_.Cancel();
    submitted_ = false;
    submittedWithPose_ = false;
}

void SequenceFramePreview::Tick(DocumentSceneBase& scene) {
    if (state_ != State::Capturing)
        return;
    // 文書が変わった（人や智能体の編集、Play の開始と終了を含む）。物体はこのフレームの BeginUiFrame で戻っている。
    // PreviewStatus の判定と同じ。
    if (scene.GetSceneDocumentRevision() != sceneRevision_) {
        Finish(
            OperationFailure("DOCUMENT_CONFLICT", "The scene changed while rendering the preview; capture it again."));
        return;
    }
    if (!submitted_)
        return; // EndUiFrame が姿勢と一緒に出す（焼き込みなどの間は待つ）。
    if (!drawn_ && RENDER3D::EDITORVIEW::GetOutput(capture_.ViewId()).outputRevision != submittedRevision_)
        drawn_ = true;
    if (!drawn_) {
        if (std::chrono::steady_clock::now() - submittedAt_ > kRenderTimeout) {
            EditorOperationResult failure =
                OperationFailure("PREVIEW_RENDER_TIMEOUT", "The preview view did not render within " +
                                                               std::to_string(kRenderTimeout.count()) + " seconds.");
            failure.data = {{"time", times_[index_]}};
            if (const auto output = RENDER3D::EDITORVIEW::GetOutput(capture_.ViewId());
                output.failure != RENDER3D::EDITORVIEW::EditorInteractiveViewFailure::None)
                failure.data["renderFailure"] =
                    std::string(RENDER3D::EDITORVIEW::GetEditorInteractiveViewFailureMessage(output.failure));
            Finish(std::move(failure));
        }
        return;
    }
    // 描画が済んだ：姿勢は次の EndUiFrame まで書かれない。画像の読み戻しを待つ。
    EditorOperationResult polled = capture_.Poll(true);
    if (capture_.IsPending())
        return;
    if (!polled.ok) {
        Finish(std::move(polled));
        return;
    }
    const nlohmann::json image = polled.data["images"][0];
    frames_[index_]["image"] = image.value("path", std::string{});
    images_.push_back(image);
    ++index_;
    submitted_ = false;
    submittedWithPose_ = false;
    drawn_ = false;
    if (index_ >= times_.size())
        Finish(BuildResult());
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
    ReleasePose();
    objectPlayback_.reset();
    capture_.Cancel();
    result_ = {};
    state_ = State::Idle;
}

void SequenceFramePreview::Finish(EditorOperationResult result) {
    ReleasePose();
    objectPlayback_.reset();
    capture_.Cancel(); // 続けて使っていた視点もここで片づける。
    result_ = std::move(result);
    state_ = State::Finished;
}

bool SequenceFramePreview::SameScene() const {
    DocumentSceneBase* current = currentScene_ ? currentScene_() : nullptr;
    return current != nullptr && current == scene_;
}

void SequenceFramePreview::ReleasePose() {
    // 止めると物体轨の駆動器が元の姿勢と灯の明るさへ戻す（その後に誰かが動かした物体には触らない）。場面が替わって
    // いたら世界を触らない（作り直しで元に戻っている）。
    if (objectPlayback_ && objectHandle_.IsValid() && SameScene())
        (void)objectPlayback_->Stop(objectHandle_);
    objectHandle_ = {};
    if (g_poseOwner == this)
        g_poseOwner = nullptr;
}

EditorOperationResult SequenceFramePreview::Pending() const {
    nlohmann::json data = {
        {"pending", true},
        {"stage", drawn_ ? "readback" : "render"},
        {"completed", index_},
        {"total", times_.size()},
        {"poll", {{"operation", "authoring.capture_status"}, {"parameters", nlohmann::json::object()}}}};
    if (!waiting_.empty())
        data["waiting"] = std::string(waiting_);
    const auto output = RENDER3D::EDITORVIEW::GetOutput(capture_.ViewId());
    if (output.failure != RENDER3D::EDITORVIEW::EditorInteractiveViewFailure::None)
        data["renderFailure"] = RENDER3D::EDITORVIEW::GetEditorInteractiveViewFailureMessage(output.failure);
    return {true, "PENDING", "正在渲染演出预览", std::move(data)};
}

nlohmann::json SequenceFramePreview::DescribeObjectTracks(const World& world, std::string_view skipped) const {
    if (!skipped.empty()) {
        nlohmann::json described = {{"applied", 0}, {"skipped", std::string(skipped)}};
        if (skipped == "rejected")
            described["error"] = objectRejection_;
        return described;
    }
    // 書いた時刻の回執：結び先が世界にある轨の数と、無かった轨の名前。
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
                             {"objectTracks", !objectSkippedAny_},
                             // 动画轨の層は書くが、姿勢は次の世界の更新で読まれるので撮った絵に出る保証が無い。
                             {"animationTracks", false},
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

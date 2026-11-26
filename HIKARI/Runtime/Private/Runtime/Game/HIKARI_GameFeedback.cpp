// ゲーム層の手応え：顿帧（時間の遅れの令牌を自動で返す、重なると一番強い物）、カメラの一跳ね（揺れ・押し・画角・後処理）、
// 受けた時の光り（材質の発光を足して消す）、音楽の切り替え、簡単な追いかけカメラ。
// どれも「一度呼べば後は引擎が毎フレーム出し直して戻す」。毎フレーム GameHost::Update の最後（UpdateFeedback）で進める。
// 引擎の部品のヘッダー（項目表 JSONFIELDS を使う）は HIKARI/Game.h（GameHost.h が読む）より先に読む。
#include "Scene/Components/Rendering/Model/HIKARI_ModelComponent.h"

#include "Runtime/Game/HIKARI_GameHost.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "Core/Math/HIKARI_Transform3D.h"
#include "HIKARI/Project/ActionViews.h"
#include "HIKARI/Project/AudioView.h"
#include "HIKARI/Project/ComponentViews.h"
#include "HIKARI/Project/PresentationTypes.h"
#include "Runtime/Project/HIKARI_GameProjectBridgeAccess.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_World.h"
#include "Vfx/Post/HIKARI_PostSystem.h"

namespace HIKARI::GAME {
namespace {

// 時間の遅れ・カメラ・後処理への要求に付ける出所の番号（ゲーム層の物と分かるように "HIKARIG" + 種類）。
constexpr uint64_t kHitStopSource = 0x48494B4152494701ull;
constexpr uint64_t kTimeScaleSource = 0x48494B4152494702ull;
constexpr uint64_t kPauseSource = 0x48494B4152494703ull;
constexpr uint64_t kCameraSource = 0x48494B4152494704ull;
constexpr uint64_t kPostSource = 0x48494B4152494705ull;
constexpr uint64_t kFollowSource = 0x48494B4152494706ull;
constexpr int32_t kTimeScalePriority = 100;
constexpr int32_t kPausePriority = 300;
constexpr uint32_t kMaximumFlashMaterials = 64u;
constexpr float kTwoPi = 6.28318530718f;

WorldView ViewOf(World* world) noexcept { return world != nullptr ? PROJECT::MakeGameWorldView(*world) : WorldView{}; }

ModelView ModelOf(World& world, uint64_t entity) noexcept {
    const WorldView view = PROJECT::MakeGameWorldView(world);
    return view.FindObject(GameProjectObjectHandle{GameProjectWorldHandle{world.GetRuntimeIdentity()}, entity})
        .GetModel();
}

// 一跳ね：最初の 15% で上がり、残りで滑らかに戻る。
float PulseEnvelope(float elapsed, float seconds) noexcept {
    if (!(seconds > 0.0f) || elapsed >= seconds) {
        return 0.0f;
    }
    const float x = (std::max)(elapsed, 0.0f) / seconds;
    if (x < 0.15f) {
        return x / 0.15f;
    }
    const float back = 1.0f - (x - 0.15f) / 0.85f;
    return back * back;
}

} // namespace

// ------------------------------------------------------------------------------------------------
// 顿帧の重なり
// ------------------------------------------------------------------------------------------------
void HitStopStack::Add(float seconds, float scale) {
    if (!std::isfinite(seconds) || !std::isfinite(scale) || seconds <= 0.0f) {
        return;
    }
    entries_.push_back(Entry{std::clamp(scale, 0.0f, 1.0f), seconds});
}

void HitStopStack::Advance(float unscaledDt) noexcept {
    if (!std::isfinite(unscaledDt) || unscaledDt <= 0.0f) {
        return;
    }
    for (Entry& entry : entries_) {
        entry.remaining -= unscaledDt;
    }
    std::erase_if(entries_, [](const Entry& entry) { return entry.remaining <= 1.0e-6f; });
}

bool HitStopStack::Current(float& outScale, float& outRemaining) const noexcept {
    outScale = 1.0f;
    outRemaining = 0.0f;
    if (entries_.empty()) {
        return false;
    }
    // 一番遅い物。同じ遅さなら長く残る方。
    const Entry* strongest = &entries_.front();
    for (const Entry& entry : entries_) {
        if (entry.scale < strongest->scale ||
            (entry.scale == strongest->scale && entry.remaining > strongest->remaining)) {
            strongest = &entry;
        }
    }
    outScale = strongest->scale;
    outRemaining = strongest->remaining;
    return true;
}

// ------------------------------------------------------------------------------------------------
// 状態
// ------------------------------------------------------------------------------------------------
struct GameHost::FeedbackState {
    HitStopStack hitStops{};
    std::vector<std::pair<float, float>> pendingHitStops{}; // このフレームに足された物（秒、遅さ）。進めた後に入れる
    uint64_t hitStopToken = 0u;
    float submittedHitStopScale = -1.0f;
    int32_t submittedHitStopPriority = 0;
    uint64_t timeScaleToken = 0u;
    uint64_t pauseToken = 0u;

    struct Shake {
        float amplitude = 0.0f;
        float seconds = 0.0f;
        float frequency = 24.0f;
        float elapsed = 0.0f;
        float phase = 0.0f;
    };
    struct Kick {
        Vec3 offset{};
        float seconds = 0.0f;
        float elapsed = 0.0f;
    };
    struct FovPulse {
        float radians = 0.0f;
        float seconds = 0.0f;
        float elapsed = 0.0f;
    };
    struct PostPulse {
        std::string effectId{};
        uint32_t parameterIndex = 0u;
        std::string parameterKey{}; // effectId が空の時：効果の引数の名前（chroma.pixels など）
        float value = 0.0f;
        float seconds = 0.0f;
        float elapsed = 0.0f;
    };
    std::vector<Shake> shakes{};
    std::vector<Kick> kicks{};
    std::vector<FovPulse> fovs{};
    std::vector<PostPulse> posts{};

    struct Follow {
        uint64_t entity = 0u;
        Vec3 offset{};
        float smoothSeconds = 0.1f;
        uint64_t requestedFrame = ~0ull;
        bool hasEye = false;
        Vec3 eye{};
    } follow{};

    struct FlashRecord {
        uint64_t entity = 0u;
        Color color{};
        float strength = 0.0f;
        float seconds = 0.0f;
        float elapsed = 0.0f;
        std::vector<GameProjectModelMaterialColor> originals{};
    };
    std::vector<FlashRecord> flashes{};

    struct Music {
        uint64_t current = 0u;
        float currentVolume = 1.0f;
        uint64_t previous = 0u;
        float previousVolume = 1.0f;
        float fadeSeconds = 0.0f;
        float elapsed = 0.0f;
    } music{};
};

void GameHost::FeedbackStateDeleter::operator()(FeedbackState* state) const noexcept { delete state; }

GameHost::FeedbackState& GameHost::Feedback() {
    if (feedback_ == nullptr) {
        feedback_.reset(new FeedbackState());
    }
    return *feedback_;
}

// ------------------------------------------------------------------------------------------------
// 入口（サービスから）
// ------------------------------------------------------------------------------------------------
void GameHost::AddHitStop(float seconds, float scale) {
    if (std::isfinite(seconds) && std::isfinite(scale) && seconds > 0.0f) {
        Feedback().pendingHitStops.emplace_back(seconds, std::clamp(scale, 0.0f, 1.0f));
    }
}

void GameHost::SetTimeScale(float scale) {
    if (!std::isfinite(scale)) {
        return;
    }
    FeedbackState& state = Feedback();
    const TimeDilationView time = ViewOf(world_).GetTimeDilation();
    if (scale >= 1.0f) {
        if (state.timeScaleToken != 0u) {
            (void)time.Release(state.timeScaleToken);
            state.timeScaleToken = 0u;
        }
        return;
    }
    GameProjectTimeDilationRequest request{};
    request.sourceId = kTimeScaleSource;
    request.priority = kTimeScalePriority;
    request.scale = std::clamp(scale, 0.0f, 1.0f);
    request.durationUnscaledSeconds = 0.0f; // 戻すまで
    state.timeScaleToken = time.Request(request);
}

void GameHost::SetPaused(bool paused) {
    FeedbackState& state = Feedback();
    const TimeDilationView time = ViewOf(world_).GetTimeDilation();
    if (!paused) {
        if (state.pauseToken != 0u) {
            (void)time.Release(state.pauseToken);
            state.pauseToken = 0u;
        }
        return;
    }
    GameProjectTimeDilationRequest request{};
    request.sourceId = kPauseSource;
    request.priority = kPausePriority;
    request.scale = 0.0f;
    state.pauseToken = time.Request(request);
}

void GameHost::AddCameraShake(float amplitude, float seconds, float frequency) {
    if (std::isfinite(amplitude) && std::isfinite(seconds) && std::isfinite(frequency) && seconds > 0.0f) {
        FeedbackState& state = Feedback();
        state.shakes.push_back(FeedbackState::Shake{amplitude, seconds, (std::max)(frequency, 0.0f), 0.0f,
                                                    static_cast<float>(state.shakes.size()) * 1.7f});
    }
}

void GameHost::AddCameraKick(::HIKARI::Vec3 offset, float seconds) {
    if (std::isfinite(offset.x) && std::isfinite(offset.y) && std::isfinite(offset.z) && std::isfinite(seconds) &&
        seconds > 0.0f) {
        Feedback().kicks.push_back(FeedbackState::Kick{offset, seconds, 0.0f});
    }
}

void GameHost::AddCameraFov(float radians, float seconds) {
    if (std::isfinite(radians) && std::isfinite(seconds) && seconds > 0.0f) {
        Feedback().fovs.push_back(FeedbackState::FovPulse{radians, seconds, 0.0f});
    }
}

void GameHost::AddPostPulse(std::string effectId, uint32_t parameterIndex, float value, float seconds) {
    if (!effectId.empty() && std::isfinite(value) && std::isfinite(seconds) && seconds > 0.0f) {
        FeedbackState::PostPulse pulse{};
        pulse.effectId = std::move(effectId);
        pulse.parameterIndex = parameterIndex;
        pulse.value = value;
        pulse.seconds = seconds;
        Feedback().posts.push_back(std::move(pulse));
    }
}

void GameHost::AddPostPulseByKey(std::string parameterKey, float value, float seconds) {
    if (!parameterKey.empty() && std::isfinite(value) && std::isfinite(seconds) && seconds > 0.0f) {
        FeedbackState::PostPulse pulse{};
        pulse.parameterKey = std::move(parameterKey);
        pulse.value = value;
        pulse.seconds = seconds;
        Feedback().posts.push_back(std::move(pulse));
    }
}

void GameHost::FollowCamera(uint64_t entity, ::HIKARI::Vec3 offset, float smoothSeconds) {
    FeedbackState& state = Feedback();
    if (state.follow.entity != entity) {
        state.follow.hasEye = false;
    }
    state.follow.entity = entity;
    state.follow.offset = offset;
    state.follow.smoothSeconds = std::isfinite(smoothSeconds) ? (std::max)(smoothSeconds, 0.0f) : 0.1f;
    state.follow.requestedFrame = frame_.frameIndex;
}

void GameHost::Flash(uint64_t entity, const ::HIKARI::Color& color, float strength, float seconds) {
    const uint64_t resolved = ResolveEntity(entity);
    if (world_ == nullptr || resolved == 0u || !std::isfinite(strength) || !std::isfinite(seconds) || seconds <= 0.0f ||
        strength <= 0.0f) {
        return;
    }
    FeedbackState& state = Feedback();
    for (FeedbackState::FlashRecord& flash : state.flashes) {
        if (flash.entity != resolved) {
            continue;
        }
        // 光っている最中：今の明るさより強ければ置き換える（元の色はそのまま）。
        const float current = flash.strength * (1.0f - flash.elapsed / flash.seconds);
        if (strength >= current) {
            flash.color = color;
            flash.strength = strength;
            flash.seconds = seconds;
            flash.elapsed = 0.0f;
        }
        return;
    }
    FeedbackState::FlashRecord flash{};
    flash.entity = resolved;
    flash.color = color;
    flash.strength = strength;
    flash.seconds = seconds;
    const ModelView model = ModelOf(*world_, resolved);
    for (uint32_t index = 0u; index < kMaximumFlashMaterials; ++index) {
        GameProjectModelMaterialColor original{};
        if (!model.TryGetMaterialColor(index, original)) {
            break;
        }
        flash.originals.push_back(original);
    }
    if (!flash.originals.empty()) {
        state.flashes.push_back(std::move(flash));
    }
}

uint64_t GameHost::PlayMusic(uint64_t playback, float volume, float fadeSeconds) {
    FeedbackState& state = Feedback();
    const AudioView audio = ViewOf(world_).GetAudio();
    if (state.music.previous != 0u) {
        (void)audio.Stop(GameProjectAudioPlaybackHandle{state.music.previous});
    }
    state.music.previous = state.music.current;
    state.music.previousVolume = state.music.currentVolume;
    state.music.current = playback;
    state.music.currentVolume = std::isfinite(volume) ? (std::max)(volume, 0.0f) : 1.0f;
    state.music.fadeSeconds = std::isfinite(fadeSeconds) ? (std::max)(fadeSeconds, 0.0f) : 0.0f;
    state.music.elapsed = 0.0f;
    if (state.music.fadeSeconds > 0.0f && playback != 0u) {
        (void)audio.SetVolume(GameProjectAudioPlaybackHandle{playback}, 0.0f);
    } else if (state.music.previous != 0u) {
        (void)audio.Stop(GameProjectAudioPlaybackHandle{state.music.previous});
        state.music.previous = 0u;
    }
    return playback;
}

void GameHost::StopMusic(float fadeSeconds) { (void)PlayMusic(0u, 0.0f, fadeSeconds); }

bool GameHost::HasActiveFeedback() const noexcept {
    if (feedback_ == nullptr) {
        return false;
    }
    const FeedbackState& state = *feedback_;
    return !state.hitStops.Empty() || !state.pendingHitStops.empty() || !state.shakes.empty() || !state.kicks.empty() ||
           !state.fovs.empty() || !state.posts.empty() || !state.flashes.empty();
}

float GameHost::CurrentHitStopScale() const noexcept {
    float scale = 1.0f;
    float remaining = 0.0f;
    return feedback_ != nullptr && feedback_->hitStops.Current(scale, remaining) ? scale : 1.0f;
}

// ------------------------------------------------------------------------------------------------
// 毎フレーム
// ------------------------------------------------------------------------------------------------
void GameHost::UpdateFeedback(const FrameContext& frame) {
    if (feedback_ == nullptr) {
        return;
    }
    FeedbackState& state = *feedback_;
    const float dt = std::isfinite(frame.unscaledDt) ? (std::max)(frame.unscaledDt, 0.0f) : 0.0f;
    const WorldView view = ViewOf(world_);

    // 顿帧：古い物を進めてから、このフレームに足された物を入れる。一番強い物が替わった時だけ出し直す。
    state.hitStops.Advance(dt);
    const bool added = !state.pendingHitStops.empty();
    for (const auto& [seconds, scale] : state.pendingHitStops) {
        state.hitStops.Add(seconds, scale);
    }
    state.pendingHitStops.clear();
    float hitStopScale = 1.0f;
    float hitStopRemaining = 0.0f;
    if (state.hitStops.Current(hitStopScale, hitStopRemaining)) {
        if (added || hitStopScale != state.submittedHitStopScale || state.hitStopToken == 0u ||
            hitStopPriority_ != state.submittedHitStopPriority) {
            GameProjectTimeDilationRequest request{};
            request.sourceId = kHitStopSource;
            request.priority = hitStopPriority_;
            request.scale = hitStopScale;
            request.durationUnscaledSeconds = hitStopRemaining; // 引擎側も同じ時間で切れる（世界が消えても戻る）
            state.hitStopToken = view.GetTimeDilation().Request(request);
            state.submittedHitStopScale = hitStopScale;
            state.submittedHitStopPriority = hitStopPriority_;
        }
    } else if (state.hitStopToken != 0u) {
        (void)view.GetTimeDilation().Release(state.hitStopToken);
        state.hitStopToken = 0u;
        state.submittedHitStopScale = -1.0f;
    }

    // カメラの一跳ね：揺れは視点の局所、押しは世界、画角は足す。
    if (!state.shakes.empty() || !state.kicks.empty() || !state.fovs.empty()) {
        GameProjectCameraModifier modifier{};
        modifier.sourceId = kCameraSource;
        modifier.priority = 0;
        Vec3 local{};
        Vec3 world{};
        float fov = 0.0f;
        for (FeedbackState::Shake& shake : state.shakes) {
            shake.elapsed += dt;
            const float fade = shake.elapsed < shake.seconds ? 1.0f - shake.elapsed / shake.seconds : 0.0f;
            const float angle = kTwoPi * shake.frequency * shake.elapsed + shake.phase;
            local += Vec3{std::sin(angle), 0.6f * std::sin(angle * 1.37f + 0.9f), 0.0f} * (shake.amplitude * fade);
        }
        for (FeedbackState::Kick& kick : state.kicks) {
            kick.elapsed += dt;
            world += kick.offset * PulseEnvelope(kick.elapsed, kick.seconds);
        }
        for (FeedbackState::FovPulse& pulse : state.fovs) {
            pulse.elapsed += dt;
            fov += pulse.radians * PulseEnvelope(pulse.elapsed, pulse.seconds);
        }
        std::erase_if(state.shakes, [](const FeedbackState::Shake& shake) { return shake.elapsed >= shake.seconds; });
        std::erase_if(state.kicks, [](const FeedbackState::Kick& kick) { return kick.elapsed >= kick.seconds; });
        std::erase_if(state.fovs, [](const FeedbackState::FovPulse& pulse) { return pulse.elapsed >= pulse.seconds; });
        modifier.localPositionOffset = {local.x, local.y, local.z};
        modifier.worldPositionOffset = {world.x, world.y, world.z};
        modifier.verticalFovOffsetRadians = fov;
        (void)view.GetCamera().SubmitModifier(modifier);
    }

    // 後処理の引数の一跳ね（このフレームだけ有効な要求を毎フレーム出す）。名前で書いた物（effectId が空、parameterKey に
    // 効果の引数の名前）は、今効いている全体の後処理の層から引数を探して上書きする。
    for (FeedbackState::PostPulse& pulse : state.posts) {
        pulse.elapsed += dt;
        const float value = pulse.value * PulseEnvelope(pulse.elapsed, pulse.seconds);
        if (pulse.effectId.empty()) {
            (void)POST::PostSystem::SubmitEffectParameterByKey(pulse.parameterKey, value, 0, kPostSource);
            continue;
        }
        GameProjectPostProfileParameterRequest request{};
        request.sourceId = kPostSource;
        request.parameterIndex = pulse.parameterIndex;
        request.value = {value, value, value, value};
        (void)view.GetPresentationVfx().SubmitPostProfileParameter(pulse.effectId, request);
    }
    std::erase_if(state.posts, [](const FeedbackState::PostPulse& pulse) { return pulse.elapsed >= pulse.seconds; });

    // 追いかけカメラ（このフレームに Camera::Follow が呼ばれた時だけ）。
    if (state.follow.requestedFrame == frame.frameIndex && world_ != nullptr) {
        Transform3D transform{};
        const uint64_t target = ResolveEntity(state.follow.entity);
        if (target != 0u && world_->TryGetWorldTransform(RuntimeObjectHandle::FromValue(target), transform)) {
            const Vec3 focus{transform.position.x, transform.position.y, transform.position.z};
            const Vec3 desired = focus + state.follow.offset;
            if (!state.follow.hasEye || state.follow.smoothSeconds <= 0.0f) {
                state.follow.eye = desired;
                state.follow.hasEye = true;
            } else {
                const float blend = 1.0f - std::exp(-dt / state.follow.smoothSeconds);
                state.follow.eye = state.follow.eye + (desired - state.follow.eye) * blend;
            }
            GameProjectCameraPose current{};
            const bool hasPose = view.GetCamera().GetRenderedPose(current);
            GameProjectCameraPoseRequest request{};
            request.sourceId = kFollowSource;
            request.pose.eye = {state.follow.eye.x, state.follow.eye.y, state.follow.eye.z};
            request.pose.target = {focus.x, focus.y, focus.z};
            request.pose.verticalFovRadians = hasPose ? current.verticalFovRadians : 1.0471976f;
            request.pose.aspectRatio = hasPose ? current.aspectRatio : 16.0f / 9.0f;
            (void)view.GetCamera().SubmitPose(request);
        }
    }

    // 光り：材質の発光を足し、時間で消す。終わったら元へ戻す。
    for (FeedbackState::FlashRecord& flash : state.flashes) {
        flash.elapsed += dt;
        if (world_ == nullptr) {
            continue;
        }
        const ModelView model = ModelOf(*world_, flash.entity);
        const bool done = flash.elapsed >= flash.seconds;
        const float strength = done ? 0.0f : flash.strength * (1.0f - flash.elapsed / flash.seconds);
        for (uint32_t index = 0u; index < static_cast<uint32_t>(flash.originals.size()); ++index) {
            const GameProjectModelMaterialColor& original = flash.originals[index];
            if (done) {
                (void)model.ClearMaterialColorOverride(index);
            } else {
                (void)model.SetMaterialColorOverride(index, original.baseColor, original.opacity,
                                                     {flash.color.r, flash.color.g, flash.color.b},
                                                     strength * flash.color.a);
            }
        }
    }
    std::erase_if(state.flashes,
                  [](const FeedbackState::FlashRecord& flash) { return flash.elapsed >= flash.seconds; });

    // 音楽の切り替え（前の曲を下げ、今の曲を上げる）。
    if (state.music.fadeSeconds > 0.0f && state.music.elapsed < state.music.fadeSeconds) {
        state.music.elapsed += dt;
        const float t = (std::min)(state.music.elapsed / state.music.fadeSeconds, 1.0f);
        const AudioView audio = view.GetAudio();
        if (state.music.current != 0u) {
            (void)audio.SetVolume(GameProjectAudioPlaybackHandle{state.music.current}, state.music.currentVolume * t);
        }
        if (state.music.previous != 0u) {
            if (t >= 1.0f) {
                (void)audio.Stop(GameProjectAudioPlaybackHandle{state.music.previous});
                state.music.previous = 0u;
            } else {
                (void)audio.SetVolume(GameProjectAudioPlaybackHandle{state.music.previous},
                                      state.music.previousVolume * (1.0f - t));
            }
        }
    }
}

void GameHost::ResetFeedback() noexcept {
    if (feedback_ == nullptr) {
        return;
    }
    try {
        FeedbackState& state = *feedback_;
        const WorldView view = ViewOf(world_);
        const TimeDilationView time = view.GetTimeDilation();
        for (const uint64_t token : {state.hitStopToken, state.timeScaleToken, state.pauseToken}) {
            if (token != 0u) {
                (void)time.Release(token);
            }
        }
        if (world_ != nullptr) {
            for (const FeedbackState::FlashRecord& flash : state.flashes) {
                const ModelView model = ModelOf(*world_, flash.entity);
                for (uint32_t index = 0u; index < static_cast<uint32_t>(flash.originals.size()); ++index) {
                    (void)model.ClearMaterialColorOverride(index);
                }
            }
        }
    } catch (...) {
    }
    feedback_.reset();
}

} // namespace HIKARI::GAME

// ------------------------------------------------------------------------------------------------
// SDK の入口：Entity の表示と光り、Time の遅れ、Camera
// ------------------------------------------------------------------------------------------------
namespace HIKARI {

using GAME::CurrentHost;
using GAME::GameHost;

void Entity::SetVisible(bool visible) const {
    GameHost* host = CurrentHost("Entity::SetVisible");
    GameObject* object = host != nullptr ? host->ResolveObject(handle_) : nullptr;
    if (ModelComponent* model = object != nullptr ? object->GetComponent<ModelComponent>() : nullptr) {
        model->SetVisible(visible);
    }
}

void Entity::Flash(const Color& color, float strength, float seconds) const {
    if (GameHost* host = CurrentHost("Entity::Flash")) {
        host->Flash(handle_, color, strength, seconds);
    }
}

namespace Time {

void SetScale(float scale) {
    if (GameHost* host = CurrentHost("Time::SetScale")) {
        host->SetTimeScale(scale);
    }
}

void HitStop(float seconds, float scale) {
    if (GameHost* host = CurrentHost("Time::HitStop")) {
        host->AddHitStop(seconds, scale);
    }
}

void SetHitStopPriority(int priority) {
    if (GameHost* host = CurrentHost("Time::SetHitStopPriority")) {
        host->SetHitStopPriority(static_cast<int32_t>(priority));
    }
}

void Pause(bool paused) {
    if (GameHost* host = CurrentHost("Time::Pause")) {
        host->SetPaused(paused);
    }
}

} // namespace Time

namespace Camera {

void Shake(float amplitude, float seconds, float frequency) {
    if (GameHost* host = CurrentHost("Camera::Shake")) {
        host->AddCameraShake(amplitude, seconds, frequency);
    }
}

void Kick(Vec3 worldDirection, float distance, float seconds) {
    if (GameHost* host = CurrentHost("Camera::Kick")) {
        host->AddCameraKick(worldDirection.Normalized() * distance, seconds);
    }
}

void Fov(float degreesOffset, float seconds) {
    if (GameHost* host = CurrentHost("Camera::Fov")) {
        host->AddCameraFov(degreesOffset * kDegToRad, seconds);
    }
}

void PostPulse(std::string_view postParam, float value, float seconds) {
    GameHost* host = CurrentHost("Camera::PostPulse");
    if (host == nullptr) {
        return;
    }
    // "効果ID#番号" でなければ効果の引数の名前（chroma.pixels、chromaticPixels など）。
    const size_t hash = postParam.rfind('#');
    if (hash == std::string_view::npos) {
        host->AddPostPulseByKey(std::string(postParam), value, seconds);
        return;
    }
    uint32_t index = 0u;
    std::string_view effect = postParam;
    if (hash != std::string_view::npos) {
        effect = postParam.substr(0, hash);
        for (const char c : postParam.substr(hash + 1u)) {
            if (c < '0' || c > '9') {
                index = 0u;
                break;
            }
            index = index * 10u + static_cast<uint32_t>(c - '0');
        }
    }
    host->AddPostPulse(std::string(effect), index, value, seconds);
}

void Follow(Entity target, Vec3 offset, float smoothSeconds) {
    if (GameHost* host = CurrentHost("Camera::Follow")) {
        host->FollowCamera(target.Raw(), offset, smoothSeconds);
    }
}

Vec3 Forward() {
    GameHost* host = CurrentHost("Camera::Forward");
    World* world = host != nullptr ? host->GetWorld() : nullptr;
    GameProjectCameraPose pose{};
    if (world == nullptr || !PROJECT::MakeGameWorldView(*world).GetCamera().GetRenderedPose(pose)) {
        return Vec3::Forward();
    }
    return Vec3{pose.target.x - pose.eye.x, pose.target.y - pose.eye.y, pose.target.z - pose.eye.z}.Normalized();
}

} // namespace Camera

} // namespace HIKARI

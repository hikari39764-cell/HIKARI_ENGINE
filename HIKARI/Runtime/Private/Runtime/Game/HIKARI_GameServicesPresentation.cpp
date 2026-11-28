// ゲーム層のサービス：Anim（動画）/ Audio（音、GUID で鳴らす、音楽の切り替え）/ Ui（立即式の文字・絵・帯・釦）。
// 引擎の部品・資産のヘッダーは HIKARI/Game.h（GameHost.h が読む）より先に読む（項目表 JSONFIELDS と名前がぶつかる）。
#include "Assets/HIKARI_AssetDatabase.h"
#include "Assets/HIKARI_AssetRecord.h"
#include "Scene/Ui/HIKARI_GameUiPresentationService.h"

#include "Runtime/Game/HIKARI_GameHost.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>

#include "Core/HIKARI_Logger.h"
#include "HIKARI/Project/ActionViews.h"
#include "HIKARI/Project/AudioView.h"
#include "HIKARI/Project/CameraViewSnapshot.h"
#include "HIKARI/Project/UiTypes.h"
#include "Runtime/Project/HIKARI_GameProjectBridgeAccess.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_World.h"

namespace HIKARI {
namespace {

using GAME::CurrentHost;
using GAME::GameHost;

// UI の要求に付ける出所（ゲーム層の立即式 UI）。
constexpr uint64_t kUiSource = 0x48494B4152494710ull;
constexpr float kCanvasWidth = 1920.0f;
constexpr float kCanvasHeight = 1080.0f;

WorldView ViewOf(GameHost* host) noexcept {
    World* world = host != nullptr ? host->GetWorld() : nullptr;
    return world != nullptr ? PROJECT::MakeGameWorldView(*world) : WorldView{};
}

uint64_t ObjectHandleOf(GameHost* host, Entity entity) noexcept {
    const GameObject* object = host != nullptr ? host->ResolveObject(entity.Raw()) : nullptr;
    return object != nullptr ? object->GetRuntimeHandle().ToValue() : 0u;
}

std::string_view GuidOf(const char (&guid)[40]) noexcept { return std::string_view(guid, strnlen(guid, sizeof(guid))); }

GameProjectUiColor ToUi(const Color& color) noexcept { return {color.r, color.g, color.b, color.a}; }

GAME_UI::GameUiPresentationService* UiOf(GameHost* host) noexcept {
    World* world = host != nullptr ? host->GetWorld() : nullptr;
    return world != nullptr ? world->Services().Find<GAME_UI::GameUiPresentationService>() : nullptr;
}

// 資産の場所を "Assets/" より下の形で（UI の字体・絵の道筋）。
std::string BelowAssets(const std::filesystem::path& sourcePath) {
    const std::filesystem::path relative = sourcePath.lexically_relative("Assets");
    const std::string text = relative.generic_string();
    return text.empty() || text.starts_with("..") ? std::string{} : text;
}

// Ui::SetFont の字体。無ければ項目の字体資産の最初の物（道筋の順）を一度だけ探して覚える。
const std::string& UiFontOf(GameHost& host) {
    std::string& font = host.UiFont();
    if (!font.empty() || host.GetAssetDatabase() == nullptr) {
        return font;
    }
    std::vector<const AssetRecord*> fonts = host.GetAssetDatabase()->CollectByType(AssetType::Font);
    std::sort(fonts.begin(), fonts.end(), [](const AssetRecord* lhs, const AssetRecord* rhs) {
        return lhs->sourcePath.generic_string() < rhs->sourcePath.generic_string();
    });
    for (const AssetRecord* record : fonts) {
        if (record != nullptr) {
            font = BelowAssets(record->sourcePath);
            if (!font.empty()) {
                break;
            }
        }
    }
    if (font.empty()) {
        static bool reported = false;
        if (!reported) {
            reported = true;
            HIKARI_LOG_WARN("[Game] Ui::Text has no font: call Ui::SetFont or add a font asset to the project");
        }
    }
    return font;
}

} // namespace

// ------------------------------------------------------------------------------------------------
// Anim
// ------------------------------------------------------------------------------------------------
namespace Anim {

bool Play(Entity entity, std::string_view clip, float blendSeconds, bool loop) {
    GameHost* host = CurrentHost("Anim::Play");
    const uint64_t handle = ObjectHandleOf(host, entity);
    if (handle == 0u || clip.empty()) {
        return false;
    }
    const AnimationView animation = ViewOf(host).GetAnimation();
    // 輪の片は同じ片を再生中なら頭から始め直さない（毎フレーム呼んでもよい）。一回きりの片は始め直す。
    const auto restart = static_cast<uint8_t>(loop ? 0u : 1u);
    return blendSeconds > 0.0f
               ? animation.CrossFade(handle, clip, blendSeconds, static_cast<uint8_t>(loop ? 1u : 0u), restart)
               : animation.Play(handle, clip, static_cast<uint8_t>(loop ? 1u : 0u), restart);
}

bool PlayOnce(Entity entity, std::string_view clip) {
    GameHost* host = CurrentHost("Anim::PlayOnce");
    const uint64_t handle = ObjectHandleOf(host, entity);
    return handle != 0u && !clip.empty() && ViewOf(host).GetAnimation().PlayOnce(handle, clip, 1u);
}

void SetSpeed(Entity entity, float speed) {
    GameHost* host = CurrentHost("Anim::SetSpeed");
    if (const uint64_t handle = ObjectHandleOf(host, entity); handle != 0u) {
        (void)ViewOf(host).GetAnimation().SetSpeed(handle, speed);
    }
}

bool IsPlaying(Entity entity, std::string_view clip) {
    GameHost* host = CurrentHost("Anim::IsPlaying");
    const uint64_t handle = ObjectHandleOf(host, entity);
    PROJECT::GameAnimationSample sample{};
    return handle != 0u &&
           PROJECT::SampleGameAnimation(*host->GetWorld(), RuntimeObjectHandle::FromValue(handle), sample) &&
           sample.playing && sample.clipName == clip;
}

float Progress(Entity entity) {
    GameHost* host = CurrentHost("Anim::Progress");
    const uint64_t handle = ObjectHandleOf(host, entity);
    GameProjectAnimationState state{};
    return handle != 0u && ViewOf(host).GetAnimation().GetState(handle, state) ? state.normalizedTime : 0.0f;
}

Transform Socket(Entity entity, std::string_view socket) {
    GameHost* host = CurrentHost("Anim::Socket");
    const uint64_t handle = ObjectHandleOf(host, entity);
    GameProjectTransform transform{};
    if (handle == 0u || socket.empty() ||
        !ViewOf(host).GetAnimation().GetSocketTransform(handle, socket, GameProjectAnimationSocketSpace::World,
                                                        transform)) {
        return entity.GetTransform();
    }
    Transform result{};
    result.position = {transform.position.x, transform.position.y, transform.position.z};
    result.rotation = {transform.rotation.x, transform.rotation.y, transform.rotation.z, transform.rotation.w};
    result.scale = {transform.scale.x, transform.scale.y, transform.scale.z};
    return result;
}

} // namespace Anim

// ------------------------------------------------------------------------------------------------
// Audio
// ------------------------------------------------------------------------------------------------
namespace Audio {
namespace {

GameProjectAudioSoundHandle LoadSound(GameHost* host, const Sound& sound) {
    const AssetDatabase* database = host != nullptr ? host->GetAssetDatabase() : nullptr;
    const AssetRecord* record = database != nullptr && sound.IsSet()
                                    ? database->FindByGuid(AssetGuid{std::string(GuidOf(sound.guid))})
                                    : nullptr;
    if (record == nullptr || record->type != AssetType::Audio) {
        if (host != nullptr && sound.IsSet()) {
            HIKARI_LOG_WARN("[Game] Audio: sound asset not found: " + std::string(GuidOf(sound.guid)));
        }
        return {};
    }
    return ViewOf(host).GetAudio().Load(record->sourcePath.generic_string());
}

Handle MakeHandle(GameProjectAudioPlaybackHandle playback) noexcept {
    Handle handle{};
    SdkAccess::IdOf(handle) = playback.value;
    return handle;
}

} // namespace

Handle Play(const Sound& sound, float volume) {
    GameHost* host = CurrentHost("Audio::Play");
    const GameProjectAudioSoundHandle loaded = LoadSound(host, sound);
    if (!loaded.IsValid()) {
        return {};
    }
    GameProjectAudioPlayOptions options{};
    options.bus = GameProjectAudioBus::Se;
    options.volume = (std::max)(volume, 0.0f);
    return MakeHandle(ViewOf(host).GetAudio().Play(loaded, options));
}

Handle PlayAt(const Sound& sound, Vec3 position, float volume) {
    GameHost* host = CurrentHost("Audio::PlayAt");
    const GameProjectAudioSoundHandle loaded = LoadSound(host, sound);
    if (!loaded.IsValid()) {
        return {};
    }
    GameProjectAudioPlayOptions options{};
    options.bus = GameProjectAudioBus::Se;
    options.spatial = 1u;
    options.volume = (std::max)(volume, 0.0f);
    options.source.position = {position.x, position.y, position.z};
    return MakeHandle(ViewOf(host).GetAudio().Play(loaded, options));
}

Handle PlayMusic(const Sound& sound, float fadeSeconds) {
    GameHost* host = CurrentHost("Audio::PlayMusic");
    const GameProjectAudioSoundHandle loaded = LoadSound(host, sound);
    if (!loaded.IsValid()) {
        return {};
    }
    GameProjectAudioPlayOptions options{};
    options.bus = GameProjectAudioBus::Bgm;
    options.loop = 1u;
    options.volume = fadeSeconds > 0.0f ? 0.0f : 1.0f;
    const GameProjectAudioPlaybackHandle playback = ViewOf(host).GetAudio().Play(loaded, options);
    if (!playback.IsValid()) {
        return {};
    }
    (void)host->PlayMusic(playback.value, 1.0f, fadeSeconds);
    return MakeHandle(playback);
}

void StopMusic(float fadeSeconds) {
    if (GameHost* host = CurrentHost("Audio::StopMusic")) {
        host->StopMusic(fadeSeconds);
    }
}

void SetBusVolume(std::string_view bus, float volume) {
    GameHost* host = CurrentHost("Audio::SetBusVolume");
    if (host == nullptr) {
        return;
    }
    const AudioView audio = ViewOf(host).GetAudio();
    const float clamped = std::clamp(volume, 0.0f, 1.0f);
    if (bus == "Master") {
        for (const GameProjectAudioBus each :
             {GameProjectAudioBus::Bgm, GameProjectAudioBus::Se, GameProjectAudioBus::Voice}) {
            (void)audio.SetBusVolume(each, clamped);
        }
    } else if (bus == "Music" || bus == "Bgm") {
        (void)audio.SetBusVolume(GameProjectAudioBus::Bgm, clamped);
    } else if (bus == "Sfx" || bus == "Se") {
        (void)audio.SetBusVolume(GameProjectAudioBus::Se, clamped);
    } else if (bus == "Voice") {
        (void)audio.SetBusVolume(GameProjectAudioBus::Voice, clamped);
    } else {
        HIKARI_LOG_WARN("[Game] Audio::SetBusVolume: unknown bus " + std::string(bus) +
                        " (use Master, Music, Sfx or Voice)");
    }
}

void Handle::Stop() const {
    if (GameHost* host = CurrentHost("Audio::Handle::Stop"); host != nullptr && id_ != 0u) {
        (void)ViewOf(host).GetAudio().Stop(GameProjectAudioPlaybackHandle{id_});
    }
}

void Handle::SetVolume(float volume) const {
    if (GameHost* host = CurrentHost("Audio::Handle::SetVolume"); host != nullptr && id_ != 0u) {
        (void)ViewOf(host).GetAudio().SetVolume(GameProjectAudioPlaybackHandle{id_}, (std::max)(volume, 0.0f));
    }
}

bool Handle::IsPlaying() const {
    GameHost* host = CurrentHost("Audio::Handle::IsPlaying");
    return host != nullptr && id_ != 0u && ViewOf(host).GetAudio().IsPlaying(GameProjectAudioPlaybackHandle{id_});
}

} // namespace Audio

// ------------------------------------------------------------------------------------------------
// Ui（1920x1080 の論理ピクセル）
// ------------------------------------------------------------------------------------------------
namespace Ui {
namespace {

void AlignmentOf(Align align, float& pivotX, float& pivotY, GameProjectUiTextAlign& horizontal,
                 GameProjectUiVerticalAlign& vertical) noexcept {
    const int column = static_cast<int>(align) % 3;
    const int row = static_cast<int>(align) / 3;
    pivotX = column == 0 ? 0.0f : (column == 1 ? 0.5f : 1.0f);
    pivotY = row == 0 ? 0.0f : (row == 1 ? 0.5f : 1.0f);
    horizontal = column == 0 ? GameProjectUiTextAlign::Left
                             : (column == 1 ? GameProjectUiTextAlign::Center : GameProjectUiTextAlign::Right);
    vertical = row == 0 ? GameProjectUiVerticalAlign::Top
                        : (row == 1 ? GameProjectUiVerticalAlign::Center : GameProjectUiVerticalAlign::Bottom);
}

bool SubmitSprite(GameHost* host, std::string_view guid, float x, float y, float w, float h, Color tint) {
    GAME_UI::GameUiPresentationService* ui = UiOf(host);
    if (ui == nullptr || guid.empty() || !(w > 0.0f) || !(h > 0.0f)) {
        return false;
    }
    GameProjectUiSpriteRequest request{};
    request.sourceId = kUiSource;
    request.order = static_cast<int32_t>(host->NextUiOrder());
    request.referenceWidth = kCanvasWidth;
    request.referenceHeight = kCanvasHeight;
    request.x = x;
    request.y = y;
    request.width = w;
    request.height = h;
    request.tint = ToUi(tint);
    return ui->SubmitSpriteAsset(guid, request);
}

} // namespace

bool Text(std::string_view text, float x, float y, float size, Color color, Align align) {
    GameHost* host = CurrentHost("Ui::Text");
    GAME_UI::GameUiPresentationService* ui = UiOf(host);
    if (ui == nullptr || text.empty() || !(size > 0.0f)) {
        return false;
    }
    const std::string& font = UiFontOf(*host);
    if (font.empty()) {
        return false;
    }
    GameProjectUiTextRequest request{};
    request.sourceId = kUiSource;
    request.order = static_cast<int32_t>(host->NextUiOrder());
    request.referenceWidth = kCanvasWidth;
    request.referenceHeight = kCanvasHeight;
    request.x = x;
    request.y = y;
    request.maxWidth = kCanvasWidth;
    request.maxHeight = kCanvasHeight;
    request.pixelHeight = size;
    request.textColor = ToUi(color);
    request.wrap = GameProjectUiTextWrap::None;
    float anchorX = 0.0f;
    float anchorY = 0.0f;
    AlignmentOf(align, anchorX, anchorY, request.horizontalAlign, request.verticalAlign);
    // 文字の枠は左上が基準（pivot は回転の中心にしか効かない）。(x, y) が枠のどこに当たるかは、枠を全体の大きさ分ずらして表す：
    // 中央揃えなら (x, y) が文字の中央、下揃えなら下の縁になる（ずらさないと、枠の左上が (x, y) に来て、中央・下・右が画面の外へ出る）。
    request.x = x - anchorX * request.maxWidth;
    request.y = y - anchorY * request.maxHeight;
    return ui->SubmitText(font, text, request);
}

bool Image(const Texture& texture, float x, float y, float w, float h, Color tint) {
    GameHost* host = CurrentHost("Ui::Image");
    return host != nullptr && texture.IsSet() && SubmitSprite(host, GuidOf(texture.guid), x, y, w, h, tint);
}

bool Bar(const Texture& image, float x, float y, float w, float h, float fill01, Color fill, Color back) {
    GameHost* host = CurrentHost("Ui::Bar");
    if (host == nullptr || !image.IsSet()) {
        return false;
    }
    const float amount = std::isfinite(fill01) ? std::clamp(fill01, 0.0f, 1.0f) : 0.0f;
    const bool backDrawn = SubmitSprite(host, GuidOf(image.guid), x, y, w, h, back);
    return amount <= 0.0f ? backDrawn : SubmitSprite(host, GuidOf(image.guid), x, y, w * amount, h, fill) && backDrawn;
}

bool WorldToScreen(Vec3 world, float& x, float& y) {
    x = 0.0f;
    y = 0.0f;
    GameHost* host = CurrentHost("Ui::WorldToScreen");
    if (host == nullptr) {
        return false;
    }
    GameProjectCameraViewSnapshot snapshot{};
    if (!ViewOf(host).GetCamera().TryGetViewSnapshot(snapshot)) {
        return false;
    }
    GameProjectWorldToScreenResult projected{};
    if (!ProjectWorldToScreen(snapshot, GameProjectFloat3{world.x, world.y, world.z},
                              GameProjectScreenCoordinateSpace::UiLogicalPixels, projected)) {
        return false;
    }
    GameProjectUiCanvasFit fit{};
    if (!ResolveGameProjectUiCanvasFit(snapshot.uiLogicalWidth, snapshot.uiLogicalHeight, kCanvasWidth, kCanvasHeight,
                                       fit) ||
        !ProjectGameUiScreenPointToCanvas(fit, projected.x, projected.y, x, y)) {
        return false;
    }
    return (projected.flags & GameProjectWorldToScreenFlags(GameProjectWorldToScreenFlag::InFront)) != 0u;
}

bool TextAt(Entity entity, Vec3 offset, std::string_view text, float size, Color color) {
    float x = 0.0f;
    float y = 0.0f;
    return entity.IsAlive() && WorldToScreen(entity.Position() + offset, x, y) &&
           Text(text, x, y, size, color, Align::Bottom);
}

bool Button(std::string_view text, float x, float y, float w, float h) {
    GameHost* host = CurrentHost("Ui::Button");
    if (host == nullptr) {
        return false;
    }
    (void)Text(text, x + w * 0.5f, y + h * 0.5f, (std::min)(h * 0.6f, 48.0f), Color{}, Align::Center);
    GameProjectPointerState pointer{};
    if (!ViewOf(host).GetInput().GetPointerState(pointer) || pointer.valid == 0u) {
        (void)host->PointerPressedThisFrame(false);
        return false;
    }
    const bool pressed = host->PointerPressedThisFrame(pointer.primaryDown != 0u);
    GameProjectUiCanvasFit fit{};
    float canvasX = 0.0f;
    float canvasY = 0.0f;
    if (!pressed ||
        !ResolveGameProjectUiCanvasFit(pointer.logicalWidth, pointer.logicalHeight, kCanvasWidth, kCanvasHeight, fit) ||
        !ProjectGameUiScreenPointToCanvas(fit, pointer.x, pointer.y, canvasX, canvasY)) {
        return false;
    }
    return canvasX >= x && canvasX <= x + w && canvasY >= y && canvasY <= y + h;
}

void SetFont(std::string_view fontPathBelowAssets) {
    if (GameHost* host = CurrentHost("Ui::SetFont")) {
        host->UiFont().assign(fontPathBelowAssets.data(), fontPathBelowAssets.size());
    }
}

} // namespace Ui

} // namespace HIKARI

namespace HIKARI::GAME {

bool GameHost::PointerPressedThisFrame(bool down) noexcept {
    // 一フレームに一度だけ、前のフレームの押し具合と比べる（釦が幾つあっても同じ答え）。
    if (pointerFrame_ != frame_.frameIndex) {
        pointerFrame_ = frame_.frameIndex;
        pointerPressed_ = down && !pointerWasDown_;
        pointerWasDown_ = down;
    }
    return pointerPressed_;
}

} // namespace HIKARI::GAME

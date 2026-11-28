// ゲーム層の Debug::Line / Sphere / Box / Text：呼ばれた時に覚え（持続の計時はここが持つ。物体や部品が消えても残り、時間で消える）、
// 線・球・箱は描画の始めに引擎のデバッグ線の列（編集器の補助線と同じ RENDERER3D::DEBUG）へ出し、文字はフレーム末に
// 画面の位置へ写して Ui の文字として出す。新しい描画の道は作らない。
// 引擎のヘッダーは HIKARI/Game.h（GameHost.h が読む）より先に読む（項目表 JSONFIELDS と名前がぶつかる）。
#include "Render3D/Debug/HIKARI_Renderer3D_Debug.h"

#include "Runtime/Game/HIKARI_GameHost.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

#include "Core/HIKARI_Logger.h"

namespace HIKARI {
namespace {

using GAME::CurrentHost;
using GAME::DebugDrawItem;
using GAME::GameHost;

[[maybe_unused]] constexpr size_t kMaxTextBytes = 256u; // 出荷版では Add が空操作なので使わない
constexpr float kTextPixels = 20.0f;

[[maybe_unused]] bool IsFinite(Vec3 value) noexcept {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

MATH::Vec3 ToMath(Vec3 value) noexcept { return {value.x, value.y, value.z}; }

uint32_t ToRgba(const Color& color) noexcept {
    return RENDERER3D::DEBUG::EncodeRgba(MATH::Vec4{color.r, color.g, color.b, color.a});
}

void Add(const char* service, DebugDrawItem::Kind kind, Vec3 a, Vec3 b, float radius, const Color& color, float seconds,
         std::string_view text = {}) {
#if defined(HIKARI_SHIPPING)
    // 出荷版は何も覚えず、何も確保しない（描く側の SubmitDebug* は空の列を見るだけ）。
    (void)service;
    (void)kind;
    (void)a;
    (void)b;
    (void)radius;
    (void)color;
    (void)seconds;
    (void)text;
#else
    GameHost* host = CurrentHost(service);
    if (host == nullptr || !IsFinite(a) || !IsFinite(b) || !std::isfinite(radius)) {
        return;
    }
    DebugDrawItem item{};
    item.kind = kind;
    item.a = a;
    item.b = b;
    item.radius = radius;
    item.color = color;
    item.remaining = std::isfinite(seconds) && seconds > 0.0f ? seconds : 0.0f;
    item.text.assign(text.substr(0u, kMaxTextBytes));
    host->AddDebugDraw(std::move(item));
#endif
}

} // namespace

namespace Debug {

void Line(Vec3 a, Vec3 b, Color c, float seconds) {
    Add("Debug::Line", DebugDrawItem::Kind::Line, a, b, 0.0f, c, seconds);
}

void Sphere(Vec3 center, float radius, Color c, float seconds) {
    Add("Debug::Sphere", DebugDrawItem::Kind::Sphere, center, {}, radius, c, seconds);
}

void Box(Vec3 center, Vec3 halfExtents, Color c, float seconds) {
    Add("Debug::Box", DebugDrawItem::Kind::Box, center, halfExtents, 0.0f, c, seconds);
}

void Text(Vec3 position, std::string_view text, Color c, float seconds) {
    if (!text.empty()) {
        Add("Debug::Text", DebugDrawItem::Kind::Text, position, {}, 0.0f, c, seconds, text);
    }
}

} // namespace Debug
} // namespace HIKARI

namespace HIKARI::GAME {

void GameHost::AddDebugDraw(DebugDrawItem item) {
    if (debugDraw_.size() >= kMaxDebugDrawItems) {
        if (!debugDrawFullReported_) {
            debugDrawFullReported_ = true;
            HIKARI_LOG_WARN("[Game] Debug::Line/Sphere/Box/Text: more than " + std::to_string(kMaxDebugDrawItems) +
                            " items are alive; the extra ones are dropped (shorten the seconds or draw less)");
        }
        return;
    }
    debugDraw_.push_back(std::move(item));
}

void GameHost::ClearDebugDraw() noexcept {
    debugDraw_.clear();
    debugDrawFullReported_ = false;
}

void GameHost::AgeDebugDraw(float unscaledDt) noexcept {
    if (debugDraw_.empty()) {
        return;
    }
    const float dt = std::isfinite(unscaledDt) && unscaledDt > 0.0f ? unscaledDt : 0.0f;
    std::erase_if(debugDraw_, [dt](DebugDrawItem& item) {
        if (!item.drawn) {
            return false; // 一度も描いていない物は、描くまで残す
        }
        item.remaining -= dt;
        return item.remaining <= 0.0f;
    });
}

void GameHost::SubmitDebugStrokes() {
    // 編集器の補助線と同じ「手前に透ける」線（ゲームの物体に隠れて見えなくならない）。
    constexpr auto kDepthMode = RENDERER3D::DEBUG::DebugDepthMode::XRay;
    for (DebugDrawItem& item : debugDraw_) {
        const uint32_t rgba = ToRgba(item.color);
        switch (item.kind) {
        case DebugDrawItem::Kind::Line: {
            RENDERER3D::DEBUG::Stroke3D stroke{};
            stroke.from = ToMath(item.a);
            stroke.to = ToMath(item.b);
            stroke.rgba = rgba;
            stroke.depthMode = kDepthMode;
            RENDERER3D::DEBUG::SubmitStroke3D(stroke);
            break;
        }
        case DebugDrawItem::Kind::Sphere: {
            RENDERER3D::DEBUG::WireSphere3D sphere{};
            sphere.center = ToMath(item.a);
            sphere.radius = (std::max)(item.radius, 0.0f);
            sphere.rgba = rgba;
            sphere.depthMode = kDepthMode;
            RENDERER3D::DEBUG::SubmitWireSphere3D(sphere);
            break;
        }
        case DebugDrawItem::Kind::Box: {
            RENDERER3D::DEBUG::Box3D box{};
            box.transform.position = ToMath(item.a);
            box.size = ToMath(item.b * 2.0f);
            box.outlineRgba = rgba;
            box.fillRgba = 0u;
            box.depthMode = kDepthMode;
            RENDERER3D::DEBUG::SubmitBox3D(box);
            break;
        }
        case DebugDrawItem::Kind::Text: continue; // 文字は SubmitDebugTexts
        }
        item.drawn = true;
    }
}

void GameHost::SubmitDebugTexts() {
    const bool hasText = std::any_of(debugDraw_.begin(), debugDraw_.end(),
                                     [](const DebugDrawItem& item) { return item.kind == DebugDrawItem::Kind::Text; });
    if (!hasText) {
        return;
    }
    // Ui の自由関数は呼び出しの場から世界を引く：回呼の外（フレームの段）なので場を立てる。
    const GameCallScope scope{this, nullptr, nullptr, "DebugDraw"};
    GameCallScopeGuard guard(scope);
    for (DebugDrawItem& item : debugDraw_) {
        if (item.kind != DebugDrawItem::Kind::Text) {
            continue;
        }
        item.drawn = true;
        float x = 0.0f;
        float y = 0.0f;
        if (Ui::WorldToScreen(item.a, x, y)) {
            (void)Ui::Text(item.text, x, y, kTextPixels, item.color, Ui::Align::Bottom);
        }
    }
}

} // namespace HIKARI::GAME

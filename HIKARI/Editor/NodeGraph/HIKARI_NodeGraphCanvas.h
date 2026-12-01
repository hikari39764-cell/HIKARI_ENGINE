#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "Core/Math/HIKARI_Math3D.h"

namespace HIKARI::EDITOR {

struct NodeGraphCanvasState {
    MATH::Vec2 pan{20.0f, 20.0f};
    float zoom = 1.0f;
};

// これより動かさずに離したら、拖動ではなくクリック（画面の画素）。
inline constexpr float kNodeGraphClickSlop = 4.0f;

// 図（または画面）の座標の矩形。
struct NodeGraphRect {
    MATH::Vec2 minimum{};
    MATH::Vec2 maximum{};
};

// 節・分組などの置き場所と大きさ（図の座標）。
struct NodeGraphItemBounds {
    MATH::Vec2 position{};
    MATH::Vec2 size{};
};

// 枠選択の合成：置き換え、追加、外す。
enum class NodeGraphSelectMode : uint8_t {
    Replace,
    Add,
    Remove,
};

enum class NodeGraphAlign : uint8_t {
    Left,
    Right,
    Top,
    Bottom,
    CenterHorizontal,
    CenterVertical,
};

enum class NodeGraphDistribute : uint8_t {
    Horizontal,
    Vertical,
};

// 右・中ボタンの視点移動。動かさずに離したら（クリック）呼び手が献立を開く。
struct NodeGraphPanGesture {
    int button = -1;
    float distance = 0.0f;
    bool Active() const noexcept { return button >= 0; }
};

// Shared coordinate and interaction policy for Editor node canvases.
// Domain editors own their nodes, pins and commands; this layer owns the
// canvas navigation math and node placement behavior.
class NodeGraphCanvas final {
public:
    static void ZoomAt(NodeGraphCanvasState& state, const MATH::Vec2& pointerScreen, const MATH::Vec2& canvasOrigin,
                       float wheelDelta, float minimumZoom = 0.35f, float maximumZoom = 2.5f) noexcept;
    static void Pan(NodeGraphCanvasState& state, const MATH::Vec2& screenDelta) noexcept;
    static MATH::Vec2 CanvasToScreen(const NodeGraphCanvasState& state, const MATH::Vec2& canvasOrigin,
                                     const MATH::Vec2& canvasPosition) noexcept;
    static MATH::Vec2 ScreenToCanvas(const NodeGraphCanvasState& state, const MATH::Vec2& canvasOrigin,
                                     const MATH::Vec2& screenPosition) noexcept;
    static void MoveNode(const NodeGraphCanvasState& state, MATH::Vec2& nodePosition,
                         const MATH::Vec2& screenDelta) noexcept;
    static void FrameBounds(NodeGraphCanvasState& state, const MATH::Vec2& viewportSize, const MATH::Vec2& minimum,
                            const MATH::Vec2& maximum, float padding = 80.0f, float minimumZoom = 0.35f,
                            float maximumZoom = 2.5f) noexcept;

    static bool HitRect(const MATH::Vec2& pointer, const MATH::Vec2& minimum, const MATH::Vec2& maximum,
                        float padding = 0.0f) noexcept;

    static bool HitPoint(const MATH::Vec2& pointer, const MATH::Vec2& target, float radius) noexcept;

    static bool HitBezierCubic(const MATH::Vec2& pointer, const MATH::Vec2& start, const MATH::Vec2& controlA,
                               const MATH::Vec2& controlB, const MATH::Vec2& end, float tolerance,
                               uint32_t segmentCount = 24u) noexcept;

    // ---- 矩形・枠選択 ----
    // 二つの角から、向きを問わない矩形を作る。
    static NodeGraphRect MakeRect(const MATH::Vec2& cornerA, const MATH::Vec2& cornerB) noexcept;
    // 縁が接するだけは重ならない（面積が正の時だけ true）。
    static bool RectsOverlap(const NodeGraphRect& lhs, const NodeGraphRect& rhs) noexcept;
    static float OverlapArea(const NodeGraphRect& lhs, const NodeGraphRect& rhs) noexcept;
    // 枠に触れている（縁が接していても true）。枠選択の判定。
    static bool RectTouches(const NodeGraphRect& box, const NodeGraphRect& item) noexcept;
    // Ctrl / Shift は追加、Alt は外す。
    static NodeGraphSelectMode SelectModeFromModifiers(bool ctrl, bool shift, bool alt) noexcept;

    // ---- 整列・等間隔 ----
    // 並べ直した後の置き位置（items と同じ並び）。items が二つ未満なら元のまま。
    static std::vector<MATH::Vec2> AlignItems(std::span<const NodeGraphItemBounds> items, NodeGraphAlign mode) noexcept;
    // 両端を固定して、間の隙間を等しくする。三つ未満なら元のまま。
    static std::vector<MATH::Vec2> DistributeItems(std::span<const NodeGraphItemBounds> items,
                                                   NodeGraphDistribute mode) noexcept;

    // ---- 視点移動（右・中ボタン） ----
    static void BeginPan(NodeGraphPanGesture& gesture, int button) noexcept;
    static void AdvancePan(NodeGraphCanvasState& state, NodeGraphPanGesture& gesture,
                           const MATH::Vec2& screenDelta) noexcept;
    // 終えて、クリック（ほとんど動かさずに離した）なら true。
    static bool EndPan(NodeGraphPanGesture& gesture) noexcept;
};

} // namespace HIKARI::EDITOR

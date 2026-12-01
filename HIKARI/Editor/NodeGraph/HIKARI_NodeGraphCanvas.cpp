#include "Editor/NodeGraph/HIKARI_NodeGraphCanvas.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace HIKARI::EDITOR {

void NodeGraphCanvas::ZoomAt(NodeGraphCanvasState& state, const MATH::Vec2& pointerScreen,
                             const MATH::Vec2& canvasOrigin, float wheelDelta, float minimumZoom,
                             float maximumZoom) noexcept {
    if (wheelDelta == 0.0f) {
        return;
    }
    const float oldZoom = state.zoom;
    const float newZoom = std::clamp(oldZoom * std::pow(1.12f, wheelDelta), minimumZoom, maximumZoom);
    const MATH::Vec2 world{(pointerScreen.x - canvasOrigin.x - state.pan.x) / oldZoom,
                           (pointerScreen.y - canvasOrigin.y - state.pan.y) / oldZoom};
    state.zoom = newZoom;
    state.pan = {pointerScreen.x - canvasOrigin.x - world.x * newZoom,
                 pointerScreen.y - canvasOrigin.y - world.y * newZoom};
}

void NodeGraphCanvas::Pan(NodeGraphCanvasState& state, const MATH::Vec2& screenDelta) noexcept {
    state.pan.x += screenDelta.x;
    state.pan.y += screenDelta.y;
}

MATH::Vec2 NodeGraphCanvas::CanvasToScreen(const NodeGraphCanvasState& state, const MATH::Vec2& canvasOrigin,
                                           const MATH::Vec2& canvasPosition) noexcept {
    return {canvasOrigin.x + state.pan.x + canvasPosition.x * state.zoom,
            canvasOrigin.y + state.pan.y + canvasPosition.y * state.zoom};
}

MATH::Vec2 NodeGraphCanvas::ScreenToCanvas(const NodeGraphCanvasState& state, const MATH::Vec2& canvasOrigin,
                                           const MATH::Vec2& screenPosition) noexcept {
    return {(screenPosition.x - canvasOrigin.x - state.pan.x) / state.zoom,
            (screenPosition.y - canvasOrigin.y - state.pan.y) / state.zoom};
}

void NodeGraphCanvas::MoveNode(const NodeGraphCanvasState& state, MATH::Vec2& nodePosition,
                               const MATH::Vec2& screenDelta) noexcept {
    nodePosition.x += screenDelta.x / state.zoom;
    nodePosition.y += screenDelta.y / state.zoom;
}

void NodeGraphCanvas::FrameBounds(NodeGraphCanvasState& state, const MATH::Vec2& viewportSize,
                                  const MATH::Vec2& minimum, const MATH::Vec2& maximum, float padding,
                                  float minimumZoom, float maximumZoom) noexcept {
    const float width = (std::max)(maximum.x - minimum.x, 1.0f);
    const float height = (std::max)(maximum.y - minimum.y, 1.0f);
    state.zoom = std::clamp((std::min)((viewportSize.x - padding) / width, (viewportSize.y - padding) / height),
                            minimumZoom, maximumZoom);
    state.pan = {(viewportSize.x - width * state.zoom) * 0.5f - minimum.x * state.zoom,
                 (viewportSize.y - height * state.zoom) * 0.5f - minimum.y * state.zoom};
}

bool NodeGraphCanvas::HitRect(const MATH::Vec2& pointer, const MATH::Vec2& minimum, const MATH::Vec2& maximum,
                              float padding) noexcept {
    return pointer.x >= minimum.x - padding && pointer.x <= maximum.x + padding && pointer.y >= minimum.y - padding &&
           pointer.y <= maximum.y + padding;
}

bool NodeGraphCanvas::HitPoint(const MATH::Vec2& pointer, const MATH::Vec2& target, float radius) noexcept {
    const float dx = pointer.x - target.x;
    const float dy = pointer.y - target.y;
    return dx * dx + dy * dy <= radius * radius;
}

bool NodeGraphCanvas::HitBezierCubic(const MATH::Vec2& pointer, const MATH::Vec2& start, const MATH::Vec2& controlA,
                                     const MATH::Vec2& controlB, const MATH::Vec2& end, float tolerance,
                                     uint32_t segmentCount) noexcept {
    if (tolerance < 0.0f || segmentCount == 0u) {
        return false;
    }

    const auto evaluate = [&](float t) noexcept {
        const float oneMinusT = 1.0f - t;
        const float a = oneMinusT * oneMinusT * oneMinusT;
        const float b = 3.0f * oneMinusT * oneMinusT * t;
        const float c = 3.0f * oneMinusT * t * t;
        const float d = t * t * t;
        return MATH::Vec2{start.x * a + controlA.x * b + controlB.x * c + end.x * d,
                          start.y * a + controlA.y * b + controlB.y * c + end.y * d};
    };
    const auto distanceToSegmentSquared = [](const MATH::Vec2& point, const MATH::Vec2& lineStart,
                                             const MATH::Vec2& lineEnd) noexcept {
        const float dx = lineEnd.x - lineStart.x;
        const float dy = lineEnd.y - lineStart.y;
        const float lengthSquared = dx * dx + dy * dy;
        float t = 0.0f;
        if (lengthSquared > 0.000001f) {
            t = std::clamp(((point.x - lineStart.x) * dx + (point.y - lineStart.y) * dy) / lengthSquared, 0.0f, 1.0f);
        }
        const float closestX = lineStart.x + dx * t;
        const float closestY = lineStart.y + dy * t;
        const float offsetX = point.x - closestX;
        const float offsetY = point.y - closestY;
        return offsetX * offsetX + offsetY * offsetY;
    };

    const float toleranceSquared = tolerance * tolerance;
    MATH::Vec2 previous = start;
    for (uint32_t segment = 1u; segment <= segmentCount; ++segment) {
        const MATH::Vec2 current = evaluate(static_cast<float>(segment) / static_cast<float>(segmentCount));
        if (distanceToSegmentSquared(pointer, previous, current) <= toleranceSquared) {
            return true;
        }
        previous = current;
    }
    return false;
}

NodeGraphRect NodeGraphCanvas::MakeRect(const MATH::Vec2& cornerA, const MATH::Vec2& cornerB) noexcept {
    return {{(std::min)(cornerA.x, cornerB.x), (std::min)(cornerA.y, cornerB.y)},
            {(std::max)(cornerA.x, cornerB.x), (std::max)(cornerA.y, cornerB.y)}};
}

float NodeGraphCanvas::OverlapArea(const NodeGraphRect& lhs, const NodeGraphRect& rhs) noexcept {
    const float width = (std::min)(lhs.maximum.x, rhs.maximum.x) - (std::max)(lhs.minimum.x, rhs.minimum.x);
    const float height = (std::min)(lhs.maximum.y, rhs.maximum.y) - (std::max)(lhs.minimum.y, rhs.minimum.y);
    return width > 0.0f && height > 0.0f ? width * height : 0.0f;
}

bool NodeGraphCanvas::RectsOverlap(const NodeGraphRect& lhs, const NodeGraphRect& rhs) noexcept {
    return OverlapArea(lhs, rhs) > 0.0f;
}

bool NodeGraphCanvas::RectTouches(const NodeGraphRect& box, const NodeGraphRect& item) noexcept {
    return item.minimum.x <= box.maximum.x && item.maximum.x >= box.minimum.x && item.minimum.y <= box.maximum.y &&
           item.maximum.y >= box.minimum.y;
}

NodeGraphSelectMode NodeGraphCanvas::SelectModeFromModifiers(bool ctrl, bool shift, bool alt) noexcept {
    if (alt) {
        return NodeGraphSelectMode::Remove;
    }
    return ctrl || shift ? NodeGraphSelectMode::Add : NodeGraphSelectMode::Replace;
}

std::vector<MATH::Vec2> NodeGraphCanvas::AlignItems(std::span<const NodeGraphItemBounds> items,
                                                    NodeGraphAlign mode) noexcept {
    std::vector<MATH::Vec2> positions;
    positions.reserve(items.size());
    for (const NodeGraphItemBounds& item : items) {
        positions.push_back(item.position);
    }
    if (items.size() < 2u) {
        return positions;
    }
    float left = items.front().position.x, top = items.front().position.y;
    float right = left + items.front().size.x, bottom = top + items.front().size.y;
    for (const NodeGraphItemBounds& item : items) {
        left = (std::min)(left, item.position.x);
        top = (std::min)(top, item.position.y);
        right = (std::max)(right, item.position.x + item.size.x);
        bottom = (std::max)(bottom, item.position.y + item.size.y);
    }
    for (size_t index = 0u; index < items.size(); ++index) {
        const NodeGraphItemBounds& item = items[index];
        switch (mode) {
        case NodeGraphAlign::Left: positions[index].x = left; break;
        case NodeGraphAlign::Right: positions[index].x = right - item.size.x; break;
        case NodeGraphAlign::Top: positions[index].y = top; break;
        case NodeGraphAlign::Bottom: positions[index].y = bottom - item.size.y; break;
        case NodeGraphAlign::CenterHorizontal: positions[index].x = (left + right - item.size.x) * 0.5f; break;
        case NodeGraphAlign::CenterVertical: positions[index].y = (top + bottom - item.size.y) * 0.5f; break;
        }
    }
    return positions;
}

std::vector<MATH::Vec2> NodeGraphCanvas::DistributeItems(std::span<const NodeGraphItemBounds> items,
                                                         NodeGraphDistribute mode) noexcept {
    std::vector<MATH::Vec2> positions;
    positions.reserve(items.size());
    for (const NodeGraphItemBounds& item : items) {
        positions.push_back(item.position);
    }
    if (items.size() < 3u) {
        return positions;
    }
    const bool horizontal = mode == NodeGraphDistribute::Horizontal;
    const auto start = [&](size_t index) { return horizontal ? items[index].position.x : items[index].position.y; };
    const auto extent = [&](size_t index) { return horizontal ? items[index].size.x : items[index].size.y; };
    std::vector<size_t> order(items.size());
    std::iota(order.begin(), order.end(), size_t{0u});
    std::stable_sort(order.begin(), order.end(), [&](size_t lhs, size_t rhs) { return start(lhs) < start(rhs); });
    // 一番手前の始点から、一番奥の終点までに、間の隙間を等しく割り振る。
    const float first = start(order.front());
    float last = first;
    float total = 0.0f;
    for (const size_t index : order) {
        last = (std::max)(last, start(index) + extent(index));
        total += extent(index);
    }
    const float gap = (last - first - total) / static_cast<float>(items.size() - 1u);
    float cursor = first;
    for (const size_t index : order) {
        (horizontal ? positions[index].x : positions[index].y) = cursor;
        cursor += extent(index) + gap;
    }
    return positions;
}

void NodeGraphCanvas::BeginPan(NodeGraphPanGesture& gesture, int button) noexcept {
    gesture.button = button;
    gesture.distance = 0.0f;
}

void NodeGraphCanvas::AdvancePan(NodeGraphCanvasState& state, NodeGraphPanGesture& gesture,
                                 const MATH::Vec2& screenDelta) noexcept {
    Pan(state, screenDelta);
    gesture.distance += std::fabs(screenDelta.x) + std::fabs(screenDelta.y);
}

bool NodeGraphCanvas::EndPan(NodeGraphPanGesture& gesture) noexcept {
    const bool click = gesture.distance < kNodeGraphClickSlop;
    gesture = {};
    return click;
}

} // namespace HIKARI::EDITOR

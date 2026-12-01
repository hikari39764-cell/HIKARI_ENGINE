#include "Editor/Workspaces/ModelMaterial/HIKARI_ModelMaterialGraphUi.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "imgui.h"

namespace HIKARI::EDITOR::MATERIAL_GRAPH_UI {

NodeCollapseControlResult DrawNodeCollapseControl(const MATH::Vec2& topRight, float screenScale, bool collapsed) {
    const float controlSize = (std::max)(10.0f, 20.0f * screenScale);
    const ImVec2 minimum{topRight.x - controlSize - 4.0f,
                         topRight.y + ((kHeaderHeight * screenScale - controlSize) * 0.5f)};
    ImGui::SetCursorScreenPos(minimum);
    const bool toggled = ImGui::InvisibleButton("##CollapseNode", {controlSize, controlSize});
    const bool hovered = ImGui::IsItemHovered();
    const ImU32 color = hovered ? IM_COL32(255, 255, 255, 255) : IM_COL32(225, 232, 240, 230);
    const ImVec2 center{minimum.x + controlSize * 0.5f, minimum.y + controlSize * 0.5f};
    const float arrow = (std::max)(2.5f, 4.0f * screenScale);
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    if (collapsed) {
        drawList->AddTriangleFilled({center.x - arrow * 0.5f, center.y - arrow},
                                    {center.x - arrow * 0.5f, center.y + arrow}, {center.x + arrow, center.y}, color);
    } else {
        drawList->AddTriangleFilled({center.x - arrow, center.y - arrow * 0.5f},
                                    {center.x + arrow, center.y - arrow * 0.5f}, {center.x, center.y + arrow}, color);
    }
    return {toggled, hovered || ImGui::IsItemActive()};
}

void DrawPendingLink(const MATH::Vec2& start, const MATH::Vec2& end, float zoom, uint32_t color) {
    const float tangent = (std::max)(60.0f * zoom, std::abs(end.x - start.x) * 0.45f);
    ImGui::GetWindowDrawList()->AddBezierCubic({start.x, start.y}, {start.x + tangent, start.y},
                                               {end.x - tangent, end.y}, {end.x, end.y}, color, 2.5f);
}

std::vector<MaterialGraphGroupRect> LayoutMaterialGraphGroups(
    const MaterialGraphData& graph, const std::unordered_map<std::string, ImVec4>& screenBounds, float zoom) {
    constexpr float kGroupPadding = 18.0f;
    constexpr float kGroupTitleHeight = 26.0f;
    std::vector<MaterialGraphGroupRect> rects;
    for (size_t index = 0u; index < graph.groups.size(); ++index) {
        float minX = (std::numeric_limits<float>::max)();
        float minY = (std::numeric_limits<float>::max)();
        float maxX = -(std::numeric_limits<float>::max)();
        float maxY = -(std::numeric_limits<float>::max)();
        bool hasMembers = false;
        for (const std::string& nodeId : graph.groups[index].nodeIds) {
            const auto found = screenBounds.find(nodeId);
            if (found == screenBounds.end()) {
                continue;
            }
            minX = (std::min)(minX, found->second.x);
            minY = (std::min)(minY, found->second.y);
            maxX = (std::max)(maxX, found->second.z);
            maxY = (std::max)(maxY, found->second.w);
            hasMembers = true;
        }
        if (!hasMembers) {
            continue;
        }
        MaterialGraphGroupRect rect{};
        rect.index = index;
        rect.minimum = {minX - kGroupPadding * zoom, minY - (kGroupTitleHeight + 6.0f) * zoom};
        rect.maximum = {maxX + kGroupPadding * zoom, maxY + kGroupPadding * zoom};
        rect.titleBottom = rect.minimum.y + kGroupTitleHeight * zoom;
        rects.push_back(rect);
    }
    return rects;
}

void DrawMaterialGraphGroups(ImDrawList* drawList, const MaterialGraphData& graph,
                             const std::vector<MaterialGraphGroupRect>& rects, float zoom,
                             std::string_view renamingGroupId) {
    for (const MaterialGraphGroupRect& rect : rects) {
        const MaterialGraphGroupData& group = graph.groups[rect.index];
        const uint32_t fill = IM_COL32((group.color >> 16u) & 0xffu, (group.color >> 8u) & 0xffu, group.color & 0xffu,
                                       (group.color >> 24u) & 0xffu);
        drawList->AddRectFilled(rect.minimum, rect.maximum, fill, 8.0f * zoom);
        drawList->AddRect(rect.minimum, rect.maximum, IM_COL32(190, 205, 220, 200), 8.0f * zoom);
        // 拡縮に合わせた字の大きさ。小さすぎる字は読めないので描かない。タイトル帯の外へははみ出させない。
        const float fontSize = ImGui::GetFontSize() * zoom;
        if (fontSize >= 6.0f && group.id != renamingGroupId) {
            const ImVec4 clip{rect.minimum.x, rect.minimum.y, rect.maximum.x, rect.titleBottom};
            drawList->AddText(ImGui::GetFont(), fontSize, {rect.minimum.x + 10.0f * zoom, rect.minimum.y + 5.0f * zoom},
                              IM_COL32(235, 242, 250, 255), group.name.c_str(), nullptr, 0.0f, &clip);
        }
    }
}

} // namespace HIKARI::EDITOR::MATERIAL_GRAPH_UI

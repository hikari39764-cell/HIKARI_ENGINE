#include "Core/Text/HIKARI_Localization.h"
#include "Editor/Workspaces/ModelMaterial/HIKARI_ModelMaterialWorkspaceController.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>
#include "Editor/Workspaces/ModelMaterial/HIKARI_ModelMaterialGraphUi.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"
#include "imgui.h"
namespace HIKARI::EDITOR {
using namespace MATERIAL_GRAPH_UI;

namespace {

// 節の画面上の位置と大きさ。枠は図の座標の geometry に拡縮を掛けただけで、詳細度では変わらない。
struct NodeLayout {
    ImVec2 position{};
    ImVec2 size{};
    NodeCardPresentation card{};
};

struct EdgeShape {
    const MaterialGraphEdgeData* edge = nullptr;
    ImVec2 start{}, controlA{}, controlB{}, end{};
    uint32_t color = 0u;
};

ImU32 Brighten(ImU32 color, float amount) {
    const ImVec4 value = ImGui::ColorConvertU32ToFloat4(color);
    const auto lift = [amount](float channel) { return channel + (1.0f - channel) * amount; };
    return ImGui::ColorConvertFloat4ToU32(ImVec4{lift(value.x), lift(value.y), lift(value.z), 1.0f});
}

ImU32 ScaleAlpha(ImU32 color, float scale) {
    const float alpha = static_cast<float>((color >> IM_COL32_A_SHIFT) & 0xffu) * scale;
    return (color & ~IM_COL32_A_MASK) | (static_cast<ImU32>(std::clamp(alpha, 0.0f, 255.0f)) << IM_COL32_A_SHIFT);
}

} // namespace

void ModelMaterialWorkspaceController::ResetGraphInteraction() noexcept {
    graphLinkDragActive_ = false;
    rewiredGraphEdgeId_.clear();
    graphDragNodeIds_.clear();
    graphDragGroupId_.clear();
    graphNodeDragStarted_ = false;
    graphPendingSelectNodeId_.clear();
    graphBoxSelecting_ = false;
    graphBoxBaseSelection_.clear();
    graphPan_ = {};
    renamingGraphGroupId_.clear();
    graphLinkCompatibility_.clear();
}

MATH::Vec2 ModelMaterialWorkspaceController::GraphCanvasCenter() const noexcept {
    return NodeGraphCanvas::ScreenToCanvas(graphCanvas_, {0.0f, 0.0f},
                                           {graphCanvasSize_.x * 0.5f, graphCanvasSize_.y * 0.5f});
}

bool ModelMaterialWorkspaceController::CanConnectDraggedLink(const MaterialGraphData& graph, const std::string& nodeId,
                                                             const std::string& pin) {
    const std::string key = MaterialPinKey(nodeId, pin);
    if (const auto known = graphLinkCompatibility_.find(key); known != graphLinkCompatibility_.end()) {
        return known->second;
    }
    // 検証は図を複製するので、拖線の間に一度だけ、しかも一フレームの件数を絞って調べる（未調査は通常表示）。
    if (graphLinkCompatBudget_ <= 0) {
        return true;
    }
    --graphLinkCompatBudget_;
    std::string reason;
    const bool compatible = CanConnectMaterialGraphPins(graph, edgeSourceNodeId_, edgeSourcePin_, nodeId, pin, reason);
    graphLinkCompatibility_.emplace(key, compatible);
    return compatible;
}

void ModelMaterialWorkspaceController::DrawGraphWindow(DocumentSceneBase& scene) {
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if (!ImGui::Begin(TEXT::LocalizeWindow("editor.ui.material.graph.d78482", "ModelMaterial/Graph").c_str(), nullptr,
                      flags)) {
        ImGui::End();
        return;
    }
    if (!authoringDocument_.HasMaterial()) {
        ImGui::TextWrapped(TEXT::Localize("editor.ui.open.or.create.a.material.to.edit.its.graph.4a7980").c_str());
        ImGui::End();
        return;
    }
    MaterialAssetData& source = authoringDocument_.EditMaterial();
    MaterialGraphData* graph = source.ActiveGraph();
    if (graph == nullptr) {
        ImGui::TextWrapped(TEXT::Localize("editor.ui.this.asset.kind.has.no.editable.node.graph.1593a8").c_str());
        ImGui::End();
        return;
    }
    std::string graphDocumentKey = authoringDocument_.GetMaterialAssetGuid().value + "|" +
                                   authoringDocument_.GetMaterialSourcePath().generic_string() + "|" +
                                   source.materialName;
    const bool graphDocumentChanged = graphCanvasDocumentKey_ != graphDocumentKey;
    if (graphDocumentChanged) {
        graphCanvasDocumentKey_ = std::move(graphDocumentKey);
        graphCanvas_ = {};
        collapsedGraphNodeIds_.clear();
        graphInlineMeasurements_.Clear();
        graphOverlappingNodeIds_.clear();
        ResetGraphInteraction();
        // 内联区の実測が揃う次のフレームで、重なりを一度だけ数える。
        graphOverlapCheckPending_ = true;
    } else if (graphOverlapCheckPending_) {
        graphOverlapCheckPending_ = false;
        graphOverlappingNodeIds_ = FindOverlappingMaterialGraphNodes(*graph, &graphInlineMeasurements_);
    }
    bool requestFrameAll = graphDocumentChanged || graphFrameRequested_;
    graphFrameRequested_ = false;
    bool requestFocusSelection = graphFocusRequested_, requestDeleteNode = false, requestDeleteEdge = false;
    graphFocusRequested_ = false;
    if (DrawMaterialGraphToolbar(scene, source, *graph, requestFrameAll, requestFocusSelection, requestDeleteNode,
                                 requestDeleteEdge)) {
        ImGui::End();
        return;
    }
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImVec2 size = ImGui::GetContentRegionAvail();
    size.x = (std::max)(size.x, 320.0f);
    size.y = (std::max)(size.y, 240.0f);
    graphCanvasSize_ = {size.x, size.y};
    const ImVec2 canvasMax{origin.x + size.x, origin.y + size.y};
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(origin, canvasMax, IM_COL32(15, 18, 23, 255));
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy(size);
    ImGuiIO& io = ImGui::GetIO();
    graphCanvas_.zoom = std::clamp(graphCanvas_.zoom, kCanvasMinimumZoom, kCanvasMaximumZoom);
    const bool mouseInsideCanvas = io.MousePos.x >= origin.x && io.MousePos.x <= canvasMax.x &&
                                   io.MousePos.y >= origin.y && io.MousePos.y <= canvasMax.y;
    // ポップアップの上や案内の帯の上では、画布の操作を始めない。
    const bool pointerOnHint = io.MousePos.x >= graphOverlapHintMin_.x && io.MousePos.x <= graphOverlapHintMax_.x &&
                               io.MousePos.y >= graphOverlapHintMin_.y && io.MousePos.y <= graphOverlapHintMax_.y;
    graphLinkCompatBudget_ = 24;
    const bool canvasHovered = mouseInsideCanvas && ImGui::IsWindowHovered();
    const bool canvasInput = canvasHovered && !pointerOnHint;
    const MATH::Vec2 canvasOrigin{origin.x, origin.y};
    if (canvasHovered && io.MouseWheel != 0.0f) {
        NodeGraphCanvas::ZoomAt(graphCanvas_, {io.MousePos.x, io.MousePos.y}, canvasOrigin, io.MouseWheel,
                                kCanvasMinimumZoom, kCanvasMaximumZoom);
    }
    // 視点移動：中ボタン、右ボタン（動かさずに離したら右クリックの献立）、Space を押しながら左ボタン。
    bool spacePanStarted = false;
    if (!graphPan_.Active() && canvasInput) {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
            NodeGraphCanvas::BeginPan(graphPan_, ImGuiMouseButton_Middle);
        } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            NodeGraphCanvas::BeginPan(graphPan_, ImGuiMouseButton_Right);
        } else if (ImGui::IsKeyDown(ImGuiKey_Space) && !io.WantTextInput &&
                   ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            NodeGraphCanvas::BeginPan(graphPan_, ImGuiMouseButton_Left);
            spacePanStarted = true;
        }
    }
    bool contextMenuRequested = false;
    if (graphPan_.Active()) {
        if (ImGui::IsMouseDown(graphPan_.button)) {
            NodeGraphCanvas::AdvancePan(graphCanvas_, graphPan_, {io.MouseDelta.x, io.MouseDelta.y});
        } else {
            const bool rightButton = graphPan_.button == ImGuiMouseButton_Right;
            contextMenuRequested = NodeGraphCanvas::EndPan(graphPan_) && rightButton;
        }
    }
    if (requestFrameAll) {
        FrameMaterialGraph(false, {size.x, size.y});
    } else if (requestFocusSelection) {
        FrameMaterialGraph(true, {size.x, size.y});
    }

    const MATH::Vec2 pointer{io.MousePos.x, io.MousePos.y};
    std::unordered_map<std::string, NodeLayout> layouts{};
    std::unordered_map<std::string, ImVec2> inputPositions{}, outputPositions{};
    std::unordered_map<std::string, const MaterialGraphNodeData*> nodeById{};
    std::vector<MaterialGraphGroupRect> groupRects{};
    std::vector<EdgeShape> edgeShapes{};
    std::string hoveredEdgeId{};
    // 節・引脚・線・分組の画面上の配置を作り直す。拖動で位置が変わったら呼び直す。
    const auto buildScene = [&]() {
        const float zoom = graphCanvas_.zoom;
        layouts.clear();
        inputPositions.clear();
        outputPositions.clear();
        nodeById.clear();
        for (const MaterialGraphNodeData& node : graph->nodes) {
            NodeLayout layout{};
            layout.card = ResolveNodeCardPresentation(*graph, node, zoom, collapsedGraphNodeIds_.contains(node.id),
                                                      &graphInlineMeasurements_);
            const NodeGeometry& geometry = layout.card.geometry;
            const MATH::Vec2 screenPosition =
                NodeGraphCanvas::CanvasToScreen(graphCanvas_, canvasOrigin, node.position);
            layout.position = {screenPosition.x, screenPosition.y};
            layout.size = {geometry.size.x * zoom, geometry.size.y * zoom};
            for (size_t index = 0u; index < geometry.inputs.size(); ++index) {
                inputPositions[MaterialPinKey(node.id, geometry.inputs[index])] = {
                    layout.position.x, layout.position.y + geometry.inputY[index] * zoom};
            }
            for (size_t index = 0u; index < geometry.outputs.size(); ++index) {
                outputPositions[MaterialPinKey(node.id, geometry.outputs[index])] = {
                    layout.position.x + layout.size.x, layout.position.y + geometry.outputY[index] * zoom};
            }
            nodeById.emplace(node.id, &node);
            layouts.emplace(node.id, std::move(layout));
        }
        std::unordered_map<std::string, ImVec4> groupScreenBounds;
        for (const auto& [id, layout] : layouts) {
            groupScreenBounds[id] = {layout.position.x, layout.position.y, layout.position.x + layout.size.x,
                                     layout.position.y + layout.size.y};
        }
        groupRects = LayoutMaterialGraphGroups(*graph, groupScreenBounds, zoom);
        edgeShapes.clear();
        hoveredEdgeId.clear();
        for (const MaterialGraphEdgeData& edge : graph->edges) {
            const auto start = outputPositions.find(MaterialPinKey(edge.sourceNodeId, edge.sourcePin));
            const auto end = inputPositions.find(MaterialPinKey(edge.targetNodeId, edge.targetPin));
            if (start == outputPositions.end() || end == inputPositions.end()) {
                continue;
            }
            EdgeShape shape{};
            shape.edge = &edge;
            shape.start = start->second;
            shape.end = end->second;
            const float tangent = (std::max)(60.0f * zoom, std::abs(end->second.x - start->second.x) * 0.45f);
            shape.controlA = {start->second.x + tangent, start->second.y};
            shape.controlB = {end->second.x - tangent, end->second.y};
            const auto sourceNode = nodeById.find(edge.sourceNodeId);
            shape.color = sourceNode != nodeById.end() ? NodePinColor(*graph, *sourceNode->second, edge.sourcePin, true)
                                                       : PinColor(edge.sourcePin);
            if (mouseInsideCanvas && NodeGraphCanvas::HitBezierCubic(
                                         pointer, {shape.start.x, shape.start.y}, {shape.controlA.x, shape.controlA.y},
                                         {shape.controlB.x, shape.controlB.y}, {shape.end.x, shape.end.y}, 8.0f)) {
                hoveredEdgeId = edge.id;
            }
            edgeShapes.push_back(shape);
        }
    };
    // 描く順と当たりの順（選んだ節を一番上に）。
    std::vector<MaterialGraphNodeData*> drawOrder{};
    const auto isSelected = [&](const std::string& id) {
        return selectedGraphNodeId_ == id || IsGraphNodeSelected(id);
    };
    const auto buildDrawOrder = [&]() {
        drawOrder.clear();
        for (MaterialGraphNodeData& node : graph->nodes) {
            if (!isSelected(node.id)) {
                drawOrder.push_back(&node);
            }
        }
        for (MaterialGraphNodeData& node : graph->nodes) {
            if (isSelected(node.id)) {
                drawOrder.push_back(&node);
            }
        }
    };
    buildScene();
    buildDrawOrder();

    struct CompletedLink {
        std::string targetNode{};
        std::string targetPin{};
    };
    std::optional<CompletedLink> completedLink{};
    struct PinHit {
        std::string nodeId{};
        std::string pin{};
    };
    const auto findPinHit = [&](bool output) -> std::optional<PinHit> {
        for (auto node = drawOrder.rbegin(); node != drawOrder.rend(); ++node) {
            const auto layout = layouts.find((*node)->id);
            if (layout == layouts.end()) {
                continue;
            }
            const NodeGeometry& geometry = layout->second.card.geometry;
            const std::vector<bool>& visible =
                output ? layout->second.card.outputVisible : layout->second.card.inputVisible;
            const auto& pins = output ? geometry.outputs : geometry.inputs;
            const float pinHitRadius = (std::max)(12.0f, 10.0f * graphCanvas_.zoom);
            const auto& positions = output ? outputPositions : inputPositions;
            for (size_t index = 0u; index < pins.size(); ++index) {
                if (!visible[index]) {
                    continue;
                }
                const auto position = positions.find(MaterialPinKey((*node)->id, pins[index]));
                if (position != positions.end() &&
                    NodeGraphCanvas::HitPoint(pointer, {position->second.x, position->second.y}, pinHitRadius)) {
                    return PinHit{(*node)->id, std::string(pins[index])};
                }
            }
        }
        return std::nullopt;
    };
    const auto findNodeHit = [&]() -> std::string {
        for (auto node = drawOrder.rbegin(); node != drawOrder.rend(); ++node) {
            const auto layout = layouts.find((*node)->id);
            if (layout == layouts.end()) {
                continue;
            }
            const ImVec2 maximum{layout->second.position.x + layout->second.size.x,
                                 layout->second.position.y + layout->second.size.y};
            if (NodeGraphCanvas::HitRect(pointer, {layout->second.position.x, layout->second.position.y},
                                         {maximum.x, maximum.y})) {
                return (*node)->id;
            }
        }
        return {};
    };
    const std::optional<PinHit> hoveredOutput = findPinHit(true);
    const std::optional<PinHit> hoveredInput = findPinHit(false);
    const std::string hoveredNodeId = findNodeHit();
    const auto hoveredLayout = layouts.find(hoveredNodeId);
    const bool pointerOverNodeControl =
        hoveredLayout != layouts.end() &&
        MATERIAL_GRAPH_UI::HitNodeAuthoringControls(
            pointer, {hoveredLayout->second.position.x, hoveredLayout->second.position.y},
            {hoveredLayout->second.position.x + hoveredLayout->second.size.x,
             hoveredLayout->second.position.y + hoveredLayout->second.size.y},
            kHeaderHeight * graphCanvas_.zoom,
            hoveredLayout->second.card.drawsInlineControls
                ? hoveredLayout->second.card.geometry.inlineBlockHeight * graphCanvas_.zoom
                : 0.0f);
    // 分組のタイトル帯（節の上でなければ）。
    int hoveredGroupRect = -1;
    if (hoveredNodeId.empty() && !hoveredOutput && !hoveredInput) {
        for (size_t index = 0u; index < groupRects.size(); ++index) {
            const MaterialGraphGroupRect& rect = groupRects[index];
            if (NodeGraphCanvas::HitRect(pointer, {rect.minimum.x, rect.minimum.y},
                                         {rect.maximum.x, rect.titleBottom})) {
                hoveredGroupRect = static_cast<int>(index);
            }
        }
    }
    const bool pointerOverNode =
        !hoveredNodeId.empty() || hoveredOutput.has_value() || hoveredInput.has_value() || hoveredGroupRect >= 0;

    const auto endBoxSelection = [&]() {
        graphBoxSelecting_ = false;
        graphBoxBaseSelection_.clear();
    };
    // 枠選択の途中でも、枠に触れる節で選択を合成して見せる（Ctrl / Shift は追加、Alt は外す）。
    const auto applyBoxSelection = [&]() {
        const MATH::Vec2 startScreen = NodeGraphCanvas::CanvasToScreen(graphCanvas_, canvasOrigin, graphBoxStart_);
        const NodeGraphRect box = NodeGraphCanvas::MakeRect(startScreen, pointer);
        std::vector<std::string> inside;
        for (const MaterialGraphNodeData& node : graph->nodes) {
            const auto layout = layouts.find(node.id);
            if (layout != layouts.end() &&
                NodeGraphCanvas::RectTouches(box, {{layout->second.position.x, layout->second.position.y},
                                                   {layout->second.position.x + layout->second.size.x,
                                                    layout->second.position.y + layout->second.size.y}})) {
                inside.push_back(node.id);
            }
        }
        std::vector<std::string> result;
        if (graphBoxMode_ == NodeGraphSelectMode::Replace) {
            result = inside;
        } else {
            result = graphBoxBaseSelection_;
            for (const std::string& id : inside) {
                const auto found = std::find(result.begin(), result.end(), id);
                if (graphBoxMode_ == NodeGraphSelectMode::Add && found == result.end()) {
                    result.push_back(id);
                } else if (graphBoxMode_ == NodeGraphSelectMode::Remove && found != result.end()) {
                    result.erase(found);
                }
            }
        }
        selectedGraphNodeIds_ = std::move(result);
        selectedGraphNodeId_ = selectedGraphNodeIds_.empty() ? std::string{} : selectedGraphNodeIds_.back();
        selectedGraphEdgeId_.clear();
    };

    if (canvasInput && !spacePanStarted && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (hoveredOutput) {
            selectedGraphNodeId_ = hoveredOutput->nodeId;
            selectedGraphEdgeId_.clear();
            edgeSourceNodeId_ = hoveredOutput->nodeId;
            edgeSourcePin_ = hoveredOutput->pin;
            edgeTargetNodeId_.clear();
            edgeTargetPin_.clear();
            rewiredGraphEdgeId_.clear();
            graphLinkDragActive_ = true;
            graphLinkCompatibility_.clear();
            graphDragNodeIds_.clear();
            graphDragGroupId_.clear();
        } else if (hoveredInput) {
            selectedGraphNodeId_ = hoveredInput->nodeId;
            graphDragNodeIds_.clear();
            graphDragGroupId_.clear();
            graphNodeDragStarted_ = false;
            const auto incoming =
                std::find_if(graph->edges.begin(), graph->edges.end(), [&](const MaterialGraphEdgeData& edge) {
                    return edge.targetNodeId == hoveredInput->nodeId && edge.targetPin == hoveredInput->pin;
                });
            if (incoming != graph->edges.end()) {
                selectedGraphEdgeId_ = incoming->id;
                edgeSourceNodeId_ = incoming->sourceNodeId;
                edgeSourcePin_ = incoming->sourcePin;
                edgeTargetNodeId_ = incoming->targetNodeId;
                edgeTargetPin_ = incoming->targetPin;
                rewiredGraphEdgeId_ = incoming->id;
                graphLinkDragActive_ = true;
                graphLinkCompatibility_.clear();
            } else {
                selectedGraphEdgeId_.clear();
                graphLinkDragActive_ = false;
                rewiredGraphEdgeId_.clear();
            }
        } else if (!hoveredNodeId.empty()) {
            const bool additive = io.KeyCtrl || io.KeyShift;
            // 選択済みの節を押した時は、他の選択を残して拖動できるようにする。動かさずに離したら単独選択。
            if (!additive && IsGraphNodeSelected(hoveredNodeId) && selectedGraphNodeIds_.size() > 1u) {
                graphPendingSelectNodeId_ = hoveredNodeId;
                selectedGraphNodeId_ = hoveredNodeId;
            } else {
                graphPendingSelectNodeId_.clear();
                SetGraphNodeSelection(hoveredNodeId, additive);
            }
            selectedGraphEdgeId_.clear();
            graphDragNodeIds_.clear();
            graphDragGroupId_.clear();
            if (!pointerOverNodeControl && IsGraphNodeSelected(hoveredNodeId)) {
                graphDragNodeIds_ = selectedGraphNodeIds_;
            }
            graphNodeDragStarted_ = false;
            graphLinkDragActive_ = false;
            rewiredGraphEdgeId_.clear();
        } else if (hoveredGroupRect >= 0) {
            const MaterialGraphGroupRect& hoveredRect = groupRects[static_cast<size_t>(hoveredGroupRect)];
            const MaterialGraphGroupData& group = graph->groups[hoveredRect.index];
            selectedGraphEdgeId_.clear();
            graphLinkDragActive_ = false;
            rewiredGraphEdgeId_.clear();
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                // タイトル帯の二度押しは名前の変更。
                renamingGraphGroupId_ = group.id;
                graphGroupRenameFocus_ = true;
                graphGroupNameBuffer_.fill('\0');
                std::copy_n(group.name.data(), (std::min)(group.name.size(), graphGroupNameBuffer_.size() - 1u),
                            graphGroupNameBuffer_.data());
            } else {
                // タイトル帯を掴むと、所属する節を全部選んで一緒に動かす。
                selectedGraphNodeIds_ = group.nodeIds;
                selectedGraphNodeId_ = selectedGraphNodeIds_.empty() ? std::string{} : selectedGraphNodeIds_.back();
                graphDragNodeIds_ = group.nodeIds;
                graphDragGroupId_ = group.id;
                graphNodeDragStarted_ = false;
            }
        } else if (!hoveredEdgeId.empty()) {
            ClearGraphNodeSelection();
            selectedGraphEdgeId_ = hoveredEdgeId;
            graphDragNodeIds_.clear();
            graphDragGroupId_.clear();
            graphNodeDragStarted_ = false;
            graphLinkDragActive_ = false;
            rewiredGraphEdgeId_.clear();
        } else {
            // 何も無い所：左ボタンの拖動で枠選択。押した時点で置き換えなら選択を空にする。
            selectedGraphEdgeId_.clear();
            graphDragNodeIds_.clear();
            graphDragGroupId_.clear();
            graphNodeDragStarted_ = false;
            graphLinkDragActive_ = false;
            rewiredGraphEdgeId_.clear();
            graphBoxSelecting_ = true;
            graphBoxStart_ = NodeGraphCanvas::ScreenToCanvas(graphCanvas_, canvasOrigin, pointer);
            graphBoxMode_ = NodeGraphCanvas::SelectModeFromModifiers(io.KeyCtrl, io.KeyShift, io.KeyAlt);
            graphBoxBaseSelection_ = selectedGraphNodeIds_;
            if (graphBoxMode_ == NodeGraphSelectMode::Replace) {
                ClearGraphNodeSelection();
                graphBoxBaseSelection_.clear();
            }
        }
    }
    if (graphBoxSelecting_) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            selectedGraphNodeIds_ = graphBoxBaseSelection_;
            selectedGraphNodeId_ = selectedGraphNodeIds_.empty() ? std::string{} : selectedGraphNodeIds_.back();
            endBoxSelection();
        } else {
            applyBoxSelection();
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                endBoxSelection();
            }
        }
    }
    // 選んだ節（または分組の全員）をまとめて動かす。一回の拖動が一つの取り消し単位。
    bool positionsMoved = false;
    if (!graphDragNodeIds_.empty() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        ImVec2 delta{0.0f, 0.0f};
        if (graphNodeDragStarted_) {
            delta = io.MouseDelta;
        } else if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, kNodeGraphClickSlop)) {
            graphNodeDragStarted_ = true;
            graphPendingSelectNodeId_.clear();
            if (!authoringDocument_.HasMaterialGesture()) {
                authoringDocument_.BeginMaterialGesture(source, "Move material graph node");
            }
            // しきい値を越えた時点で、押してからの動きをまとめて追いつかせる。
            delta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f);
        }
        if (graphNodeDragStarted_ && (delta.x != 0.0f || delta.y != 0.0f)) {
            for (const std::string& id : graphDragNodeIds_) {
                if (MaterialGraphNodeData* dragged = FindMaterialGraphNode(*graph, id)) {
                    NodeGraphCanvas::MoveNode(graphCanvas_, dragged->position, {delta.x, delta.y});
                }
            }
            for (MaterialGraphGroupData& group : graph->groups) {
                if (group.id == graphDragGroupId_) {
                    NodeGraphCanvas::MoveNode(graphCanvas_, group.position, {delta.x, delta.y});
                }
            }
            positionsMoved = true;
        }
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        if (graphLinkDragActive_ && hoveredInput) {
            completedLink = CompletedLink{hoveredInput->nodeId, hoveredInput->pin};
        }
        if (graphNodeDragStarted_ && authoringDocument_.HasMaterialGesture()) {
            authoringDocument_.EndMaterialGesture(false);
        }
        if (!graphNodeDragStarted_ && !graphPendingSelectNodeId_.empty()) {
            SetGraphNodeSelection(graphPendingSelectNodeId_, false);
        }
        graphDragNodeIds_.clear();
        graphDragGroupId_.clear();
        graphPendingSelectNodeId_.clear();
        graphNodeDragStarted_ = false;
    }
    if (positionsMoved) {
        buildScene();
    }
    buildDrawOrder();

    drawList->PushClipRect(origin, canvasMax, true);
    const float zoom = graphCanvas_.zoom;
    const float gridStep = 32.0f * zoom;
    if (gridStep >= 10.0f) {
        for (float x = std::fmod(graphCanvas_.pan.x, gridStep); x < size.x; x += gridStep) {
            drawList->AddLine({origin.x + x, origin.y}, {origin.x + x, canvasMax.y}, IM_COL32(35, 40, 48, 160));
        }
        for (float y = std::fmod(graphCanvas_.pan.y, gridStep); y < size.y; y += gridStep) {
            drawList->AddLine({origin.x, origin.y + y}, {canvasMax.x, origin.y + y}, IM_COL32(35, 40, 48, 160));
        }
    }
    DrawMaterialGraphGroups(drawList, *graph, groupRects, zoom, renamingGraphGroupId_);
    // 線：選んだ節に繋がる線は太く明るく、ポインタの下の節に繋がる線は少しだけ明るく。
    const float lineScale = std::clamp(zoom, 0.6f, 1.2f);
    for (const EdgeShape& shape : edgeShapes) {
        const MaterialGraphEdgeData& edge = *shape.edge;
        const bool edgeSelected = selectedGraphEdgeId_ == edge.id;
        const bool edgeHovered = hoveredEdgeId == edge.id;
        const bool touchesSelection = isSelected(edge.sourceNodeId) || isSelected(edge.targetNodeId);
        const bool touchesHover =
            !hoveredNodeId.empty() && (edge.sourceNodeId == hoveredNodeId || edge.targetNodeId == hoveredNodeId);
        uint32_t color = shape.color;
        float thickness = 2.25f;
        if (edgeSelected) {
            color = IM_COL32(255, 190, 78, 255);
            thickness = 3.5f;
        } else if (edgeHovered) {
            color = IM_COL32(225, 235, 242, 255);
            thickness = 3.0f;
        } else if (touchesSelection) {
            color = Brighten(shape.color, 0.45f);
            thickness = 3.5f;
        } else if (touchesHover) {
            color = Brighten(shape.color, 0.2f);
            thickness = 2.75f;
        }
        drawList->AddBezierCubic(shape.start, shape.controlA, shape.controlB, shape.end, color, thickness * lineScale);
    }
    bool inlineControlsCapture = false;
    for (MaterialGraphNodeData* nodePointer : drawOrder) {
        MaterialGraphNodeData& node = *nodePointer;
        const auto foundLayout = layouts.find(node.id);
        if (foundLayout == layouts.end()) {
            continue;
        }
        const NodeLayout& layout = foundLayout->second;
        const NodeGeometry& geometry = layout.card.geometry;
        const bool selected = isSelected(node.id);
        const bool hovered = hoveredNodeId == node.id;
        const ImVec2 nodeMax{layout.position.x + layout.size.x, layout.position.y + layout.size.y};
        const float rounding = (std::max)(2.0f, 7.0f * zoom);
        drawList->AddRectFilled(layout.position, nodeMax, IM_COL32(29, 35, 43, 248), rounding);
        drawList->AddRectFilled(layout.position, {nodeMax.x, layout.position.y + kHeaderHeight * zoom},
                                NodeHeaderColor(node.kind), rounding, ImDrawFlags_RoundCornersTop);
        if (selected) {
            drawList->AddRect({layout.position.x - 2.0f, layout.position.y - 2.0f},
                              {nodeMax.x + 2.0f, nodeMax.y + 2.0f}, IM_COL32(255, 139, 56, 150), rounding + 2.0f, 0,
                              3.0f);
        }
        drawList->AddRect(layout.position, nodeMax,
                          selected  ? IM_COL32(255, 171, 72, 255)
                          : hovered ? IM_COL32(128, 150, 172, 255)
                                    : IM_COL32(69, 82, 96, 255),
                          rounding, 0,
                          selected  ? 3.0f
                          : hovered ? 2.0f
                                    : 1.5f);
        // 字の大きさは拡縮に合わせる。小さくなりすぎた字は読めないので下限を置き、枠の外へははみ出させない。
        const float textSize = ImGui::GetFontSize() * zoom;
        const float titleSize = (std::max)(textSize, 8.0f);
        const float headerBottom = layout.position.y + kHeaderHeight * zoom;
        const ImVec4 titleClip{layout.position.x, layout.position.y, nodeMax.x - 22.0f * zoom, headerBottom};
        drawList->AddText(
            ImGui::GetFont(), titleSize,
            {layout.position.x + 10.0f * zoom, layout.position.y + (kHeaderHeight * zoom - titleSize) * 0.5f},
            IM_COL32(244, 247, 250, 255),
            node.displayName.empty() ? ToString(node.kind).data() : node.displayName.c_str(), nullptr, 0.0f,
            &titleClip);
        ImGui::PushID(node.id.c_str());
        const NodeCollapseControlResult collapse =
            DrawNodeCollapseControl({nodeMax.x, layout.position.y}, zoom, layout.card.collapsed);
        if (collapse.toggled) {
            if (layout.card.collapsed) {
                collapsedGraphNodeIds_.erase(node.id);
            } else {
                collapsedGraphNodeIds_.insert(node.id);
            }
        }
        inlineControlsCapture = inlineControlsCapture || collapse.capturesPointer;
        ImGui::PopID();
        if (layout.card.drawsInlineControls) {
            // 内联の部品は節と同じ比で描き、実際に使った高さを覚える（次のフレームから枠と引脚と整列がそれを使う）。
            NodeInlineMeasurement measurement{};
            inlineControlsCapture = DrawMaterialGraphNodeInlineControls(
                                        scene, source, *graph, node, layout.position.x + kInlineSidePadding * zoom,
                                        layout.position.y + (kHeaderHeight + kInlineTopPadding) * zoom,
                                        (kNodeWidth - 2.0f * kInlineSidePadding) * zoom, zoom,
                                        (geometry.inlineBlockHeight - kInlineTopPadding) * zoom, &measurement) ||
                                    inlineControlsCapture;
            if (measurement.height > 0.0f) {
                graphInlineMeasurements_.Record(node, std::move(measurement));
            }
        } else if (layout.card.detail == NodeCardDetail::Compact && geometry.inlineBlockHeight > 0.0f) {
            const ImVec4 summaryClip{layout.position.x, headerBottom, nodeMax.x, nodeMax.y};
            drawList->AddText(ImGui::GetFont(), textSize,
                              {layout.position.x + 10.0f * zoom, headerBottom + 6.0f * zoom},
                              IM_COL32(155, 176, 194, 255), "Compact view - Zoom in to edit node parameters", nullptr,
                              0.0f, &summaryClip);
        }
        const bool showLabels = zoom >= 0.55f;
        const float pinRadius = (std::max)(2.5f, 5.5f * zoom);
        for (size_t index = 0u; index < geometry.inputs.size(); ++index) {
            if (!layout.card.inputVisible[index]) {
                continue;
            }
            const std::string_view pin = geometry.inputs[index];
            const ImVec2 port = inputPositions.at(MaterialPinKey(node.id, pin));
            const bool pinHovered = hoveredInput && hoveredInput->nodeId == node.id && hoveredInput->pin == pin;
            uint32_t pinColor = NodePinColor(*graph, node, pin, false);
            float labelAlpha = 1.0f;
            if (graphLinkDragActive_) {
                // 拖線中：繋げる入力は輪で強調し、繋げない入力は暗くする。
                if (CanConnectDraggedLink(*graph, node.id, std::string(pin))) {
                    if (node.id != edgeSourceNodeId_) {
                        drawList->AddCircle(port, pinRadius + 3.5f * zoom, IM_COL32(255, 255, 255, 190), 0, 1.5f);
                    }
                } else {
                    pinColor = ScaleAlpha(pinColor, 0.3f);
                    labelAlpha = 0.35f;
                }
            }
            drawList->AddCircleFilled(port, pinHovered ? pinRadius * 1.3f : pinRadius, pinColor);
            const bool inlineOwned = layout.card.detail == NodeCardDetail::Authoring &&
                                     geometry.inlineBlockHeight > 0.0f &&
                                     MATERIAL_GRAPH_UI::IsInlineOwnedInput(node.kind, pin);
            if (!inlineOwned && showLabels) {
                drawList->AddText(ImGui::GetFont(), textSize, {port.x + 10.0f * zoom, port.y - textSize * 0.5f},
                                  ScaleAlpha(IM_COL32(204, 213, 222, 255), labelAlpha), pin.data(),
                                  pin.data() + pin.size());
            }
        }
        for (size_t index = 0u; index < geometry.outputs.size(); ++index) {
            if (!layout.card.outputVisible[index]) {
                continue;
            }
            const std::string_view pin = geometry.outputs[index];
            const ImVec2 port = outputPositions.at(MaterialPinKey(node.id, pin));
            const bool pinHovered = hoveredOutput && hoveredOutput->nodeId == node.id && hoveredOutput->pin == pin;
            drawList->AddCircleFilled(port, pinHovered ? pinRadius * 1.3f : pinRadius,
                                      NodePinColor(*graph, node, pin, true));
            if (showLabels) {
                const ImVec2 labelSize = ImGui::CalcTextSize(pin.data(), pin.data() + pin.size());
                drawList->AddText(ImGui::GetFont(), textSize,
                                  {port.x - labelSize.x * zoom - 10.0f * zoom, port.y - textSize * 0.5f},
                                  IM_COL32(204, 213, 222, 255), pin.data(), pin.data() + pin.size());
            }
        }
    }
    if (inlineControlsCapture && !graphNodeDragStarted_) {
        graphDragNodeIds_.clear();
        graphDragGroupId_.clear();
        graphPendingSelectNodeId_.clear();
    }
    if (graphLinkDragActive_) {
        const auto start = outputPositions.find(MaterialPinKey(edgeSourceNodeId_, edgeSourcePin_));
        const auto sourceNode = nodeById.find(edgeSourceNodeId_);
        if (start != outputPositions.end()) {
            const uint32_t pendingColor = sourceNode != nodeById.end()
                                              ? NodePinColor(*graph, *sourceNode->second, edgeSourcePin_, true)
                                              : PinColor(edgeSourcePin_);
            DrawPendingLink({start->second.x, start->second.y}, {io.MousePos.x, io.MousePos.y}, zoom, pendingColor);
        }
    }
    if (graphBoxSelecting_) {
        const MATH::Vec2 startScreen = NodeGraphCanvas::CanvasToScreen(graphCanvas_, canvasOrigin, graphBoxStart_);
        const NodeGraphRect box = NodeGraphCanvas::MakeRect(startScreen, pointer);
        drawList->AddRectFilled({box.minimum.x, box.minimum.y}, {box.maximum.x, box.maximum.y},
                                IM_COL32(255, 171, 72, 34));
        drawList->AddRect({box.minimum.x, box.minimum.y}, {box.maximum.x, box.maximum.y}, IM_COL32(255, 171, 72, 210));
    }
    drawList->PopClipRect();
    // 分組の名前の変更（タイトル帯に入力欄を重ねる）。
    if (!renamingGraphGroupId_.empty()) {
        const auto group =
            std::find_if(graph->groups.begin(), graph->groups.end(),
                         [&](const MaterialGraphGroupData& item) { return item.id == renamingGraphGroupId_; });
        const size_t groupIndex = static_cast<size_t>(group - graph->groups.begin());
        const auto rect =
            group == graph->groups.end()
                ? groupRects.end()
                : std::find_if(groupRects.begin(), groupRects.end(),
                               [groupIndex](const MaterialGraphGroupRect& item) { return item.index == groupIndex; });
        if (rect == groupRects.end()) {
            renamingGraphGroupId_.clear();
        } else {
            ImGui::SetCursorScreenPos({rect->minimum.x + 6.0f * zoom, rect->minimum.y + 2.0f * zoom});
            ImGui::SetNextItemWidth((std::max)(140.0f, rect->maximum.x - rect->minimum.x - 12.0f * zoom));
            const bool focusing = graphGroupRenameFocus_;
            if (graphGroupRenameFocus_) {
                ImGui::SetKeyboardFocusHere();
                graphGroupRenameFocus_ = false;
            }
            const bool entered =
                ImGui::InputText("##MaterialGraphGroupName", graphGroupNameBuffer_.data(), graphGroupNameBuffer_.size(),
                                 ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                renamingGraphGroupId_.clear();
            } else if (entered || ImGui::IsItemDeactivatedAfterEdit()) {
                if (group->name != graphGroupNameBuffer_.data() && !authoringDocument_.HasMaterialGesture()) {
                    MaterialAssetData before = source;
                    group->name = graphGroupNameBuffer_.data();
                    authoringDocument_.CommitMaterial(std::move(before), "Rename material graph group");
                }
                renamingGraphGroupId_.clear();
            } else if (!focusing && !ImGui::IsItemActive()) {
                renamingGraphGroupId_.clear();
            }
        }
    }
    const bool linkReleased = graphLinkDragActive_ && ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    FinishMaterialGraphCanvasInteraction(
        scene, source, *graph, completedLink ? completedLink->targetNode : std::string{},
        completedLink ? completedLink->targetPin : std::string{}, linkReleased, mouseInsideCanvas, pointerOverNode,
        hoveredNodeId, hoveredEdgeId, {origin.x, origin.y}, pointer, contextMenuRequested, requestDeleteNode,
        requestDeleteEdge);
    DrawInlineRampEditorPopup(scene);
    DrawGraphOverlapHint({origin.x, origin.y}, {size.x, size.y});
    ImGui::SetCursorScreenPos({origin.x, origin.y + size.y});
    ImGui::Dummy({1.0f, 1.0f});
    ImGui::End();
}
} // namespace HIKARI::EDITOR

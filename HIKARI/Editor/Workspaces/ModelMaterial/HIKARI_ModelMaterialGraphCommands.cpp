#include "Editor/Commands/HIKARI_EditorCommandRouter.h"
#include "Editor/Workspaces/ModelMaterial/HIKARI_ModelMaterialWorkspaceController.h"

#include "Editor/Style/HIKARI_EditorGlyphs.h"
#include "Editor/Style/HIKARI_EditorWidgets.h"

#include <algorithm>
#include <cstdio>
#include <optional>
#include <utility>

#include "Assets/Material/Graph/HIKARI_MaterialGraphValidation.h"
#include "Core/Text/HIKARI_Localization.h"
#include "Editor/Commands/HIKARI_EditorOperationRegistry.h"
#include "Editor/Workspaces/ModelMaterial/HIKARI_ModelMaterialGraphUi.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"

#include "imgui.h"

namespace HIKARI::EDITOR {

namespace {

void RunMaterialOperation(const EditorOperationRegistry* registry, const std::string& operationId,
                          std::string& outStatusMessage) {
    if (registry == nullptr) {
        outStatusMessage = "material operation bus is not ready";
        return;
    }
    const EditorOperationResult result = registry->Execute(operationId);
    outStatusMessage = result.message;
}

// 整列と等間隔のメニュー項目。選んだ節が足りない項目は押せない。押された操作を返す。
struct ArrangeChoice {
    std::optional<NodeGraphAlign> align{};
    std::optional<NodeGraphDistribute> distribute{};
};

ArrangeChoice DrawArrangeMenus(size_t selectedCount) {
    ArrangeChoice choice{};
    constexpr std::pair<NodeGraphAlign, const char*> kAlignItems[] = {
        {NodeGraphAlign::Left, "ui.materialGraph.alignLeft"},
        {NodeGraphAlign::Right, "ui.materialGraph.alignRight"},
        {NodeGraphAlign::Top, "ui.materialGraph.alignTop"},
        {NodeGraphAlign::Bottom, "ui.materialGraph.alignBottom"},
        {NodeGraphAlign::CenterHorizontal, "ui.materialGraph.alignCenterHorizontal"},
        {NodeGraphAlign::CenterVertical, "ui.materialGraph.alignCenterVertical"},
    };
    ImGui::BeginDisabled(selectedCount < 2u);
    if (ImGui::BeginMenu(TEXT::Localize("ui.materialGraph.align").c_str())) {
        for (const auto& [mode, key] : kAlignItems) {
            if (ImGui::MenuItem(TEXT::Localize(key).c_str())) {
                choice.align = mode;
            }
        }
        ImGui::EndMenu();
    }
    ImGui::EndDisabled();
    ImGui::BeginDisabled(selectedCount < 3u);
    if (ImGui::BeginMenu(TEXT::Localize("ui.materialGraph.distribute").c_str())) {
        if (ImGui::MenuItem(TEXT::Localize("ui.materialGraph.distributeHorizontal").c_str())) {
            choice.distribute = NodeGraphDistribute::Horizontal;
        }
        if (ImGui::MenuItem(TEXT::Localize("ui.materialGraph.distributeVertical").c_str())) {
            choice.distribute = NodeGraphDistribute::Vertical;
        }
        ImGui::EndMenu();
    }
    ImGui::EndDisabled();
    return choice;
}

} // namespace

bool ModelMaterialWorkspaceController::DrawMaterialGraphToolbar(DocumentSceneBase& scene, MaterialAssetData& source,
                                                                MaterialGraphData& graph, bool& requestFrameAll,
                                                                bool& requestFocusSelection, bool& requestDeleteNode,
                                                                bool& requestDeleteEdge) {
    const bool hasSelection = !selectedGraphNodeIds_.empty() || !selectedGraphNodeId_.empty();
    const size_t selectedNodeCount = !selectedGraphNodeIds_.empty() ? selectedGraphNodeIds_.size()
                                     : selectedGraphNodeId_.empty() ? 0u
                                                                    : 1u;
    std::string operation;
    bool paste = false, extract = false;
    const auto button = [&](EditorGlyph glyph, const char* id, const char* key, bool enabled = true) {
        NextToolbarItem();
        ImGui::BeginDisabled(!enabled);
        const bool clicked = IconButton(glyph, id, EditorButtonTone::Quiet, {}, TEXT::Localize(key).c_str());
        ImGui::EndDisabled();
        return clicked;
    };
    if (IconButton(EditorGlyph::Add, "##addNode", EditorButtonTone::Primary, {},
                   TEXT::Localize("ui.materialGraph.addNode").c_str())) {
        graphLinkCreatePending_ = false;
        ImGui::OpenPopup("##MaterialGraphAddNode");
    }
    if (button(EditorGlyph::Undo, "##undo", "ui.materialGraph.undo", CanUndo()))
        operation = "material.undo";
    if (button(EditorGlyph::Redo, "##redo", "ui.materialGraph.redo", CanRedo()))
        operation = "material.redo";
    if (button(EditorGlyph::Reveal, "##frameAll", "ui.materialGraph.frameAll"))
        requestFrameAll = true;
    if (button(EditorGlyph::Focus, "##focus", "ui.materialGraph.focusSelection", hasSelection))
        requestFocusSelection = true;
    if (button(EditorGlyph::Grid, "##layout", "material.layout.all", !graph.nodes.empty()))
        operation = "material.graph_layout";
    if (button(EditorGlyph::More, "##more", "ui.materialGraph.organize"))
        ImGui::OpenPopup("##MaterialGraphOrganize");
    if (ImGui::BeginPopup("##MaterialGraphOrganize")) {
        if (ImGui::MenuItem(TEXT::Localize("ui.materialGraph.copy").c_str(), "Ctrl+C", false, hasSelection))
            (void)CopySelectedGraphNodes(source, graph);
        paste = ImGui::MenuItem(TEXT::Localize("ui.materialGraph.paste").c_str(), "Ctrl+V", false,
                                !graphClipboard_.nodes.empty());
        if (ImGui::MenuItem(TEXT::Localize("ui.materialGraph.duplicate").c_str(), "Ctrl+D", false, hasSelection))
            operation = "material.duplicate_selected";
        ImGui::Separator();
        const auto item = [&](const char* key, const char* id, bool enabled = true) {
            if (ImGui::MenuItem(TEXT::Localize(key).c_str(), nullptr, false, enabled))
                operation = id;
        };
        item("material.layout.all", "material.graph_layout", !graph.nodes.empty());
        item("ui.materialGraph.arrangeSelected", "material.arrange_selected", hasSelection);
        const ArrangeChoice arrangeChoice = DrawArrangeMenus(selectedNodeCount);
        if (arrangeChoice.align) {
            (void)AlignSelectedGraphNodes(*arrangeChoice.align, statusMessage_);
        } else if (arrangeChoice.distribute) {
            (void)DistributeSelectedGraphNodes(*arrangeChoice.distribute, statusMessage_);
        }
        item("ui.materialGraph.groupSelection", "material.group_selected", hasSelection);
        item("ui.materialGraph.ungroupSelected", "material.ungroup_selected", hasSelection);
        extract = ImGui::MenuItem(TEXT::Localize("material.function.extract").c_str(), nullptr, false, hasSelection);
        ImGui::Separator();
        item("ui.materialGraph.collapseSelected", "material.collapse_selected", hasSelection);
        item("ui.materialGraph.expandSelected", "material.expand_selected", hasSelection);
        item("ui.materialGraph.collapseAll", "material.collapse_all");
        item("ui.materialGraph.expandAll", "material.expand_all");
        ImGui::Separator();
        if (ImGui::MenuItem(TEXT::Localize("ui.materialGraph.deleteSelection").c_str(), "Delete", false,
                            hasSelection || !selectedGraphEdgeId_.empty())) {
            requestDeleteNode = hasSelection;
            requestDeleteEdge = !hasSelection;
        }
        ImGui::EndPopup();
    }
    if (extract)
        ImGui::OpenPopup("##ExtractMaterialFunction");
    if (ImGui::BeginPopup("##ExtractMaterialFunction")) {
        ImGui::InputText(TEXT::Localize("material.parameter.name").c_str(), functionName_.data(), functionName_.size());
        if (ImGui::Button(TEXT::Localize("material.function.extract").c_str()) && operationRegistry_) {
            const auto result =
                operationRegistry_->Execute("material.extract_function", {{"name", functionName_.data()}});
            statusMessage_ = result.message;
            if (result.ok)
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return true;
        }
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("##MaterialGraphAddNode")) {
        // 足す節は画布の真ん中に置く（他の節と重なるなら下へ避ける）。
        const MATH::Vec2 center = GraphCanvasCenter();
        DrawMaterialGraphNodePalette(scene, source, graph,
                                     {center.x - MATERIAL_GRAPH_UI::kNodeWidth * 0.5f, center.y - 40.0f}, true);
        ImGui::EndPopup();
    }
    if (!operation.empty()) {
        RunMaterialOperation(operationRegistry_, operation, statusMessage_);
        return true;
    }
    if (paste) {
        (void)PasteGraphNodes(scene, source, graph, {30.0f, 30.0f});
        return true;
    }
    return false;
}

void ModelMaterialWorkspaceController::FinishMaterialGraphCanvasInteraction(
    DocumentSceneBase& scene, MaterialAssetData& source, MaterialGraphData& graph, std::string completedTargetNode,
    std::string completedTargetPin, bool linkReleased, bool mouseInsideCanvas, bool pointerOverNode,
    const std::string& hoveredNodeId, const std::string& hoveredEdgeId, MATH::Vec2 canvasOrigin, MATH::Vec2 pointer,
    bool contextMenuRequested, bool requestDeleteNode, bool requestDeleteEdge) {
    const bool hasCompletedLink = !completedTargetNode.empty() && !completedTargetPin.empty();
    if (hasCompletedLink) {
        const auto edgeId =
            rewiredGraphEdgeId_.empty() ? "Edge_" + std::to_string(authoringIdCounter_++) : rewiredGraphEdgeId_;
        if (authoringDocument_.ConnectMaterialNodes(
                {edgeId, edgeSourceNodeId_, edgeSourcePin_, completedTargetNode, completedTargetPin}, statusMessage_)) {
            selectedGraphNodeId_.clear();
            selectedGraphEdgeId_ = FindMaterialGraphInputEdge(graph, completedTargetNode, completedTargetPin)->id;
        }
    } else if (linkReleased && !rewiredGraphEdgeId_.empty() && mouseInsideCanvas) {
        if (authoringDocument_.DisconnectMaterialEdge(rewiredGraphEdgeId_))
            selectedGraphEdgeId_.clear();
    }
    if (linkReleased && !hasCompletedLink && rewiredGraphEdgeId_.empty() && !edgeSourceNodeId_.empty() &&
        mouseInsideCanvas && !pointerOverNode) {
        graphLinkCreatePending_ = true;
        graphSearch_.fill(0);
        graphContextPosition_ = NodeGraphCanvas::ScreenToCanvas(graphCanvas_, canvasOrigin, pointer);
        ImGui::OpenPopup("##MaterialGraphCanvasContext");
    }
    if (linkReleased) {
        graphLinkDragActive_ = false;
        rewiredGraphEdgeId_.clear();
        if (!graphLinkCreatePending_) {
            edgeSourceNodeId_.clear();
            edgeSourcePin_.clear();
        }
        edgeTargetNodeId_.clear();
        edgeTargetPin_.clear();
    }

    // 右ボタンは視点移動も兼ねるので、動かさずに離した時だけ献立を開く。
    if (contextMenuRequested) {
        graphLinkCreatePending_ = false;
        if (!hoveredNodeId.empty()) {
            // 複数選択の中の節を右クリックした時は、選択を保ったまま整列などの献立を出す。
            if (!IsGraphNodeSelected(hoveredNodeId)) {
                SetGraphNodeSelection(hoveredNodeId, ImGui::GetIO().KeyCtrl || ImGui::GetIO().KeyShift);
            } else {
                selectedGraphNodeId_ = hoveredNodeId;
            }
            selectedGraphEdgeId_.clear();
            ImGui::OpenPopup("##MaterialGraphSelectionContext");
        } else if (!hoveredEdgeId.empty()) {
            ClearGraphNodeSelection();
            selectedGraphEdgeId_ = hoveredEdgeId;
            ImGui::OpenPopup("##MaterialGraphSelectionContext");
        } else {
            ClearGraphNodeSelection();
            selectedGraphEdgeId_.clear();
            graphContextPosition_ = NodeGraphCanvas::ScreenToCanvas(graphCanvas_, canvasOrigin, pointer);
            ImGui::OpenPopup("##MaterialGraphCanvasContext");
        }
    }
    if (graphLinkCreatePending_ && !ImGui::IsPopupOpen("##MaterialGraphCanvasContext")) {
        graphLinkCreatePending_ = false;
        edgeSourceNodeId_.clear();
        edgeSourcePin_.clear();
    }
    if (ImGui::BeginPopup("##MaterialGraphCanvasContext")) {
        if (ImGui::MenuItem(TEXT::Localize("material.layout.all").c_str())) {
            RunMaterialOperation(operationRegistry_, "material.graph_layout", statusMessage_);
            ImGui::EndPopup();
            return;
        }
        ImGui::Separator();
        DrawMaterialGraphNodePalette(scene, source, graph, graphContextPosition_);
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("##MaterialGraphSelectionContext")) {
        if (!selectedGraphNodeId_.empty()) {
            if (ImGui::MenuItem(TEXT::Localize("ui.materialGraph.copy").c_str(), "Ctrl+C")) {
                (void)CopySelectedGraphNodes(source, graph);
            }
            if (ImGui::MenuItem(TEXT::Localize("ui.materialGraph.duplicate").c_str(), "Ctrl+D")) {
                RunMaterialOperation(operationRegistry_, "material.duplicate_selected", statusMessage_);
                ImGui::EndPopup();
                return;
            }
            if (ImGui::MenuItem(TEXT::Localize("ui.materialGraph.arrangeSelected").c_str())) {
                RunMaterialOperation(operationRegistry_, "material.arrange_selected", statusMessage_);
                ImGui::EndPopup();
                return;
            }
            const ArrangeChoice arrangeChoice = DrawArrangeMenus(selectedGraphNodeIds_.size());
            if (arrangeChoice.align || arrangeChoice.distribute) {
                if (arrangeChoice.align) {
                    (void)AlignSelectedGraphNodes(*arrangeChoice.align, statusMessage_);
                } else {
                    (void)DistributeSelectedGraphNodes(*arrangeChoice.distribute, statusMessage_);
                }
                ImGui::EndPopup();
                return;
            }
            ImGui::Separator();
            const MaterialGraphNodeData* node = FindMaterialGraphNode(graph, selectedGraphNodeId_);
            const bool isOutput = node != nullptr && node->kind == MaterialNodeKind::SurfaceOutput;
            const bool multiSelection = selectedGraphNodeIds_.size() > 1u;
            ImGui::BeginDisabled(isOutput);
            requestDeleteNode = ImGui::MenuItem(
                TEXT::Localize(multiSelection ? "ui.materialGraph.deleteSelected" : "ui.materialGraph.deleteNode")
                    .c_str(),
                "Delete");
            ImGui::EndDisabled();
            if (node != nullptr) {
                const bool collapsed = collapsedGraphNodeIds_.contains(node->id);
                if (ImGui::MenuItem(
                        TEXT::Localize(collapsed ? "ui.materialGraph.expandNode" : "ui.materialGraph.collapseNode")
                            .c_str())) {
                    RunMaterialOperation(operationRegistry_,
                                         collapsed ? "material.expand_selected" : "material.collapse_selected",
                                         statusMessage_);
                }
            }
            if (isOutput) {
                ImGui::TextDisabled("%s", TEXT::Localize("ui.materialGraph.surfaceOutputRoot").c_str());
            }
        } else if (!selectedGraphEdgeId_.empty()) {
            requestDeleteEdge = ImGui::MenuItem(TEXT::Localize("ui.materialGraph.deleteConnection").c_str(), "Delete");
        }
        ImGui::EndPopup();
    }

    ImGuiIO& io = ImGui::GetIO();
    const bool hasNodeSelection = !selectedGraphNodeIds_.empty() || !selectedGraphNodeId_.empty();
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !io.WantTextInput) {
        if (io.KeyCtrl && ConsumeEditorShortcut(EditorShortcutScope::Editing, ImGuiKey_A, true, false)) {
            selectedGraphNodeIds_.clear();
            for (const auto& node : graph.nodes)
                selectedGraphNodeIds_.push_back(node.id);
            selectedGraphNodeId_ = graph.nodes.empty() ? "" : graph.nodes.front().id;
        }
        if (io.KeyCtrl && ConsumeEditorShortcut(EditorShortcutScope::Editing, ImGuiKey_C,
                                                ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows), false)) {
            (void)CopySelectedGraphNodes(source, graph);
        }
        if (io.KeyCtrl && ConsumeEditorShortcut(EditorShortcutScope::Editing, ImGuiKey_V,
                                                ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows), false)) {
            (void)PasteGraphNodes(scene, source, graph, MATH::Vec2{30.0f, 30.0f});
        }
        if (io.KeyCtrl && ConsumeEditorShortcut(EditorShortcutScope::Editing, ImGuiKey_D,
                                                ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows), false)) {
            RunMaterialOperation(operationRegistry_, "material.duplicate_selected", statusMessage_);
        }
        if (ConsumeEditorShortcut(EditorShortcutScope::Editing, ImGuiKey_Delete,
                                  ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows), false)) {
            requestDeleteNode = hasNodeSelection;
            requestDeleteEdge = !requestDeleteNode && !selectedGraphEdgeId_.empty();
        }
        // F：選んだ節へ視点を合わせる（無ければ全体）。Home：全体。次のフレームの頭で適用される。
        if (!io.KeyCtrl && ConsumeEditorShortcut(EditorShortcutScope::Editing, ImGuiKey_F, true, false)) {
            graphFocusRequested_ = hasNodeSelection;
            graphFrameRequested_ = !hasNodeSelection;
        }
        if (ConsumeEditorShortcut(EditorShortcutScope::Editing, ImGuiKey_Home, true, false)) {
            graphFrameRequested_ = true;
        }
    }
    if (requestDeleteNode) {
        RunMaterialOperation(operationRegistry_, "material.delete_selected", statusMessage_);
        ResetGraphInteraction();
        requestDeleteNode = false;
    } else if (requestDeleteEdge && !selectedGraphEdgeId_.empty()) {
        RunMaterialOperation(operationRegistry_, "material.delete_connection", statusMessage_);
        requestDeleteEdge = false;
    }
}

void ModelMaterialWorkspaceController::DrawGraphOverlapHint(const MATH::Vec2& origin, const MATH::Vec2& size) {
    graphOverlapHintMin_ = {1.0e9f, 1.0e9f};
    graphOverlapHintMax_ = {-1.0e9f, -1.0e9f};
    if (graphOverlappingNodeIds_.empty() || operationRegistry_ == nullptr) {
        return;
    }
    // 開いた直後に見つけた重なりの案内。文書は自動では変えず、押された時だけ既存の整列操作（取り消せる）を走らせる。
    char text[192]{};
    std::snprintf(text, sizeof(text), TEXT::Localize("material.layout.overlapHint").c_str(),
                  static_cast<int>(graphOverlappingNodeIds_.size()));
    const std::string arrangeAll = TEXT::Localize("material.layout.arrangeAll");
    const std::string arrangeOverlapping = TEXT::Localize("material.layout.arrangeOverlapping");
    const ImGuiStyle& style = ImGui::GetStyle();
    const auto buttonWidth = [&](const std::string& label) {
        return ImGui::CalcTextSize(label.c_str()).x + style.FramePadding.x * 2.0f;
    };
    constexpr float kPad = 8.0f;
    const float closeWidth = ImGui::GetFrameHeight();
    const float width = kPad * 2.0f + ImGui::CalcTextSize(text).x + style.ItemSpacing.x * 3.0f +
                        buttonWidth(arrangeAll) + buttonWidth(arrangeOverlapping) + closeWidth;
    const float height = ImGui::GetFrameHeight() + kPad * 2.0f;
    const ImVec2 minimum{origin.x + (std::max)(8.0f, (size.x - width) * 0.5f), origin.y + 8.0f};
    const ImVec2 maximum{minimum.x + width, minimum.y + height};
    graphOverlapHintMin_ = {minimum.x, minimum.y};
    graphOverlapHintMax_ = {maximum.x, maximum.y};
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(minimum, maximum, IM_COL32(32, 38, 48, 238), 6.0f);
    drawList->AddRect(minimum, maximum, IM_COL32(255, 171, 72, 200), 6.0f);
    ImGui::PushID("##MaterialGraphOverlapHint");
    ImGui::SetCursorScreenPos({minimum.x + kPad, minimum.y + kPad});
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(text);
    ImGui::SameLine();
    std::optional<std::string> scope{};
    if (ImGui::Button((arrangeAll + "##all").c_str())) {
        scope = "all";
    }
    ImGui::SameLine();
    if (ImGui::Button((arrangeOverlapping + "##overlapping").c_str())) {
        scope = "overlapping";
    }
    ImGui::SameLine();
    const bool dismissed = ImGui::Button("x##dismiss", {closeWidth, 0.0f});
    ImGui::PopID();
    if (scope) {
        const EditorOperationResult result = operationRegistry_->Execute("material.graph_layout", {{"scope", *scope}});
        statusMessage_ = result.message;
    }
    if (scope || dismissed) {
        graphOverlappingNodeIds_.clear();
    }
}

} // namespace HIKARI::EDITOR

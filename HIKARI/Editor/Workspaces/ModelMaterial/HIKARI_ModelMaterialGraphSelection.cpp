#include "Core/Text/HIKARI_Localization.h"
#include "Editor/Workspaces/ModelMaterial/HIKARI_ModelMaterialWorkspaceController.h"

#include <algorithm>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Assets/Material/Authoring/HIKARI_MaterialSemanticNodeFactory.h"
#include "RenderContracts/Material/HIKARI_MaterialNodeDefinition.h"
#include "Assets/Material/Graph/HIKARI_MaterialGraphValidation.h"
#include "Editor/NodeGraph/HIKARI_NodeGraphCanvas.h"
#include "Editor/Workspaces/ModelMaterial/HIKARI_ModelMaterialNodeQuery.h"
#include "Editor/Workspaces/ModelMaterial/HIKARI_ModelMaterialGraphUi.h"
#include "Scene/Binding/Adapters/HIKARI_RuntimeMaterialValueAdapter.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"

namespace HIKARI::EDITOR {

bool ModelMaterialWorkspaceController::IsGraphNodeSelected(const std::string& id) const {
    return std::find(selectedGraphNodeIds_.begin(), selectedGraphNodeIds_.end(), id) != selectedGraphNodeIds_.end();
}

void ModelMaterialWorkspaceController::SetGraphNodeSelection(const std::string& id, bool additive) {
    if (!additive) {
        selectedGraphNodeIds_.clear();
    }
    const auto found = std::find(selectedGraphNodeIds_.begin(), selectedGraphNodeIds_.end(), id);
    if (additive && found != selectedGraphNodeIds_.end()) {
        selectedGraphNodeIds_.erase(found);
    } else if (found == selectedGraphNodeIds_.end()) {
        selectedGraphNodeIds_.push_back(id);
    }
    selectedGraphNodeId_ = selectedGraphNodeIds_.empty() ? std::string{} : selectedGraphNodeIds_.back();
    selectedGraphEdgeId_.clear();
}

void ModelMaterialWorkspaceController::ClearGraphNodeSelection() {
    selectedGraphNodeIds_.clear();
    selectedGraphNodeId_.clear();
}

bool ModelMaterialWorkspaceController::DuplicateSelectedGraphNodes(DocumentSceneBase& scene, MaterialAssetData& source,
                                                                   MaterialGraphData& graph) {
    if (!CopySelectedGraphNodes(source, graph)) {
        return false;
    }
    return PasteGraphNodes(scene, source, graph, MATH::Vec2{30.0f, 30.0f});
}

bool ModelMaterialWorkspaceController::CreateGraphGroupFromSelection(MaterialAssetData& source,
                                                                     MaterialGraphData& graph) {
    if (selectedGraphNodeIds_.empty() && !selectedGraphNodeId_.empty()) {
        selectedGraphNodeIds_.push_back(selectedGraphNodeId_);
    }
    if (selectedGraphNodeIds_.empty()) {
        return false;
    }
    MaterialAssetData before = source;
    const std::unordered_set<std::string> selected(selectedGraphNodeIds_.begin(), selectedGraphNodeIds_.end());
    float minX = (std::numeric_limits<float>::max)();
    float minY = (std::numeric_limits<float>::max)();
    float maxX = -(std::numeric_limits<float>::max)();
    float maxY = -(std::numeric_limits<float>::max)();
    bool hasNode = false;
    for (const MaterialGraphNodeData& node : graph.nodes) {
        if (!selected.contains(node.id)) {
            continue;
        }
        minX = (std::min)(minX, node.position.x);
        minY = (std::min)(minY, node.position.y);
        maxX = (std::max)(maxX, node.position.x + MATERIAL_GRAPH_UI::kNodeWidth);
        maxY = (std::max)(maxY, node.position.y +
                                    MATERIAL_GRAPH_UI::NodeLayoutSize(graph, node, &graphInlineMeasurements_).y);
        hasNode = true;
    }
    if (!hasNode) {
        return false;
    }
    const uint64_t groupNumber = authoringIdCounter_++;
    MaterialGraphGroupData group{};
    group.id = "Group_" + std::to_string(groupNumber);
    group.name = "Group " + std::to_string(groupNumber);
    group.position = {minX - 20.0f, minY - 40.0f};
    group.size = {(maxX - minX) + 40.0f, (maxY - minY) + 40.0f};
    group.nodeIds.assign(selectedGraphNodeIds_.begin(), selectedGraphNodeIds_.end());
    graph.groups.push_back(std::move(group));
    authoringDocument_.CommitMaterial(std::move(before), "Create material graph group");
    return true;
}

bool ModelMaterialWorkspaceController::UngroupSelectedGraphNodes(MaterialAssetData& source, MaterialGraphData& graph) {
    if (selectedGraphNodeIds_.empty() && !selectedGraphNodeId_.empty()) {
        selectedGraphNodeIds_.push_back(selectedGraphNodeId_);
    }
    if (selectedGraphNodeIds_.empty()) {
        return false;
    }
    MaterialAssetData before = source;
    const std::unordered_set<std::string> selected(selectedGraphNodeIds_.begin(), selectedGraphNodeIds_.end());
    std::erase_if(graph.groups, [&selected](const MaterialGraphGroupData& group) {
        return std::any_of(group.nodeIds.begin(), group.nodeIds.end(),
                           [&selected](const std::string& nodeId) { return selected.contains(nodeId); });
    });
    authoringDocument_.CommitMaterial(std::move(before), "Ungroup material graph nodes");
    return true;
}

void ModelMaterialWorkspaceController::SetOperationRegistry(const EditorOperationRegistry* registry) noexcept {
    operationRegistry_ = registry;
}

bool ModelMaterialWorkspaceController::HasMaterialDocument() const noexcept { return authoringDocument_.HasMaterial(); }

bool ModelMaterialWorkspaceController::HasUnsavedMaterialChanges() const noexcept {
    return authoringDocument_.IsMaterialDirty() || authoringDocument_.IsAbPreviewActive();
}

bool ModelMaterialWorkspaceController::DuplicateSelectedGraphNodes(DocumentSceneBase& scene, std::string& outMessage) {
    if (!HasMaterialDocument()) {
        outMessage = "未打开材质文档";
        return false;
    }
    MaterialAssetData& source = authoringDocument_.EditMaterial();
    MaterialGraphData* graph = source.ActiveGraph();
    if (graph == nullptr) {
        outMessage = "当前资产没有可编辑的节点图";
        return false;
    }
    return DuplicateSelectedGraphNodes(scene, source, *graph);
}

bool ModelMaterialWorkspaceController::DeleteSelectedGraphNodes(DocumentSceneBase& scene, std::string& outMessage) {
    if (!HasMaterialDocument()) {
        outMessage = "未打开材质文档";
        return false;
    }
    if (selectedGraphNodeIds_.empty() && !selectedGraphNodeId_.empty())
        selectedGraphNodeIds_.push_back(selectedGraphNodeId_);
    if (!authoringDocument_.RemoveMaterialNodes(selectedGraphNodeIds_)) {
        outMessage = "没有可删除的选中节点，或尚未结束当前编辑（Surface Output 不能删除）";
        return false;
    }
    for (const auto& id : selectedGraphNodeIds_)
        collapsedGraphNodeIds_.erase(id);
    selectedGraphNodeIds_.clear();
    selectedGraphNodeId_.clear();
    selectedGraphEdgeId_.clear();
    (void)FlushMaterialPreview(scene, statusMessage_);
    outMessage = "已删除选中节点";
    return true;
}

bool ModelMaterialWorkspaceController::DeleteSelectedGraphEdge(DocumentSceneBase& scene, std::string& outMessage) {
    if (!HasMaterialDocument() || selectedGraphEdgeId_.empty()) {
        outMessage = "没有选中的连线";
        return false;
    }
    if (!authoringDocument_.DisconnectMaterialEdge(selectedGraphEdgeId_)) {
        outMessage = "Finish the active edit and select an existing connection.";
        return false;
    }
    selectedGraphEdgeId_.clear();
    (void)FlushMaterialPreview(scene, statusMessage_);
    outMessage = "已删除选中连线";
    return true;
}

bool ModelMaterialWorkspaceController::CreateGraphGroupFromSelection(DocumentSceneBase& scene,
                                                                     std::string& outMessage) {
    if (!HasMaterialDocument()) {
        outMessage = "未打开材质文档";
        return false;
    }
    MaterialAssetData& source = authoringDocument_.EditMaterial();
    MaterialGraphData* graph = source.ActiveGraph();
    if (graph == nullptr) {
        outMessage = "当前资产没有可编辑的节点图";
        return false;
    }
    if (!CreateGraphGroupFromSelection(source, *graph)) {
        outMessage = "没有可分组的选中节点";
        return false;
    }
    (void)FlushMaterialPreview(scene, statusMessage_);
    outMessage = "已创建节点分组";
    return true;
}

bool ModelMaterialWorkspaceController::UngroupSelectedGraphNodes(DocumentSceneBase& scene, std::string& outMessage) {
    if (!HasMaterialDocument()) {
        outMessage = "未打开材质文档";
        return false;
    }
    MaterialAssetData& source = authoringDocument_.EditMaterial();
    MaterialGraphData* graph = source.ActiveGraph();
    if (graph == nullptr) {
        outMessage = "当前资产没有可编辑的节点图";
        return false;
    }
    if (!UngroupSelectedGraphNodes(source, *graph)) {
        outMessage = "没有可取消分组的选中节点";
        return false;
    }
    outMessage = "已取消选中节点分组";
    (void)FlushMaterialPreview(scene, statusMessage_);
    return true;
}

bool ModelMaterialWorkspaceController::ArrangeSelectedGraphNodes(DocumentSceneBase& scene, std::string& outMessage) {
    std::string code;
    return LayoutMaterialGraph(scene, outMessage, code, MaterialGraphLayoutScope::Selection);
}

bool ModelMaterialWorkspaceController::EditSelectedGraphNodePositions(
    size_t minimumCount, const char* label,
    const std::function<std::vector<MATH::Vec2>(std::span<const NodeGraphItemBounds>)>& arrange,
    std::string& outMessage) {
    std::lock_guard<std::recursive_mutex> guard(authoringDocument_.GetMutex());
    if (!authoringDocument_.HasMaterial() || authoringDocument_.HasMaterialGesture()) {
        outMessage = TEXT::Localize("material.layout.empty");
        return false;
    }
    MaterialAssetData& material = authoringDocument_.EditMaterial();
    MaterialGraphData* graph = material.ActiveGraph();
    if (graph == nullptr) {
        outMessage = TEXT::Localize("material.layout.empty");
        return false;
    }
    std::vector<std::string> selection = selectedGraphNodeIds_;
    if (selection.empty() && !selectedGraphNodeId_.empty())
        selection.push_back(selectedGraphNodeId_);
    std::vector<MaterialGraphNodeData*> nodes;
    std::vector<NodeGraphItemBounds> items;
    for (const std::string& id : selection) {
        MaterialGraphNodeData* node = FindMaterialGraphNode(*graph, id);
        if (node == nullptr)
            continue;
        nodes.push_back(node);
        items.push_back({node->position, MATERIAL_GRAPH_UI::NodeLayoutSize(*graph, *node, &graphInlineMeasurements_)});
    }
    if (nodes.size() < minimumCount) {
        outMessage = TEXT::Localize("material.layout.selectionEmpty");
        return false;
    }
    const std::vector<MATH::Vec2> positions = arrange(items);
    MaterialAssetData before = material;
    bool changed = false;
    for (size_t index = 0u; index < nodes.size(); ++index) {
        changed |= nodes[index]->position.x != positions[index].x || nodes[index]->position.y != positions[index].y;
        nodes[index]->position = positions[index];
    }
    if (changed) {
        authoringDocument_.CommitMaterial(std::move(before), label);
    }
    outMessage = TEXT::Localize(changed ? "material.layout.done" : "material.layout.unchanged");
    return true;
}

bool ModelMaterialWorkspaceController::AlignSelectedGraphNodes(NodeGraphAlign mode, std::string& outMessage) {
    return EditSelectedGraphNodePositions(
        2u, "Align material graph nodes",
        [mode](std::span<const NodeGraphItemBounds> items) { return NodeGraphCanvas::AlignItems(items, mode); },
        outMessage);
}

bool ModelMaterialWorkspaceController::DistributeSelectedGraphNodes(NodeGraphDistribute mode, std::string& outMessage) {
    return EditSelectedGraphNodePositions(
        3u, "Distribute material graph nodes",
        [mode](std::span<const NodeGraphItemBounds> items) { return NodeGraphCanvas::DistributeItems(items, mode); },
        outMessage);
}

bool ModelMaterialWorkspaceController::LayoutMaterialGraph(DocumentSceneBase& scene, std::string& outMessage,
                                                           std::string& outCode, MaterialGraphLayoutScope scope) {
    (void)scene;
    std::lock_guard<std::recursive_mutex> guard(authoringDocument_.GetMutex());
    outCode = "OK";
    auto& material = authoringDocument_.EditMaterial();
    auto* graph = material.ActiveGraph();
    if (!authoringDocument_.HasMaterial() || graph == nullptr || graph->nodes.empty()) {
        outCode = "GRAPH_EMPTY";
        outMessage = TEXT::Localize("material.layout.empty");
        return false;
    }
    std::vector<std::string> selection;
    if (scope == MaterialGraphLayoutScope::Selection) {
        selection = selectedGraphNodeIds_;
        if (selection.empty() && !selectedGraphNodeId_.empty())
            selection.push_back(selectedGraphNodeId_);
        if (selection.empty()) {
            outCode = "SELECTION_EMPTY";
            outMessage = TEXT::Localize("material.layout.selectionEmpty");
            return false;
        }
    } else if (scope == MaterialGraphLayoutScope::Overlapping) {
        selection = MATERIAL_GRAPH_UI::FindOverlappingMaterialGraphNodes(*graph, &graphInlineMeasurements_);
        graphOverlappingNodeIds_.clear();
        if (selection.empty()) {
            outMessage = TEXT::Localize("material.layout.unchanged");
            return true;
        }
    }
    MaterialAssetData before = material;
    const bool changed = MATERIAL_GRAPH_UI::AutoLayoutMaterialGraph(*graph, selection, &graphInlineMeasurements_);
    if (changed) {
        authoringDocument_.CommitMaterial(std::move(before), "Arrange material graph");
    }
    graphFrameRequested_ = scope == MaterialGraphLayoutScope::All;
    if (scope == MaterialGraphLayoutScope::All) {
        graphOverlappingNodeIds_.clear();
    }
    outMessage = TEXT::Localize(changed ? "material.layout.done" : "material.layout.unchanged");
    return true;
}

void ModelMaterialWorkspaceController::FrameMaterialGraph(bool selection, const MATH::Vec2& viewportSize) noexcept {
    if (!authoringDocument_.HasMaterial()) {
        return;
    }
    MaterialAssetData& source = authoringDocument_.EditMaterial();
    MaterialGraphData* graph = source.ActiveGraph();
    if (graph == nullptr || graph->nodes.empty()) {
        return;
    }
    float minX = (std::numeric_limits<float>::max)(), minY = minX;
    float maxX = -minX, maxY = -minX;
    bool found = false;
    for (const auto& node : graph->nodes) {
        if (selection && !IsGraphNodeSelected(node.id) && node.id != selectedGraphNodeId_)
            continue;
        const auto size = MATERIAL_GRAPH_UI::NodeLayoutSize(*graph, node, &graphInlineMeasurements_);
        minX = (std::min)(minX, node.position.x);
        minY = (std::min)(minY, node.position.y);
        maxX = (std::max)(maxX, node.position.x + size.x);
        maxY = (std::max)(maxY, node.position.y + size.y);
        found = true;
    }
    if (found)
        NodeGraphCanvas::FrameBounds(graphCanvas_, viewportSize, {minX, minY}, {maxX, maxY}, 80.0f,
                                     MATERIAL_GRAPH_UI::kCanvasMinimumZoom,
                                     selection ? 1.0f : MATERIAL_GRAPH_UI::kCanvasMaximumZoom);
}

void ModelMaterialWorkspaceController::SetSelectedGraphNodesCollapsed(bool collapsed) noexcept {
    if (!selectedGraphNodeIds_.empty()) {
        for (const std::string& id : selectedGraphNodeIds_) {
            if (collapsed) {
                collapsedGraphNodeIds_.insert(id);
            } else {
                collapsedGraphNodeIds_.erase(id);
            }
        }
    } else if (!selectedGraphNodeId_.empty()) {
        if (collapsed) {
            collapsedGraphNodeIds_.insert(selectedGraphNodeId_);
        } else {
            collapsedGraphNodeIds_.erase(selectedGraphNodeId_);
        }
    }
}

void ModelMaterialWorkspaceController::SetAllGraphNodesCollapsed(bool collapsed) noexcept {
    if (!authoringDocument_.HasMaterial()) {
        return;
    }
    MaterialAssetData& source = authoringDocument_.EditMaterial();
    MaterialGraphData* graph = source.ActiveGraph();
    if (graph == nullptr) {
        return;
    }
    if (collapsed) {
        for (const MaterialGraphNodeData& node : graph->nodes) {
            collapsedGraphNodeIds_.insert(node.id);
        }
    } else {
        collapsedGraphNodeIds_.clear();
    }
}

} // namespace HIKARI::EDITOR

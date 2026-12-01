#include "Editor/Workspaces/ModelMaterial/HIKARI_ModelMaterialGraphUi.h"

#include <algorithm>

#include "Assets/Material/Graph/HIKARI_MaterialGraphValidation.h"

namespace HIKARI::EDITOR::MATERIAL_GRAPH_UI {

void NodeInlineMeasurements::Record(const MaterialGraphNodeData& node, NodeInlineMeasurement measurement) {
    heightByKind_[node.kind.value] = measurement.height;
    byNode_[node.id] = std::move(measurement);
}

const NodeInlineMeasurement* NodeInlineMeasurements::Find(std::string_view nodeId) const noexcept {
    const auto found = byNode_.find(std::string(nodeId));
    return found == byNode_.end() ? nullptr : &found->second;
}

std::optional<float> NodeInlineMeasurements::FindKindHeight(const MaterialNodeTypeId& kind) const {
    const auto found = heightByKind_.find(kind.value);
    return found == heightByKind_.end() ? std::nullopt : std::optional<float>{found->second};
}

void NodeInlineMeasurements::Clear() noexcept {
    byNode_.clear();
    heightByKind_.clear();
}

bool IsRuntimeDrivenInput(const MaterialNodeTypeId& typeId, std::string_view pin) noexcept {
    return IsMaterialGraphRuntimeGeneratedInput(typeId, pin);
}

bool IsInlineOwnedInput(const MaterialNodeTypeId& typeId, std::string_view pin) noexcept {
    MaterialNodeKind kind{};
    if (!TryGetBuiltinMaterialNodeKind(typeId, kind)) {
        return false;
    }
    switch (kind) {
    case MaterialNodeKind::PbrSurface:
        return pin == "BaseColor" || pin == "Metallic" || pin == "Roughness" || pin == "Occlusion" ||
               pin == "Emissive" || pin == "Specular" || pin == "SpecularColor";
    case MaterialNodeKind::RampDiffuse:
    case MaterialNodeKind::MultiRampDiffuse: return pin != "Mask";
    case MaterialNodeKind::SpecularBand:
    case MaterialNodeKind::FresnelRim:
    case MaterialNodeKind::Outline: return true;
    case MaterialNodeKind::MatCap: return pin == "Mask";
    case MaterialNodeKind::AnisotropicHair:
    case MaterialNodeKind::FabricSheen: return pin == "Mask" || !IsRuntimeDrivenInput(kind, pin);
    case MaterialNodeKind::EyeLighting:
        // The authored RGBA control texture remains a visible graph socket.
        // Only ViewDirection is supplied by the runtime shading context.
        return false;
    case MaterialNodeKind::CorneaHighlight: return true;
    case MaterialNodeKind::FaceSdf: return pin == "Softness" || pin == "DirectGain";
    case MaterialNodeKind::SkinLighting:
    case MaterialNodeKind::HybridLighting: return pin != "DiffuseResponse";
    case MaterialNodeKind::ModuleShading: return true;
    case MaterialNodeKind::HairShadow: return pin != "DiffuseResponse";
    default: return false;
    }
}

size_t CountNodeInputRows(const MaterialNodeTypeId& typeId, const std::vector<std::string_view>& inputs,
                          bool inlineControls) noexcept {
    return inlineControls ? static_cast<size_t>(std::count_if(
                                inputs.begin(), inputs.end(),
                                [&typeId](std::string_view pin) { return !IsInlineOwnedInput(typeId, pin); }))
                          : inputs.size();
}

std::vector<float> BuildNodeInputVerticalOffsets(const MaterialNodeTypeId& typeId,
                                                 const std::vector<std::string_view>& inputs, float inlineBlockHeight,
                                                 bool inlineControls, const NodeInlineMeasurement* measured) {
    std::vector<float> offsets{};
    offsets.reserve(inputs.size());
    const size_t inlineCount = inputs.size() - CountNodeInputRows(typeId, inputs, inlineControls);
    const float inlineTop = kHeaderHeight + kInlineTopPadding;
    const float inlineContent = (std::max)(inlineBlockHeight - kInlineTopPadding - kInlineBottomPadding, 1.0f);
    const float rowsTop = kHeaderHeight + inlineBlockHeight + kNodePadding;
    const auto measuredCenter = [measured](std::string_view pin) -> std::optional<float> {
        if (measured == nullptr) {
            return std::nullopt;
        }
        const auto row = std::find_if(measured->pinCenters.begin(), measured->pinCenters.end(),
                                      [pin](const auto& entry) { return entry.first == pin; });
        return row == measured->pinCenters.end() ? std::nullopt : std::optional<float>{row->second};
    };
    const float evenStep = inlineContent / static_cast<float>((std::max)(inlineCount, size_t{1u}));
    size_t inlineIndex = 0u;
    size_t rowIndex = 0u;
    for (const std::string_view pin : inputs) {
        if (inlineControls && IsInlineOwnedInput(typeId, pin)) {
            // 内联の行の中心に合わせる。実測が無い引脚は内联区を等分した位置。
            const std::optional<float> center = measuredCenter(pin);
            offsets.push_back(inlineTop + center.value_or((static_cast<float>(inlineIndex) + 0.5f) * evenStep));
            ++inlineIndex;
        } else {
            offsets.push_back(rowsTop + (static_cast<float>(rowIndex++) + 0.5f) * kPinRowHeight);
        }
    }
    return offsets;
}

NodeGeometry ResolveNodeGeometry(const MaterialGraphData& graph, const MaterialGraphNodeData& node, bool collapsed,
                                 const NodeInlineMeasurements* measurements) {
    NodeGeometry geometry{};
    geometry.inputs = InputPins(node);
    geometry.outputs = GetMaterialGraphNodeOutputPins(node);
    if (collapsed) {
        std::erase_if(geometry.inputs,
                      [&](std::string_view pin) { return !PinHasConnection(graph, node.id, pin, false); });
        std::erase_if(geometry.outputs,
                      [&](std::string_view pin) { return !PinHasConnection(graph, node.id, pin, true); });
    }
    const NodeInlineMeasurement* measured = measurements != nullptr ? measurements->Find(node.id) : nullptr;
    // 内联区の高さ：実測 > 同じ種類の最後の実測 > 推定。畳んだ節には内联区が無い。
    const float estimated = collapsed ? 0.0f : NodeInlineHeight(node.kind);
    if (estimated > 0.0f) {
        const std::optional<float> kindHeight =
            measurements != nullptr ? measurements->FindKindHeight(node.kind) : std::nullopt;
        if (measured != nullptr && measured->height > 0.0f) {
            geometry.inlineBlockHeight = kInlineTopPadding + measured->height + kInlineBottomPadding;
        } else if (kindHeight.has_value() && *kindHeight > 0.0f) {
            geometry.inlineBlockHeight = kInlineTopPadding + *kindHeight + kInlineBottomPadding;
        } else {
            geometry.inlineBlockHeight = estimated;
        }
    }
    const bool inlineControls = geometry.inlineBlockHeight > 0.0f;
    const size_t inputRows = CountNodeInputRows(node.kind, geometry.inputs, inlineControls);
    const size_t rows = (std::max)(size_t{1u}, (std::max)(inputRows, geometry.outputs.size()));
    const float rowsTop = kHeaderHeight + geometry.inlineBlockHeight + kNodePadding;
    geometry.size = {kNodeWidth, rowsTop + static_cast<float>(rows) * kPinRowHeight};
    geometry.inputY =
        BuildNodeInputVerticalOffsets(node.kind, geometry.inputs, geometry.inlineBlockHeight, inlineControls, measured);
    geometry.outputY.reserve(geometry.outputs.size());
    for (size_t index = 0u; index < geometry.outputs.size(); ++index) {
        geometry.outputY.push_back(rowsTop + (static_cast<float>(index) + 0.5f) * kPinRowHeight);
    }
    return geometry;
}

NodeCardPresentation ResolveNodeCardPresentation(const MaterialGraphData& graph, const MaterialGraphNodeData& node,
                                                 float zoom, bool collapsed,
                                                 const NodeInlineMeasurements* measurements) {
    NodeCardPresentation result{};
    result.collapsed = collapsed;
    result.detail = collapsed || zoom < 0.48f            ? NodeCardDetail::Overview
                    : zoom >= kInlineControlsMinimumZoom ? NodeCardDetail::Authoring
                                                         : NodeCardDetail::Compact;
    result.geometry = ResolveNodeGeometry(graph, node, collapsed, measurements);
    result.drawsInlineControls = result.detail == NodeCardDetail::Authoring && result.geometry.inlineBlockHeight > 0.0f;
    const bool inlineControls = result.geometry.inlineBlockHeight > 0.0f;
    result.inputVisible.reserve(result.geometry.inputs.size());
    for (const std::string_view pin : result.geometry.inputs) {
        // 編集：すべて。中間：内联が持つ未接続の引脚は隠す。遠景：接続のある引脚だけ（畳んだ節は元から接続だけ）。
        const bool connected = PinHasConnection(graph, node.id, pin, false);
        const bool inlineOwned = inlineControls && IsInlineOwnedInput(node.kind, pin);
        result.inputVisible.push_back(
            result.detail == NodeCardDetail::Authoring ||
            (result.detail == NodeCardDetail::Compact ? !inlineOwned || connected : connected));
    }
    result.outputVisible.reserve(result.geometry.outputs.size());
    for (const std::string_view pin : result.geometry.outputs) {
        result.outputVisible.push_back(result.detail != NodeCardDetail::Overview ||
                                       PinHasConnection(graph, node.id, pin, true));
    }
    return result;
}

} // namespace HIKARI::EDITOR::MATERIAL_GRAPH_UI

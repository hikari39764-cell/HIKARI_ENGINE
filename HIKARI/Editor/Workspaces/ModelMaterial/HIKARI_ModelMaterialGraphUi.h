#pragma once

#include <cstdint>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Editor/Workspaces/ModelMaterial/HIKARI_ModelMaterialGraphMeasurement.h"
#include "RenderContracts/Material/HIKARI_MaterialAssetData.h"
#include "RenderContracts/Material/HIKARI_MaterialGraphQuery.h"
#include "Assets/Material/Graph/HIKARI_MaterialGraphValidation.h"
#include "Core/Math/HIKARI_Math3D.h"

#include "imgui.h"

namespace HIKARI::EDITOR::MATERIAL_GRAPH_UI {

inline constexpr float kNodeWidth = 300.0f;
inline constexpr float kHeaderHeight = 34.0f;
inline constexpr float kPinRowHeight = 22.0f;
inline constexpr float kNodePadding = 9.0f;
inline constexpr float kCanvasMinimumZoom = 0.35f;
inline constexpr float kCanvasMaximumZoom = 1.35f;
inline constexpr float kInlineControlsMinimumZoom = 0.78f;
inline constexpr float kInlineControlRowHeight = 25.0f;
inline constexpr float kInlineControlSafetyPadding = 24.0f;
// 内联区の上下と左右の余白（図の座標）。
inline constexpr float kInlineTopPadding = 5.0f;
inline constexpr float kInlineBottomPadding = 6.0f;
inline constexpr float kInlineSidePadding = 10.0f;
// 自動整列の間隔（図の座標）。新しい節を置く時もこの値で隙間を取る。
inline constexpr float kLayoutColumnGap = 100.0f;
inline constexpr float kLayoutRowGap = 54.0f;

inline std::string JoinPins(const std::vector<std::string_view>& pins, std::string_view fallback) {
    if (pins.empty()) {
        return std::string(fallback);
    }
    std::string result;
    for (const std::string_view pin : pins) {
        if (!result.empty()) {
            result += ", ";
        }
        result += pin;
    }
    return result;
}

inline std::optional<MaterialValueType> ParseMaterialValueType(const std::string& input) {
    std::string normalized = input;
    for (char& c : normalized) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    if (normalized == "float1" || normalized == "f1" || normalized == "scalar" || normalized == "1") {
        return MaterialValueType::Float1;
    }
    if (normalized == "float2" || normalized == "f2" || normalized == "vector2" || normalized == "vec2" ||
        normalized == "2") {
        return MaterialValueType::Float2;
    }
    if (normalized == "float3" || normalized == "f3" || normalized == "vector3" || normalized == "vec3" ||
        normalized == "3") {
        return MaterialValueType::Float3;
    }
    if (normalized == "float4" || normalized == "f4" || normalized == "vector4" || normalized == "vec4" ||
        normalized == "color" || normalized == "rgba" || normalized == "4") {
        return MaterialValueType::Float4;
    }
    return std::nullopt;
}

struct NodeInlineLayoutSpec {
    uint32_t rowCount = 0u;
    float fixedHeight = 0.0f;
};

// 節の枠と引脚の位置（図の座標、節の左上が原点）。画面の拡縮に依らず、整列も描画も同じ値を使う。
struct NodeGeometry {
    MATH::Vec2 size{};
    // 見出しの下から引脚の行の前まで（上下の余白を含む）。
    float inlineBlockHeight = 0.0f;
    std::vector<std::string_view> inputs{};
    std::vector<std::string_view> outputs{};
    std::vector<float> inputY{};
    std::vector<float> outputY{};
};

struct NodeCollapseControlResult {
    bool toggled = false;
    bool capturesPointer = false;
};

bool DrawCompactMaterialValue(MaterialValueData& value, bool color);
NodeCollapseControlResult DrawNodeCollapseControl(const MATH::Vec2& topRight, float screenScale, bool collapsed);
void DrawPendingLink(const MATH::Vec2& start, const MATH::Vec2& end, float zoom, uint32_t color);

enum class NodeCardDetail : uint8_t {
    Overview,
    Compact,
    Authoring,
};

// 枠は拡縮に依らず（geometry）、詳細度は何を描くかだけを決める。
struct NodeCardPresentation {
    NodeGeometry geometry{};
    // geometry.inputs / outputs と同じ並び。この詳細度で描く引脚。
    std::vector<bool> inputVisible{};
    std::vector<bool> outputVisible{};
    NodeCardDetail detail = NodeCardDetail::Overview;
    bool collapsed = false;
    // 内联の操作部品を描く（畳んでいない・編集の詳細度・部品がある）。
    bool drawsInlineControls = false;
};

std::vector<std::string_view> InputPins(const MaterialNodeTypeId& typeId);
std::vector<std::string_view> InputPins(const MaterialGraphNodeData& node);

bool InputUsesParameterDefault(const MaterialGraphData& graph, const MaterialGraphNodeData& node, std::string_view pin,
                               std::string_view parameterId);

bool InputUsesResourceDefault(const MaterialGraphData& graph, const MaterialGraphNodeData& node, std::string_view pin,
                              std::string_view resourceId);

bool LooksLikeColor(std::string_view displayName, std::string_view id);
bool DrawMaterialValueTypeCombo(MaterialValueType& valueType);
bool DrawMaterialNodeTypeControl(MaterialGraphNodeData& node, MaterialGraphParameterData* parameter);
// 分組の画面上の矩形（所属する節の外枠から作る）。タイトル帯は上端から titleBottom まで。
struct MaterialGraphGroupRect {
    size_t index = 0u;
    ImVec2 minimum{};
    ImVec2 maximum{};
    float titleBottom = 0.0f;
};
std::vector<MaterialGraphGroupRect> LayoutMaterialGraphGroups(
    const MaterialGraphData& graph, const std::unordered_map<std::string, ImVec4>& screenBounds, float zoom);
// renamingGroupId の分組は名前を描かない（入力欄が重なる）。
void DrawMaterialGraphGroups(ImDrawList* drawList, const MaterialGraphData& graph,
                             const std::vector<MaterialGraphGroupRect>& rects, float zoom,
                             std::string_view renamingGroupId = {});
bool IsRuntimeDrivenInput(const MaterialNodeTypeId& typeId, std::string_view pin) noexcept;
bool IsInlineOwnedInput(const MaterialNodeTypeId& typeId, std::string_view pin) noexcept;
NodeGeometry ResolveNodeGeometry(const MaterialGraphData& graph, const MaterialGraphNodeData& node, bool collapsed,
                                 const NodeInlineMeasurements* measurements = nullptr);
NodeCardPresentation ResolveNodeCardPresentation(const MaterialGraphData& graph, const MaterialGraphNodeData& node,
                                                 float zoom, bool collapsed,
                                                 const NodeInlineMeasurements* measurements = nullptr);
size_t CountNodeInputRows(const MaterialNodeTypeId& typeId, const std::vector<std::string_view>& inputs,
                          bool inlineControls) noexcept;
// 引脚の中心の、節の上端からの距離（図の座標）。内联が持つ引脚は measured の行の中心に合わせる。
std::vector<float> BuildNodeInputVerticalOffsets(const MaterialNodeTypeId& typeId,
                                                 const std::vector<std::string_view>& inputs, float inlineBlockHeight,
                                                 bool inlineControls, const NodeInlineMeasurement* measured);
uint32_t NodeHeaderColor(const MaterialNodeTypeId& typeId) noexcept;
// 引脚の名前から決める色（値の型が引けない時の代わり）。
uint32_t PinColor(std::string_view pin) noexcept;
uint32_t PinTypeColor(MaterialValueType type) noexcept;
// 節の定義から引いた引脚の値の型。引けなければ nullopt。
std::optional<MaterialValueType> NodePinValueType(const MaterialGraphData& graph, const MaterialGraphNodeData& node,
                                                  std::string_view pin, bool output);
// 値の型の色。型が引けない引脚は名前の色。
uint32_t NodePinColor(const MaterialGraphData& graph, const MaterialGraphNodeData& node, std::string_view pin,
                      bool output);
float NodeInlineHeight(const MaterialNodeTypeId& typeId) noexcept;
NodeInlineLayoutSpec ResolveNodeInlineLayoutSpec(const MaterialNodeTypeId& typeId) noexcept;
bool PinHasConnection(const MaterialGraphData& graph, std::string_view nodeId, std::string_view pin,
                      bool output) noexcept;
// 節の枠の大きさ（図の座標。画面の大きさは拡縮を掛けるだけ）。
MATH::Vec2 NodeLayoutSize(const MaterialGraphData& graph, const MaterialGraphNodeData& node,
                          const NodeInlineMeasurements* measurements = nullptr);
// selection が空なら全体を、あれば選んだ節だけを並べ直す（選択外の節は動かさない）。
// measurements があれば枠の高さと引脚の位置に実測を使う。
bool AutoLayoutMaterialGraph(MaterialGraphData& graph, const std::vector<std::string>& selection = {},
                             const NodeInlineMeasurements* measurements = nullptr);
// 枠が重なっている節（外枠の交差面積が正。同じ位置も含む）。graph.nodes の並び。
std::vector<std::string> FindOverlappingMaterialGraphNodes(const MaterialGraphData& graph,
                                                           const NodeInlineMeasurements* measurements = nullptr);
// nodeId 以外の節と重ならない最初の位置（preferred から下へずらす）。
MATH::Vec2 FindFreeMaterialNodePosition(const MaterialGraphData& graph, std::string_view nodeId, MATH::Vec2 preferred,
                                        const NodeInlineMeasurements* measurements = nullptr);
// excludeNodeId 以外の節の外枠の下で、左を揃えた位置（節が無ければ既定の位置）。
MATH::Vec2 MaterialGraphBelowPosition(const MaterialGraphData& graph, std::string_view excludeNodeId,
                                      const NodeInlineMeasurements* measurements = nullptr);
bool HitNodeAuthoringControls(const MATH::Vec2& pointer, const MATH::Vec2& minimum, const MATH::Vec2& maximum,
                              float headerHeight, float inlineHeight) noexcept;
MaterialGraphResourceData* FindRampResource(MaterialGraphData& graph, const MaterialGraphNodeData& node) noexcept;
void DrawRampStrip(const MaterialRampData& ramp, float width, float height);

MaterialValueType DefaultNodeValueType(const MaterialNodeTypeId& typeId) noexcept;
std::string_view NodeMathSubgroup(MaterialNodeKind kind);
std::string NodeDisplayName(const MaterialNodeTypeId& typeId);
std::string_view NodeCategory(const MaterialNodeTypeId& typeId) noexcept;

} // namespace HIKARI::EDITOR::MATERIAL_GRAPH_UI

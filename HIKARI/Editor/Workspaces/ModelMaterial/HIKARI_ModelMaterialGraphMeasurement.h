#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "RenderContracts/Material/HIKARI_MaterialGraphData.h"

namespace HIKARI::EDITOR::MATERIAL_GRAPH_UI {

// 内联区の実測（図の座標）。描いた後の高さと、引脚に対応する行の中心（内联区の上端から）。
struct NodeInlineMeasurement {
    float height = 0.0f;
    std::vector<std::pair<std::string, float>> pinCenters{};
};

// 節ごとの実測の置き場。次のフレームの枠・引脚の位置・自動整列が、推定より先にこれを使う。
// 実測が無い節は、同じ種類の最後の実測の高さを、それも無ければ推定（NodeInlineHeight）を使う。
class NodeInlineMeasurements final {
public:
    void Record(const MaterialGraphNodeData& node, NodeInlineMeasurement measurement);
    const NodeInlineMeasurement* Find(std::string_view nodeId) const noexcept;
    std::optional<float> FindKindHeight(const MaterialNodeTypeId& kind) const;
    void Clear() noexcept;

private:
    std::unordered_map<std::string, NodeInlineMeasurement> byNode_{};
    std::unordered_map<std::string, float> heightByKind_{};
};

} // namespace HIKARI::EDITOR::MATERIAL_GRAPH_UI

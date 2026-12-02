#include "Editor/Workspaces/ModelMaterial/HIKARI_ModelMaterialGraphUi.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <numeric>
#include <unordered_set>

#include "Editor/NodeGraph/HIKARI_NodeGraphCanvas.h"

namespace HIKARI::EDITOR::MATERIAL_GRAPH_UI {
namespace {
constexpr float kColumnGap = kLayoutColumnGap;
constexpr float kRowGap = kLayoutRowGap;
constexpr float kIslandGap = 120.0f;
constexpr float kGroupPadding = 32.0f;
constexpr int kSweepRounds = 2;
const MATH::Vec2 kDefaultOrigin{40.0f, 40.0f};

struct Box {
    MATH::Vec2 position{}, size{};
};
// 一本の線。fromY / toY は、それぞれの箱の上端から引脚の中心までの距離。
struct Link {
    size_t from = 0u;
    size_t to = 0u;
    float fromY = 0.0f;
    float toY = 0.0f;
};
using Links = std::vector<Link>;

float Median(std::vector<float> values) {
    if (values.empty()) {
        return 0.0f;
    }
    std::sort(values.begin(), values.end());
    const size_t half = values.size() / 2u;
    return values.size() % 2u == 1u ? values[half] : (values[half - 1u] + values[half]) * 0.5f;
}

// 出力から遠い順に左へ並べる。分層は「出力への最長距離」、列内の順は両側の重心、縦は下流の引脚の高さに合わせる。
// 結果はグラフの節の並びだけで決まり、今の位置には依らない。壊れた循環も有限回で配置し、接続自体は変更しない。
void ArrangeBoxes(std::vector<Box>& boxes, const Links& links) {
    const size_t count = boxes.size();
    Links valid;
    for (const Link& link : links) {
        if (link.from < count && link.to < count && link.from != link.to) {
            valid.push_back(link);
        }
    }
    std::vector<std::vector<size_t>> outgoing(count), adjacent(count);
    for (size_t index = 0u; index < valid.size(); ++index) {
        outgoing[valid[index].from].push_back(index);
        adjacent[valid[index].from].push_back(valid[index].to);
        adjacent[valid[index].to].push_back(valid[index].from);
    }
    // 出力（下流のない節）からの最長距離。循環の戻り辺は無視する。
    std::vector<int> rank(count, 0), state(count, 0);
    const std::function<void(size_t)> visit = [&](size_t node) {
        state[node] = 1;
        int best = 0;
        for (const size_t linkIndex : outgoing[node]) {
            const size_t next = valid[linkIndex].to;
            if (state[next] == 1) {
                continue;
            }
            if (state[next] == 0) {
                visit(next);
            }
            best = (std::max)(best, rank[next] + 1);
        }
        rank[node] = best;
        state[node] = 2;
    };
    for (size_t node = 0u; node < count; ++node) {
        if (state[node] == 0) {
            visit(node);
        }
    }
    // 戻り辺（順位が下流側より低い辺）は、順序と縦位置の計算に使わない。
    std::vector<std::vector<size_t>> forwardOut(count), forwardIn(count);
    for (size_t index = 0u; index < valid.size(); ++index) {
        if (rank[valid[index].from] > rank[valid[index].to]) {
            forwardOut[valid[index].from].push_back(index);
            forwardIn[valid[index].to].push_back(index);
        }
    }

    std::vector<bool> visited(count, false);
    float islandTop = 0.0f;
    for (size_t seed = 0u; seed < count; ++seed) {
        if (visited[seed]) {
            continue;
        }
        std::vector<size_t> component{seed};
        visited[seed] = true;
        for (size_t cursor = 0u; cursor < component.size(); ++cursor) {
            for (const size_t next : adjacent[component[cursor]]) {
                if (!visited[next]) {
                    visited[next] = true;
                    component.push_back(next);
                }
            }
        }
        std::sort(component.begin(), component.end());
        int maxRank = 0;
        for (const size_t node : component) {
            maxRank = (std::max)(maxRank, rank[node]);
        }
        std::vector<std::vector<size_t>> columns(static_cast<size_t>(maxRank) + 1u);
        for (const size_t node : component) {
            columns[static_cast<size_t>(rank[node])].push_back(node);
        }
        std::vector<size_t> order(count, 0u);
        const auto refreshOrder = [&](size_t column) {
            for (size_t index = 0u; index < columns[column].size(); ++index) {
                order[columns[column][index]] = index;
            }
        };
        for (size_t column = 0u; column < columns.size(); ++column) {
            refreshOrder(column);
        }
        // 列内の順：相手の列での位置（順序＋引脚の高さの割合）の平均。同点は元の並びのまま。
        const auto position = [&](size_t node, float pinY) {
            const float fraction = boxes[node].size.y > 0.0f ? std::clamp(pinY / boxes[node].size.y, 0.0f, 1.0f) : 0.5f;
            return (static_cast<float>(order[node]) + fraction) /
                   static_cast<float>(columns[static_cast<size_t>(rank[node])].size());
        };
        const auto sortColumn = [&](size_t column, bool towardOutput) {
            std::vector<std::pair<float, size_t>> keyed;
            for (const size_t node : columns[column]) {
                const auto& edges = towardOutput ? forwardOut[node] : forwardIn[node];
                float sum = 0.0f;
                for (const size_t linkIndex : edges) {
                    const Link& link = valid[linkIndex];
                    sum += towardOutput ? position(link.to, link.toY) : position(link.from, link.fromY);
                }
                const float own = (static_cast<float>(order[node]) + 0.5f) / static_cast<float>(columns[column].size());
                keyed.emplace_back(edges.empty() ? own : sum / static_cast<float>(edges.size()), node);
            }
            std::stable_sort(keyed.begin(), keyed.end(),
                             [](const auto& lhs, const auto& rhs) { return lhs.first < rhs.first; });
            for (size_t index = 0u; index < keyed.size(); ++index) {
                columns[column][index] = keyed[index].second;
            }
            refreshOrder(column);
        };
        const size_t lastColumn = columns.size() - 1u;
        for (int round = 0; round < kSweepRounds; ++round) {
            for (size_t column = 1u; column <= lastColumn; ++column) {
                sortColumn(column, true);
            }
            for (size_t column = lastColumn; column-- > 0u;) {
                sortColumn(column, false);
            }
        }
        for (size_t column = 1u; column <= lastColumn; ++column) {
            sortColumn(column, true);
        }

        // 縦：出力の列から、下流の引脚の高さに合わせて置き、下へ押し広げ、列ごとに平均のずれが最小になる所へ寄せる。
        std::vector<float> top(count, 0.0f);
        float cursor = 0.0f;
        for (const size_t node : columns[0]) {
            top[node] = cursor;
            cursor += boxes[node].size.y + kRowGap;
        }
        for (size_t column = 1u; column <= lastColumn; ++column) {
            std::vector<float> desired;
            desired.reserve(columns[column].size());
            for (const size_t node : columns[column]) {
                std::vector<float> wanted;
                for (const size_t linkIndex : forwardOut[node]) {
                    const Link& link = valid[linkIndex];
                    wanted.push_back(top[link.to] + link.toY - link.fromY);
                }
                desired.push_back(Median(std::move(wanted)));
            }
            float bottom = -(std::numeric_limits<float>::max)();
            float deviation = 0.0f;
            for (size_t index = 0u; index < columns[column].size(); ++index) {
                const size_t node = columns[column][index];
                top[node] = (std::max)(desired[index], bottom);
                bottom = top[node] + boxes[node].size.y + kRowGap;
                deviation += desired[index] - top[node];
            }
            const float shift = deviation / static_cast<float>(columns[column].size());
            for (const size_t node : columns[column]) {
                top[node] += shift;
            }
        }

        // 横：出力の列を右端にして、左へ。列の幅は最も広い節、間は kColumnGap。節は列の右端に揃える。
        std::vector<float> right(columns.size(), 0.0f);
        float edge = 0.0f;
        for (size_t column = 0u; column < columns.size(); ++column) {
            float width = 0.0f;
            for (const size_t node : columns[column]) {
                width = (std::max)(width, boxes[node].size.x);
            }
            right[column] = edge;
            edge -= width + kColumnGap;
        }
        float minX = (std::numeric_limits<float>::max)(), minY = minX;
        float maxY = -(std::numeric_limits<float>::max)();
        for (const size_t node : component) {
            boxes[node].position.x = right[static_cast<size_t>(rank[node])] - boxes[node].size.x;
            boxes[node].position.y = top[node];
            minX = (std::min)(minX, boxes[node].position.x);
            minY = (std::min)(minY, boxes[node].position.y);
            maxY = (std::max)(maxY, boxes[node].position.y + boxes[node].size.y);
        }
        for (const size_t node : component) {
            boxes[node].position.x -= minX;
            boxes[node].position.y += islandTop - minY;
        }
        islandTop += maxY - minY + kIslandGap;
    }
}

// 箱の配置が、固定の節（isFixed が偽の節＝動かす側ではない）と重ならない最小の下げ量。
float CollisionOffset(const MaterialGraphData& graph, const std::vector<Box>& boxes,
                      const std::function<bool(const MaterialGraphNodeData&)>& isMoved,
                      const NodeInlineMeasurements* measurements, float margin) {
    float offset = 0.0f;
    for (size_t pass = 0u; pass <= graph.nodes.size(); ++pass) {
        float nextOffset = offset;
        for (const MaterialGraphNodeData& other : graph.nodes) {
            if (isMoved(other) || !std::isfinite(other.position.x) || !std::isfinite(other.position.y)) {
                continue;
            }
            const MATH::Vec2 size = NodeLayoutSize(graph, other, measurements);
            for (const Box& box : boxes) {
                if (box.position.x < other.position.x + size.x + margin &&
                    box.position.x + box.size.x + margin > other.position.x &&
                    box.position.y + offset < other.position.y + size.y + margin &&
                    box.position.y + offset + box.size.y + margin > other.position.y) {
                    nextOffset = (std::max)(nextOffset, other.position.y + size.y + margin - box.position.y);
                }
            }
        }
        if (nextOffset == offset) {
            break;
        }
        offset = nextOffset;
    }
    return offset;
}
} // namespace

MATH::Vec2 NodeLayoutSize(const MaterialGraphData& graph, const MaterialGraphNodeData& node,
                          const NodeInlineMeasurements* measurements) {
    return ResolveNodeGeometry(graph, node, false, measurements).size;
}

bool AutoLayoutMaterialGraph(MaterialGraphData& graph, const std::vector<std::string>& selection,
                             const NodeInlineMeasurements* measurements) {
    const std::unordered_set<std::string> selected(selection.begin(), selection.end());
    // 並びは graph.nodes のまま（同点の判定もこの並び）。
    std::vector<MaterialGraphNodeData*> nodes;
    for (MaterialGraphNodeData& node : graph.nodes) {
        if (selection.empty() || selected.contains(node.id)) {
            nodes.push_back(&node);
        }
    }
    if (nodes.empty()) {
        return false;
    }
    std::unordered_map<std::string, size_t> index;
    std::vector<NodeGeometry> geometries;
    std::vector<Box> boxes;
    for (size_t i = 0u; i < nodes.size(); ++i) {
        index.emplace(nodes[i]->id, i);
        geometries.push_back(ResolveNodeGeometry(graph, *nodes[i], false, measurements));
        boxes.push_back({{}, geometries.back().size});
    }
    // 引脚の中心の高さ（節の上端から）。定義に無い引脚は節の真ん中。
    const auto pinY = [&](size_t node, const std::string& pin, bool output) {
        const NodeGeometry& geometry = geometries[node];
        const auto& pins = output ? geometry.outputs : geometry.inputs;
        const auto& ys = output ? geometry.outputY : geometry.inputY;
        for (size_t at = 0u; at < pins.size(); ++at) {
            if (pins[at] == pin) {
                return ys[at];
            }
        }
        return geometry.size.y * 0.5f;
    };
    Links links;
    for (const MaterialGraphEdgeData& edge : graph.edges) {
        const auto a = index.find(edge.sourceNodeId), b = index.find(edge.targetNodeId);
        if (a != index.end() && b != index.end()) {
            links.push_back(
                {a->second, b->second, pinY(a->second, edge.sourcePin, true), pinY(b->second, edge.targetPin, false)});
        }
    }
    // グループの重複所属は同じ配置ブロックとして扱う。
    std::vector<size_t> parents(nodes.size());
    std::iota(parents.begin(), parents.end(), size_t{0});
    const auto root = [&](size_t id) {
        while (parents[id] != id)
            id = parents[id];
        return id;
    };
    std::vector<bool> grouped(nodes.size(), false);
    for (const MaterialGraphGroupData& group : graph.groups) {
        size_t first = nodes.size();
        for (const std::string& id : group.nodeIds) {
            const auto found = index.find(id);
            if (found == index.end())
                continue;
            grouped[found->second] = true;
            if (first == nodes.size())
                first = found->second;
            const size_t a = root(first), b = root(found->second);
            parents[(std::max)(a, b)] = (std::min)(a, b);
        }
    }
    std::map<size_t, std::vector<size_t>> clusters;
    for (size_t i = 0u; i < nodes.size(); ++i)
        clusters[root(i)].push_back(i);
    // 各ブロック（グループか単独の節）の中を並べ、ブロックを一つの箱として全体を並べる。
    std::vector<size_t> blockIndex(nodes.size());
    std::vector<Box> blocks;
    std::vector<float> blockPadding;
    for (const auto& [key, ids] : clusters) {
        std::unordered_map<size_t, size_t> localIndex;
        std::vector<Box> local;
        for (const size_t id : ids) {
            blockIndex[id] = blocks.size();
            localIndex[id] = local.size();
            local.push_back(boxes[id]);
        }
        Links localLinks;
        for (const Link& link : links)
            if (localIndex.contains(link.from) && localIndex.contains(link.to))
                localLinks.push_back({localIndex[link.from], localIndex[link.to], link.fromY, link.toY});
        ArrangeBoxes(local, localLinks);
        const bool anyGrouped = std::any_of(ids.begin(), ids.end(), [&](size_t id) { return grouped[id]; });
        const float padding = anyGrouped ? kGroupPadding : 0.0f;
        Box block;
        for (size_t i = 0u; i < ids.size(); ++i) {
            boxes[ids[i]].position = {local[i].position.x + padding, local[i].position.y + padding};
            block.size.x = (std::max)(block.size.x, local[i].position.x + local[i].size.x + 2.0f * padding);
            block.size.y = (std::max)(block.size.y, local[i].position.y + local[i].size.y + 2.0f * padding);
        }
        blocks.push_back(block);
        blockPadding.push_back(padding);
    }
    Links blockLinks;
    for (const Link& link : links) {
        if (blockIndex[link.from] == blockIndex[link.to])
            continue;
        // ブロックの上端からの引脚の高さ（ブロックの中で置いた位置を含める）。
        blockLinks.push_back({blockIndex[link.from], blockIndex[link.to], boxes[link.from].position.y + link.fromY,
                              boxes[link.to].position.y + link.toY});
    }
    ArrangeBoxes(blocks, blockLinks);
    MATH::Vec2 minimum{(std::numeric_limits<float>::max)(), (std::numeric_limits<float>::max)()};
    for (size_t i = 0u; i < boxes.size(); ++i) {
        boxes[i].position.x += blocks[blockIndex[i]].position.x;
        boxes[i].position.y += blocks[blockIndex[i]].position.y;
        minimum.x = (std::min)(minimum.x, boxes[i].position.x);
        minimum.y = (std::min)(minimum.y, boxes[i].position.y);
    }
    for (Box& box : boxes) {
        box.position.x -= minimum.x;
        box.position.y -= minimum.y;
    }
    // 置き場所。全体は既定の原点から。選択だけの時は、選択に繋がる選択外の節の隣（下流があればその左、
    // 無ければ上流の右）に、引脚の高さを合わせる。繋がりが無ければ選択の今の左上から。
    MATH::Vec2 anchor = kDefaultOrigin;
    if (!selection.empty()) {
        struct Neighbour {
            float x = 0.0f;
            float y = 0.0f;
        };
        std::vector<Neighbour> feeds, fed;
        float width = 0.0f;
        for (const Box& box : boxes) {
            width = (std::max)(width, box.position.x + box.size.x);
        }
        for (const MaterialGraphEdgeData& edge : graph.edges) {
            const auto from = index.find(edge.sourceNodeId), to = index.find(edge.targetNodeId);
            if ((from != index.end()) == (to != index.end())) {
                continue;
            }
            if (from != index.end()) {
                // 選択の節が、選択外の節へ繋がる：その節の左に置く。
                const MaterialGraphNodeData* target = FindMaterialGraphNode(graph, edge.targetNodeId);
                if (target == nullptr || !std::isfinite(target->position.x) || !std::isfinite(target->position.y))
                    continue;
                const NodeGeometry targetGeometry = ResolveNodeGeometry(graph, *target, false, measurements);
                float targetY = targetGeometry.size.y * 0.5f;
                for (size_t at = 0u; at < targetGeometry.inputs.size(); ++at)
                    if (targetGeometry.inputs[at] == edge.targetPin)
                        targetY = targetGeometry.inputY[at];
                feeds.push_back({target->position.x - kColumnGap - width,
                                 target->position.y + targetY - boxes[from->second].position.y -
                                     pinY(from->second, edge.sourcePin, true)});
            } else {
                // 選択外の節から、選択の節へ繋がる：その節の右に置く。
                const MaterialGraphNodeData* source = FindMaterialGraphNode(graph, edge.sourceNodeId);
                if (source == nullptr || !std::isfinite(source->position.x) || !std::isfinite(source->position.y))
                    continue;
                const NodeGeometry sourceGeometry = ResolveNodeGeometry(graph, *source, false, measurements);
                float sourceY = sourceGeometry.size.y * 0.5f;
                for (size_t at = 0u; at < sourceGeometry.outputs.size(); ++at)
                    if (sourceGeometry.outputs[at] == edge.sourcePin)
                        sourceY = sourceGeometry.outputY[at];
                fed.push_back({source->position.x + sourceGeometry.size.x + kColumnGap,
                               source->position.y + sourceY - boxes[to->second].position.y -
                                   pinY(to->second, edge.targetPin, false)});
            }
        }
        if (!feeds.empty() || !fed.empty()) {
            const std::vector<Neighbour>& chosen = feeds.empty() ? fed : feeds;
            std::vector<float> ys;
            float x = chosen.front().x;
            for (const Neighbour& item : chosen) {
                ys.push_back(item.y);
                // 左に置くなら一番左の相手、右に置くなら一番右の相手に合わせる。
                x = feeds.empty() ? (std::max)(x, item.x) : (std::min)(x, item.x);
            }
            anchor = {x, Median(std::move(ys))};
        } else {
            anchor = {(std::numeric_limits<float>::max)(), (std::numeric_limits<float>::max)()};
            for (const MaterialGraphNodeData* node : nodes) {
                if (std::isfinite(node->position.x))
                    anchor.x = (std::min)(anchor.x, node->position.x);
                if (std::isfinite(node->position.y))
                    anchor.y = (std::min)(anchor.y, node->position.y);
            }
            if (anchor.x == (std::numeric_limits<float>::max)() || anchor.y == (std::numeric_limits<float>::max)())
                anchor = kDefaultOrigin;
        }
    }
    for (Box& box : boxes) {
        box.position.x += anchor.x;
        box.position.y += anchor.y;
    }
    // 選択外は固定。衝突時は選択ブロック全体を下へ移動する。
    if (!selection.empty()) {
        const float offset = CollisionOffset(
            graph, boxes, [&](const MaterialGraphNodeData& node) { return index.contains(node.id); }, measurements,
            kRowGap);
        for (Box& box : boxes)
            box.position.y += offset;
    }
    bool changed = false;
    for (size_t i = 0u; i < nodes.size(); ++i) {
        changed |= nodes[i]->position.x != boxes[i].position.x || nodes[i]->position.y != boxes[i].position.y;
        nodes[i]->position = boxes[i].position;
    }
    for (MaterialGraphGroupData& group : graph.groups) {
        MATH::Vec2 lo{(std::numeric_limits<float>::max)(), (std::numeric_limits<float>::max)()};
        MATH::Vec2 hi{-(std::numeric_limits<float>::max)(), -(std::numeric_limits<float>::max)()};
        bool any = false, affected = selection.empty();
        for (const std::string& id : group.nodeIds) {
            const MaterialGraphNodeData* node = FindMaterialGraphNode(graph, id);
            if (!node)
                continue;
            any = true;
            affected |= selected.contains(id);
            const MATH::Vec2 extent = NodeLayoutSize(graph, *node, measurements);
            lo.x = (std::min)(lo.x, node->position.x);
            lo.y = (std::min)(lo.y, node->position.y);
            hi.x = (std::max)(hi.x, node->position.x + extent.x);
            hi.y = (std::max)(hi.y, node->position.y + extent.y);
        }
        if (!any || !affected)
            continue;
        const MATH::Vec2 position{lo.x - kGroupPadding, lo.y - kGroupPadding};
        const MATH::Vec2 size{hi.x - lo.x + 2 * kGroupPadding, hi.y - lo.y + 2 * kGroupPadding};
        changed |= group.position.x != position.x || group.position.y != position.y || group.size.x != size.x ||
                   group.size.y != size.y;
        group.position = position;
        group.size = size;
    }
    return changed;
}

std::vector<std::string> FindOverlappingMaterialGraphNodes(const MaterialGraphData& graph,
                                                           const NodeInlineMeasurements* measurements) {
    struct Entry {
        size_t index = 0u;
        NodeGraphRect rect{};
    };
    std::vector<Entry> entries;
    for (size_t i = 0u; i < graph.nodes.size(); ++i) {
        const MaterialGraphNodeData& node = graph.nodes[i];
        if (!std::isfinite(node.position.x) || !std::isfinite(node.position.y))
            continue;
        const MATH::Vec2 size = NodeLayoutSize(graph, node, measurements);
        entries.push_back({i, {node.position, {node.position.x + size.x, node.position.y + size.y}}});
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& lhs, const Entry& rhs) {
        return lhs.rect.minimum.x != rhs.rect.minimum.x ? lhs.rect.minimum.x < rhs.rect.minimum.x
                                                        : lhs.index < rhs.index;
    });
    std::vector<bool> overlapping(graph.nodes.size(), false);
    for (size_t i = 0u; i < entries.size(); ++i) {
        for (size_t j = i + 1u; j < entries.size() && entries[j].rect.minimum.x < entries[i].rect.maximum.x; ++j) {
            if (NodeGraphCanvas::RectsOverlap(entries[i].rect, entries[j].rect)) {
                overlapping[entries[i].index] = overlapping[entries[j].index] = true;
            }
        }
    }
    std::vector<std::string> ids;
    for (size_t i = 0u; i < graph.nodes.size(); ++i) {
        if (overlapping[i])
            ids.push_back(graph.nodes[i].id);
    }
    return ids;
}

MATH::Vec2 FindFreeMaterialNodePosition(const MaterialGraphData& graph, std::string_view nodeId, MATH::Vec2 preferred,
                                        const NodeInlineMeasurements* measurements) {
    const MaterialGraphNodeData* node = FindMaterialGraphNode(graph, nodeId);
    if (node == nullptr)
        return preferred;
    const std::vector<Box> boxes{{preferred, NodeLayoutSize(graph, *node, measurements)}};
    const float offset = CollisionOffset(
        graph, boxes, [nodeId](const MaterialGraphNodeData& other) { return other.id == nodeId; }, measurements,
        kRowGap * 0.5f);
    return {preferred.x, preferred.y + offset};
}

MATH::Vec2 MaterialGraphBelowPosition(const MaterialGraphData& graph, std::string_view excludeNodeId,
                                      const NodeInlineMeasurements* measurements) {
    float minX = (std::numeric_limits<float>::max)();
    float maxY = -(std::numeric_limits<float>::max)();
    for (const MaterialGraphNodeData& node : graph.nodes) {
        if (node.id == excludeNodeId || !std::isfinite(node.position.x) || !std::isfinite(node.position.y))
            continue;
        minX = (std::min)(minX, node.position.x);
        maxY = (std::max)(maxY, node.position.y + NodeLayoutSize(graph, node, measurements).y);
    }
    return minX == (std::numeric_limits<float>::max)() ? kDefaultOrigin : MATH::Vec2{minX, maxY + kRowGap};
}
} // namespace HIKARI::EDITOR::MATERIAL_GRAPH_UI

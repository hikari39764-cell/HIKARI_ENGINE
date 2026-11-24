#include "Diagnostics/HIKARI_EffectProfile.h"
#include "Diagnostics/HIKARI_EffectProfileReport.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <map>
#include <mutex>
#include <numeric>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace HIKARI::EFFECT_PROFILE {
namespace {

constexpr size_t kGpuKindCount = static_cast<size_t>(GpuKind::Count);
constexpr size_t kCpuKindCount = static_cast<size_t>(CpuKind::Count);
constexpr size_t kPassKindCount = static_cast<size_t>(PassKind::Count);
constexpr uint32_t kUnknownAsset = UINT32_MAX;
// 実例の鍵から資産を引く表の上限（捕獲が長く続いて実例が入れ替わり続けても、表が増え続けないように）。
constexpr size_t kMaximumKnownInstances = 65536u;
constexpr size_t kMaximumAssets = 4096u;

struct KeyHash {
    size_t operator()(const InstanceKey& key) const noexcept {
        uint64_t value = key.playbackNamespace * 0x9e3779b97f4a7c15ull;
        value ^= (uint64_t{key.playbackSlot} << 32u | key.playbackGeneration) + 0x632be59bd9b4e019ull + (value << 6u) +
                 (value >> 2u);
        return static_cast<size_t>(value);
    }
};

struct InstanceRow {
    InstanceKey key{};
    uint32_t asset = kUnknownAsset;
    bool registered = false;
    uint32_t layers = 0u;
    uint32_t fluidLayers = 0u;
    double cpuMs[kCpuKindCount]{};
    // FluidSimulation の欄は使わない（流体の解算の時間は流体域の行が持つ）。
    double gpuMs[kGpuKindCount]{};
    uint64_t compactWeight = 0u;
    uint32_t alive = 0u;
    bool hasAlive = false;
};

struct FluidRow {
    uint32_t instanceTag = kNoTag;
    uint32_t layerIndex = 0u;
    FluidDomainSample sample{};
    bool sampled = false;
    bool rendered = false;
    double renderWeight = 0.0;
    double simulationMs = 0.0;
};

struct FrameRecord {
    bool used = false;
    bool folded = false;
    bool sampled = false;
    bool gpuObserved = false;
    uint64_t frame = 0u;
    std::vector<InstanceRow> instances{};
    std::unordered_map<InstanceKey, uint32_t, KeyHash> instanceIndex{};
    std::vector<FluidRow> fluids{};
    double passTotalMs[kPassKindCount]{};
    double compactSpanMs = 0.0;
    uint32_t overflowSpans = 0u;
};

// 資産 1 つぶんの畳み込み。CPU は採取した全フレーム、GPU は GPU の結果が届いたフレームだけを足す。
struct AssetAggregate {
    uint64_t framesPresent = 0u;
    double instanceFrames = 0.0;
    double gpuInstanceFrames = 0.0;
    uint32_t instancesMax = 0u;
    uint32_t layers = 0u;
    uint32_t fluidLayers = 0u;
    double cpuMs[kCpuKindCount]{};
    double gpuMs[kGpuKindCount]{};
    double fluidRenderEstimatedMs = 0.0;
    double aliveSum = 0.0;
    uint32_t aliveMax = 0u;
    bool any = false;
};

// 流体域（資産と層の組）ごとの畳み込み。
struct DomainAggregate {
    uint64_t domainFrames = 0u;
    uint32_t cells[3]{};
    uint32_t levels = 0u;
    uint64_t bytesMax = 0u;
    double activeBricksSum = 0.0;
    uint32_t totalBricks = 0u;
    double stepsSum = 0.0;
    uint32_t lod = 0u;
    uint32_t budgetLevelMax = 0u;
    uint64_t frozenFrames = 0u;
    uint64_t asleepFrames = 0u;
    double estimatedSolveMsSum = 0.0;
    double simulationMsSum = 0.0;
    double renderEstimatedMsSum = 0.0;
};

struct State {
    std::mutex mutex{};
    std::array<FrameRecord, kRingFrames> ring{};
    // 資産の GUID（0 番は「資産が分からない実例」）と、実例の鍵から資産の番号への表。
    std::vector<std::string> assetGuids{};
    std::unordered_map<std::string, uint32_t> assetIndex{};
    std::unordered_map<InstanceKey, uint32_t, KeyHash> instanceAsset{};
    std::vector<AssetAggregate> assets{};
    std::map<std::pair<uint32_t, uint32_t>, DomainAggregate> domains{};
    // 有効にしてから最初に記録したフレーム。これより前のフレームの GPU の結果（開始の時点で飛行中だったもの）は捨てる。
    uint64_t firstFrame = UINT64_MAX;
    uint64_t sampledFrames = 0u;
    uint64_t gpuFrames = 0u;
    uint64_t aliveFrames = 0u;
    uint64_t taggedOverflowFrames = 0u;
    uint64_t lateGpuFrames = 0u;
    uint64_t unmatchedSpans = 0u;
    uint64_t droppedRows = 0u;
    double passTotalSum[kPassKindCount]{};
    double attributedSum[kPassKindCount]{};
    // 畳み込みの作業用（資産ごとの 1 フレームぶん）。
    struct Frame {
        uint32_t instances = 0u;
        uint32_t layers = 0u;
        uint32_t fluidLayers = 0u;
        double cpuMs[kCpuKindCount]{};
        double gpuMs[kGpuKindCount]{};
        double fluidRenderEstimatedMs = 0.0;
        double alive = 0.0;
        bool hasAlive = false;
        bool any = false;
    };
    std::vector<Frame> scratch{};
};

State gState{};
std::atomic<uint32_t> gTaggedHeaps{0u};

uint32_t InternAsset(State& state, std::string_view guid) {
    const std::string key(guid);
    const auto found = state.assetIndex.find(key);
    if (found != state.assetIndex.end())
        return found->second;
    if (state.assetGuids.size() >= kMaximumAssets)
        return 0u;
    const uint32_t index = static_cast<uint32_t>(state.assetGuids.size());
    state.assetGuids.push_back(key);
    state.assetIndex.emplace(key, index);
    state.assets.emplace_back();
    return index;
}

void ResetState(State& state) {
    for (FrameRecord& record : state.ring)
        record = {};
    state.assetGuids.clear();
    state.assetIndex.clear();
    state.instanceAsset.clear();
    state.assets.clear();
    state.domains.clear();
    state.firstFrame = UINT64_MAX;
    state.sampledFrames = state.gpuFrames = state.aliveFrames = 0u;
    state.taggedOverflowFrames = state.lateGpuFrames = state.unmatchedSpans = state.droppedRows = 0u;
    std::fill(std::begin(state.passTotalSum), std::end(state.passTotalSum), 0.0);
    std::fill(std::begin(state.attributedSum), std::end(state.attributedSum), 0.0);
    InternAsset(state, "");
}

uint32_t AssetOf(const State& state, const InstanceRow& row) {
    if (row.asset != kUnknownAsset)
        return row.asset;
    const auto found = state.instanceAsset.find(row.key);
    return found != state.instanceAsset.end() ? found->second : 0u;
}

// 1 フレームの記録を資産ごと・流体域ごとの畳み込みへ足す。採取フレームだけ（印の付いていない記録は捨てる）。
void Fold(State& state, FrameRecord& record) {
    if (!record.used || record.folded)
        return;
    record.folded = true;
    if (!record.sampled)
        return;
    ++state.sampledFrames;
    if (record.overflowSpans > 0u)
        ++state.taggedOverflowFrames;

    // 圧縮の区間は実例の容量の比で、流体の描画の合計は描いた域の費用の見込みの比で分ける。
    std::vector<double> renderShare(record.fluids.size(), 0.0);
    double renderApportioned = 0.0;
    if (record.gpuObserved) {
        uint64_t weightSum = 0u;
        for (const InstanceRow& row : record.instances)
            weightSum += row.compactWeight;
        if (weightSum > 0u && record.compactSpanMs > 0.0) {
            for (InstanceRow& row : record.instances) {
                row.gpuMs[static_cast<size_t>(GpuKind::Compact)] +=
                    record.compactSpanMs * static_cast<double>(row.compactWeight) / static_cast<double>(weightSum);
            }
        }
        double renderWeightSum = 0.0;
        for (const FluidRow& row : record.fluids)
            renderWeightSum += row.rendered ? row.renderWeight : 0.0;
        const double renderTotal = record.passTotalMs[static_cast<size_t>(PassKind::FluidRender)];
        if (renderWeightSum > 0.0 && renderTotal > 0.0) {
            for (size_t index = 0; index < record.fluids.size(); ++index) {
                if (!record.fluids[index].rendered)
                    continue;
                renderShare[index] = renderTotal * record.fluids[index].renderWeight / renderWeightSum;
                renderApportioned += renderShare[index];
            }
        }
    }

    auto& scratch = state.scratch;
    scratch.assign(state.assetGuids.size(), State::Frame{});
    bool aliveSeen = false;
    double attributedSimulation = 0.0, attributedDraw = 0.0, attributedFluidSimulation = 0.0;
    for (const InstanceRow& row : record.instances) {
        State::Frame& frame = scratch[AssetOf(state, row)];
        frame.any = true;
        if (row.registered) {
            ++frame.instances;
            frame.layers = (std::max)(frame.layers, row.layers);
            frame.fluidLayers = (std::max)(frame.fluidLayers, row.fluidLayers);
        }
        for (size_t kind = 0; kind < kCpuKindCount; ++kind)
            frame.cpuMs[kind] += row.cpuMs[kind];
        for (size_t kind = 0; kind < kGpuKindCount; ++kind)
            frame.gpuMs[kind] += row.gpuMs[kind];
        if (row.hasAlive) {
            frame.alive += row.alive;
            frame.hasAlive = true;
            aliveSeen = true;
        }
        attributedSimulation +=
            row.gpuMs[static_cast<size_t>(GpuKind::Simulation)] + row.gpuMs[static_cast<size_t>(GpuKind::Compact)];
        attributedDraw += row.gpuMs[static_cast<size_t>(GpuKind::Draw)];
    }
    for (size_t index = 0; index < record.fluids.size(); ++index) {
        const FluidRow& row = record.fluids[index];
        const uint32_t asset =
            row.instanceTag < record.instances.size() ? AssetOf(state, record.instances[row.instanceTag]) : 0u;
        State::Frame& frame = scratch[asset];
        frame.any = true;
        frame.gpuMs[static_cast<size_t>(GpuKind::FluidSimulation)] += row.simulationMs;
        frame.fluidRenderEstimatedMs += renderShare[index];
        attributedFluidSimulation += row.simulationMs;

        DomainAggregate& domain = state.domains[{asset, row.layerIndex}];
        ++domain.domainFrames;
        if (row.sampled) {
            std::copy(std::begin(row.sample.cells), std::end(row.sample.cells), domain.cells);
            domain.levels = row.sample.levels;
            domain.bytesMax = (std::max)(domain.bytesMax, row.sample.bytes);
            domain.activeBricksSum += row.sample.activeBricks;
            domain.totalBricks = row.sample.totalBricks;
            domain.stepsSum += row.sample.stepsThisFrame;
            domain.lod = row.sample.lod;
            domain.budgetLevelMax = (std::max)(domain.budgetLevelMax, row.sample.budgetLevel);
            domain.frozenFrames += row.sample.frozen ? 1u : 0u;
            domain.asleepFrames += row.sample.asleep ? 1u : 0u;
            domain.estimatedSolveMsSum += row.sample.estimatedSolveMs;
        }
        if (record.gpuObserved) {
            domain.simulationMsSum += row.simulationMs;
            domain.renderEstimatedMsSum += renderShare[index];
        }
    }

    for (size_t asset = 0; asset < scratch.size(); ++asset) {
        const State::Frame& frame = scratch[asset];
        if (!frame.any)
            continue;
        AssetAggregate& aggregate = state.assets[asset];
        aggregate.any = true;
        if (frame.instances > 0u)
            ++aggregate.framesPresent;
        aggregate.instanceFrames += frame.instances;
        aggregate.instancesMax = (std::max)(aggregate.instancesMax, frame.instances);
        aggregate.layers = (std::max)(aggregate.layers, frame.layers);
        aggregate.fluidLayers = (std::max)(aggregate.fluidLayers, frame.fluidLayers);
        for (size_t kind = 0; kind < kCpuKindCount; ++kind)
            aggregate.cpuMs[kind] += frame.cpuMs[kind];
        if (record.gpuObserved) {
            aggregate.gpuInstanceFrames += frame.instances;
            for (size_t kind = 0; kind < kGpuKindCount; ++kind)
                aggregate.gpuMs[kind] += frame.gpuMs[kind];
            aggregate.fluidRenderEstimatedMs += frame.fluidRenderEstimatedMs;
        }
        if (frame.hasAlive) {
            aggregate.aliveSum += frame.alive;
            aggregate.aliveMax = (std::max)(aggregate.aliveMax, static_cast<uint32_t>(frame.alive));
        }
    }
    if (aliveSeen)
        ++state.aliveFrames;
    if (record.gpuObserved) {
        ++state.gpuFrames;
        for (size_t kind = 0; kind < kPassKindCount; ++kind)
            state.passTotalSum[kind] += record.passTotalMs[kind];
        state.attributedSum[static_cast<size_t>(PassKind::ParticleSimulation)] += attributedSimulation;
        state.attributedSum[static_cast<size_t>(PassKind::ParticleDraw)] += attributedDraw;
        state.attributedSum[static_cast<size_t>(PassKind::FluidSimulation)] += attributedFluidSimulation;
        state.attributedSum[static_cast<size_t>(PassKind::FluidRender)] += renderApportioned;
    }
}

void ResetRecord(FrameRecord& record, uint64_t frame) {
    record.used = true;
    record.folded = false;
    record.sampled = false;
    record.gpuObserved = false;
    record.frame = frame;
    record.instances.clear();
    record.instanceIndex.clear();
    record.fluids.clear();
    std::fill(std::begin(record.passTotalMs), std::end(record.passTotalMs), 0.0);
    record.compactSpanMs = 0.0;
    record.overflowSpans = 0u;
}

// frame の記録を返す。輪の同じ席に古いフレームがあれば畳み込んで空ける。席がもっと新しいフレームのものなら null。
FrameRecord* Acquire(State& state, uint64_t frame) {
    FrameRecord& record = state.ring[frame % kRingFrames];
    if (record.used && record.frame == frame)
        return &record;
    if (record.used && record.frame > frame)
        return nullptr;
    Fold(state, record);
    ResetRecord(record, frame);
    state.firstFrame = (std::min)(state.firstFrame, frame);
    return &record;
}

FrameRecord* Find(State& state, uint64_t frame) {
    FrameRecord& record = state.ring[frame % kRingFrames];
    return record.used && record.frame == frame ? &record : nullptr;
}

uint32_t FindOrAddRow(State& state, FrameRecord& record, const InstanceKey& key) {
    const auto [position, inserted] =
        record.instanceIndex.try_emplace(key, static_cast<uint32_t>(record.instances.size()));
    if (!inserted)
        return position->second;
    if (record.instances.size() >= kMaximumInstanceRows) {
        record.instanceIndex.erase(position);
        ++state.droppedRows;
        return kNoTag;
    }
    InstanceRow& row = record.instances.emplace_back();
    row.key = key;
    return position->second;
}

InstanceRow* RowAt(FrameRecord* record, uint32_t tag) {
    return record != nullptr && tag < record->instances.size() ? &record->instances[tag] : nullptr;
}

nlohmann::json Number(double value, double divisor) {
    return divisor > 0.0 ? nlohmann::json(value / divisor) : nlohmann::json(nullptr);
}

} // namespace

void Start() {
    std::lock_guard lock(gState.mutex);
    ResetState(gState);
    detail::gEnabled = true;
}

void Stop() {
    std::lock_guard lock(gState.mutex);
    detail::gEnabled = false;
    ResetState(gState);
}

void MarkSampledFrame(uint64_t frame) {
    if (!IsEnabled())
        return;
    std::lock_guard lock(gState.mutex);
    if (FrameRecord* record = Acquire(gState, frame))
        record->sampled = true;
}

uint32_t RegisterInstance(uint64_t frame, const InstanceKey& key, std::string_view assetGuid, uint32_t layers,
                          uint32_t fluidLayers) {
    if (!IsEnabled())
        return kNoTag;
    std::lock_guard lock(gState.mutex);
    FrameRecord* record = Acquire(gState, frame);
    if (record == nullptr)
        return kNoTag;
    const uint32_t tag = FindOrAddRow(gState, *record, key);
    InstanceRow* row = RowAt(record, tag);
    if (row == nullptr)
        return kNoTag;
    row->registered = true;
    row->layers = layers;
    row->fluidLayers = fluidLayers;
    const auto known = gState.instanceAsset.find(key);
    if (known != gState.instanceAsset.end()) {
        row->asset = known->second;
    } else {
        row->asset = InternAsset(gState, assetGuid);
        if (gState.instanceAsset.size() < kMaximumKnownInstances)
            gState.instanceAsset.emplace(key, row->asset);
    }
    return tag;
}

uint32_t FindOrAddInstance(uint64_t frame, const InstanceKey& key) {
    if (!IsEnabled())
        return kNoTag;
    std::lock_guard lock(gState.mutex);
    FrameRecord* record = Acquire(gState, frame);
    return record != nullptr ? FindOrAddRow(gState, *record, key) : kNoTag;
}

void AddCpuMs(uint64_t frame, uint32_t tag, CpuKind kind, double ms) {
    if (!IsEnabled() || kind >= CpuKind::Count)
        return;
    std::lock_guard lock(gState.mutex);
    if (InstanceRow* row = RowAt(Find(gState, frame), tag))
        row->cpuMs[static_cast<size_t>(kind)] += ms;
}

void AddCompactWeight(uint64_t frame, uint32_t tag, uint32_t weight) {
    if (!IsEnabled())
        return;
    std::lock_guard lock(gState.mutex);
    if (InstanceRow* row = RowAt(Find(gState, frame), tag))
        row->compactWeight += weight;
}

void SubmitAlive(uint64_t frame, uint32_t tag, uint32_t aliveParticles) {
    if (!IsEnabled())
        return;
    std::lock_guard lock(gState.mutex);
    if (InstanceRow* row = RowAt(Find(gState, frame), tag)) {
        row->alive = aliveParticles;
        row->hasAlive = true;
    }
}

uint32_t BeginFluidDomain(uint64_t frame, const InstanceKey& key, uint32_t layerIndex) {
    if (!IsEnabled())
        return kNoTag;
    std::lock_guard lock(gState.mutex);
    FrameRecord* record = Acquire(gState, frame);
    if (record == nullptr || record->fluids.size() >= kMaximumFluidRows)
        return kNoTag;
    const uint32_t instanceTag = FindOrAddRow(gState, *record, key);
    // 同じフレームの二つ目の視図が同じ域をもう一度渡すので、行は域ごとに 1 つにする。
    for (uint32_t index = 0u; index < record->fluids.size(); ++index) {
        const FluidRow& existing = record->fluids[index];
        if (existing.instanceTag == instanceTag && existing.layerIndex == layerIndex && instanceTag != kNoTag)
            return index;
    }
    FluidRow& row = record->fluids.emplace_back();
    row.instanceTag = instanceTag;
    row.layerIndex = layerIndex;
    return static_cast<uint32_t>(record->fluids.size() - 1u);
}

void SetFluidDomain(uint64_t frame, uint32_t tag, const FluidDomainSample& sample) {
    if (!IsEnabled())
        return;
    std::lock_guard lock(gState.mutex);
    FrameRecord* record = Find(gState, frame);
    if (record == nullptr || tag >= record->fluids.size())
        return;
    FluidRow& row = record->fluids[tag];
    // 子步を進めた視図の様子を残す（後の視図は進めないので、子步の数が少ない方で上書きしない）。
    const double estimate = (std::max)(row.sampled ? row.sample.estimatedSolveMs : 0.0, sample.estimatedSolveMs);
    if (!row.sampled || sample.stepsThisFrame >= row.sample.stepsThisFrame)
        row.sample = sample;
    row.sample.estimatedSolveMs = estimate;
    row.sampled = true;
}

void MarkFluidDomainRendered(uint64_t frame, uint32_t tag, double weight) {
    if (!IsEnabled())
        return;
    std::lock_guard lock(gState.mutex);
    FrameRecord* record = Find(gState, frame);
    if (record == nullptr || tag >= record->fluids.size())
        return;
    record->fluids[tag].rendered = true;
    record->fluids[tag].renderWeight = (std::max)(weight, 0.0);
}

void SubmitGpuFrame(uint64_t frame, std::span<const GpuSpanResult> spans, const double (&passTotalMs)[4],
                    uint32_t overflowSpans) {
    if (!IsEnabled())
        return;
    std::lock_guard lock(gState.mutex);
    FrameRecord* record = Find(gState, frame);
    if (record == nullptr) {
        // 記録を始める前のフレームの結果は数えない。記録があったはずのフレームの結果が輪から外れていたら遅れとして数える。
        if (frame >= gState.firstFrame)
            ++gState.lateGpuFrames;
        return;
    }
    for (const GpuSpanResult& span : spans) {
        if (span.kind == GpuKind::Compact) {
            record->compactSpanMs += span.ms;
        } else if (span.kind == GpuKind::FluidSimulation) {
            if (span.tag < record->fluids.size())
                record->fluids[span.tag].simulationMs += span.ms;
            else
                ++gState.unmatchedSpans;
        } else if (InstanceRow* row = RowAt(record, span.tag)) {
            row->gpuMs[static_cast<size_t>(span.kind)] += span.ms;
        } else {
            ++gState.unmatchedSpans;
        }
    }
    std::copy(std::begin(passTotalMs), std::end(passTotalMs), std::begin(record->passTotalMs));
    record->overflowSpans = overflowSpans;
    record->gpuObserved = true;
}

void NoteTaggedHeapCreated() noexcept { gTaggedHeaps.fetch_add(1u, std::memory_order_relaxed); }

uint32_t TaggedHeapCount() noexcept { return gTaggedHeaps.load(std::memory_order_relaxed); }

nlohmann::json BuildReport(const AssetNameResolver& nameOf) {
    if (!IsEnabled())
        return nullptr;
    std::lock_guard lock(gState.mutex);
    State& state = gState;
    // 輪に残った記録を、古いフレームから畳み込む。
    std::array<FrameRecord*, kRingFrames> pending{};
    for (size_t index = 0; index < kRingFrames; ++index)
        pending[index] = &state.ring[index];
    std::sort(pending.begin(), pending.end(),
              [](const FrameRecord* left, const FrameRecord* right) { return left->frame < right->frame; });
    for (FrameRecord* record : pending)
        Fold(state, *record);

    const double sampled = static_cast<double>(state.sampledFrames);
    const double observed = static_cast<double>(state.gpuFrames);
    const auto gpuTotal = [](const AssetAggregate& aggregate) {
        return aggregate.gpuMs[static_cast<size_t>(GpuKind::Simulation)] +
               aggregate.gpuMs[static_cast<size_t>(GpuKind::Draw)] +
               aggregate.gpuMs[static_cast<size_t>(GpuKind::Compact)] +
               aggregate.gpuMs[static_cast<size_t>(GpuKind::FluidSimulation)];
    };
    const auto cpuTotal = [](const AssetAggregate& aggregate) {
        return std::accumulate(std::begin(aggregate.cpuMs), std::end(aggregate.cpuMs), 0.0);
    };
    const auto nameFor = [&](uint32_t asset) {
        const std::string& guid = state.assetGuids[asset];
        return guid.empty() || !nameOf ? std::string() : nameOf(guid);
    };

    std::vector<uint32_t> order;
    for (uint32_t asset = 0; asset < state.assets.size(); ++asset) {
        if (state.assets[asset].any)
            order.push_back(asset);
    }
    std::stable_sort(order.begin(), order.end(), [&](uint32_t left, uint32_t right) {
        const double leftGpu = gpuTotal(state.assets[left]) + state.assets[left].fluidRenderEstimatedMs;
        const double rightGpu = gpuTotal(state.assets[right]) + state.assets[right].fluidRenderEstimatedMs;
        if (leftGpu != rightGpu)
            return leftGpu > rightGpu;
        return cpuTotal(state.assets[left]) > cpuTotal(state.assets[right]);
    });

    nlohmann::json assets = nlohmann::json::array();
    for (const uint32_t asset : order) {
        const AssetAggregate& aggregate = state.assets[asset];
        const double total = gpuTotal(aggregate);
        const double alive = static_cast<double>(state.aliveFrames);
        nlohmann::json entry = {
            {"assetGuid", state.assetGuids[asset]},
            {"name", nameFor(asset)},
            {"instancesMean", Number(aggregate.instanceFrames, sampled)},
            {"instancesMax", aggregate.instancesMax},
            {"framesPresent", aggregate.framesPresent},
            {"layers", aggregate.layers},
            {"fluidLayers", aggregate.fluidLayers},
            {"aliveParticlesMean", Number(aggregate.aliveSum, alive)},
            {"aliveParticlesMax",
             state.aliveFrames > 0u ? nlohmann::json(aggregate.aliveMax) : nlohmann::json(nullptr)},
            {"cpuMs",
             {{"update", Number(aggregate.cpuMs[static_cast<size_t>(CpuKind::Update)], sampled)},
              {"prepare", Number(aggregate.cpuMs[static_cast<size_t>(CpuKind::Prepare)], sampled)},
              {"record", Number(aggregate.cpuMs[static_cast<size_t>(CpuKind::Record)], sampled)},
              {"total", Number(cpuTotal(aggregate), sampled)}}},
            {"gpuMs",
             {{"simulation", Number(aggregate.gpuMs[static_cast<size_t>(GpuKind::Simulation)], observed)},
              {"draw", Number(aggregate.gpuMs[static_cast<size_t>(GpuKind::Draw)], observed)},
              {"compactApportioned", Number(aggregate.gpuMs[static_cast<size_t>(GpuKind::Compact)], observed)},
              {"fluidSimulation", Number(aggregate.gpuMs[static_cast<size_t>(GpuKind::FluidSimulation)], observed)},
              {"total", Number(total, observed)},
              {"fluidRenderEstimated", Number(aggregate.fluidRenderEstimatedMs, observed)},
              {"totalWithEstimates", Number(total + aggregate.fluidRenderEstimatedMs, observed)},
              {"perInstanceFrame", Number(total + aggregate.fluidRenderEstimatedMs, aggregate.gpuInstanceFrames)}}}};
        assets.push_back(std::move(entry));
    }

    std::vector<std::map<std::pair<uint32_t, uint32_t>, DomainAggregate>::const_iterator> domainOrder;
    for (auto it = state.domains.begin(); it != state.domains.end(); ++it)
        domainOrder.push_back(it);
    std::stable_sort(domainOrder.begin(), domainOrder.end(), [](const auto& left, const auto& right) {
        return left->second.simulationMsSum + left->second.renderEstimatedMsSum >
               right->second.simulationMsSum + right->second.renderEstimatedMsSum;
    });
    nlohmann::json domains = nlohmann::json::array();
    for (const auto& position : domainOrder) {
        const uint32_t asset = position->first.first;
        const DomainAggregate& domain = position->second;
        const double frames = static_cast<double>(domain.domainFrames);
        domains.push_back({{"assetGuid", state.assetGuids[asset]},
                           {"name", nameFor(asset)},
                           {"layerIndex", position->first.second},
                           {"domainsMean", Number(frames, sampled)},
                           {"framesPresent", domain.domainFrames},
                           {"cells", {domain.cells[0], domain.cells[1], domain.cells[2]}},
                           {"levels", domain.levels},
                           {"bytes", domain.bytesMax},
                           {"activeBricks", Number(domain.activeBricksSum, frames)},
                           {"totalBricks", domain.totalBricks},
                           {"stepsMean", Number(domain.stepsSum, frames)},
                           {"lod", domain.lod},
                           {"budgetLevel", domain.budgetLevelMax},
                           {"frozenFrames", domain.frozenFrames},
                           {"asleepFrames", domain.asleepFrames},
                           {"gpuSimulationMs", Number(domain.simulationMsSum, observed)},
                           {"gpuRenderMsEstimated", Number(domain.renderEstimatedMsSum, observed)},
                           {"estimatedSolveMs", Number(domain.estimatedSolveMsSum, sampled)}});
    }

    const auto passMean = [&](PassKind kind) {
        return Number(state.passTotalSum[static_cast<size_t>(kind)], observed);
    };
    const auto unattributed = [&](PassKind kind) {
        const size_t index = static_cast<size_t>(kind);
        return Number(state.passTotalSum[index] - state.attributedSum[index], observed);
    };
    return {
        {"sampledFrames", state.sampledFrames},
        {"gpuFramesObserved", state.gpuFrames},
        {"aliveFramesObserved", state.aliveFrames},
        {"drawTiming", "approx"},
        {"compactTiming", "apportioned"},
        {"fluidRenderTiming", "estimated"},
        {"passTotalsMs",
         {{"particleSimulation", passMean(PassKind::ParticleSimulation)},
          {"particleDraw", passMean(PassKind::ParticleDraw)},
          {"fluidSimulation", passMean(PassKind::FluidSimulation)},
          {"fluidRender", passMean(PassKind::FluidRender)}}},
        {"assets", std::move(assets)},
        {"fluidDomains", std::move(domains)},
        {"unattributed",
         {{"particleSimulationMs", unattributed(PassKind::ParticleSimulation)},
          {"particleDrawMs", unattributed(PassKind::ParticleDraw)},
          {"fluidSimulationMs", unattributed(PassKind::FluidSimulation)},
          {"fluidRenderMs", unattributed(PassKind::FluidRender)}}},
        {"taggedOverflowFrames", state.taggedOverflowFrames},
        {"lateGpuFrames", state.lateGpuFrames},
        {"unmatchedSpans", state.unmatchedSpans},
        {"droppedRows", state.droppedRows},
        {"taggedHeapsCreated", TaggedHeapCount()},
        {"semantics",
         "All values are per-frame means. cpuMs means are over the sampled frames (measured wall time on the main "
         "thread: update = VfxPlaybackService::Update, prepare = per-layer simulation preparation, record = draw "
         "command recording). gpuMs and fluid GPU values are over the sampled frames whose GPU timestamps arrived "
         "(gpuFramesObserved). gpuMs.simulation and gpuMs.fluidSimulation are measured per instance with their own "
         "timestamp spans. gpuMs.draw is approximate: adjacent draws overlap on the GPU, so single values are "
         "approximate while their sum matches the Particle Draw pass. gpuMs.compactApportioned is one measured "
         "compaction span split by each instance's particle capacity. gpuMs.fluidRenderEstimated and "
         "fluidDomains[].gpuRenderMsEstimated split the measured Fluid Render pass across rendered domains by "
         "cell count times occupied-brick fraction (an estimate, not added to total). gpuMs.total = simulation + "
         "draw + compactApportioned + fluidSimulation; perInstanceFrame is total plus the render estimate per "
         "instance-frame. aliveParticles come from a GPU readback of the compacted draw counters (a few frames "
         "late; the largest value over the frame's views). fluidDomains[].estimatedSolveMs is the budget model's "
         "estimate (cost units x calibrated ms per unit), not a measurement; activeBricks, stepsMean are means over "
         "the frames the domain existed, cells, levels, totalBricks and lod are the last observed values. "
         "unattributed is the pass total minus the sum attributed to instances (event clear, collision depth "
         "capture, fluid flow preparation, distortion mask passes and similar work no instance owns)."}};
}

} // namespace HIKARI::EFFECT_PROFILE

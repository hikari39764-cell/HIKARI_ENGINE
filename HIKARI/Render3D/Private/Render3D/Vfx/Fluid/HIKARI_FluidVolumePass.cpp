#include "Render3D/Vfx/HIKARI_FluidVolumePass.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>
#include <span>

#include <d3dx12.h>

#include "Core/HIKARI_Logger.h"
#include "Core/HIKARI_TimeService.h"
#include "Gfx/HIKARI_DynamicUploadBuffer.h"
#include "Gfx/HIKARI_GpuFrameProfiler.h"
#include "Gfx/HIKARI_PixProfiler.h"
#include "Render3D/Lighting/Atmosphere/HIKARI_AtmosphereParameters.h"
#include "Render3D/Vfx/Fluid/HIKARI_FluidDomainState.h"
#include "Render3D/Vfx/Fluid/HIKARI_FluidRender.h"
#include "Render3D/Vfx/Fluid/HIKARI_FluidResourcePool.h"
#include "Render3D/Vfx/Fluid/HIKARI_FluidSolver.h"

namespace HIKARI::RENDER3D::FLUID {
namespace {
using INTERNAL::CarriedInteraction;
using INTERNAL::FluidDomainResources;
using INTERNAL::SourceMotion;
using INTERNAL::SourceTrack;
using DomainState = INTERNAL::FluidDomainState;
using INTERNAL::FluidRecorder;
using PARTICLES::ParticleEmitterInstanceKey;

// 作り直した直後の預熱で 1 フレームに進める子步の上限と、仕事（格の数 × 子步）の上限（預熱の間は域を描かない）。
// 128³ の域は 48 子步（1 子步約 3 ms）。それより大きな域は子步を減らし、1 フレームが秒を超えて止まらないようにする
// （256³ で 48 子步だと 1 フレーム 1 秒を超えた）。
constexpr uint32_t kPrewarmStepsPerFrame = 48u;
constexpr uint64_t kPrewarmCellStepsPerFrame = uint64_t{kPrewarmStepsPerFrame} * 128u * 128u * 128u;
// 預熱を終える前に作り直された回数がこれに届いたら、描かれないままの域として警告する。
constexpr uint32_t kUnfinishedRestartWarning = 4u;
// 局所空間の慣性：挂点の速度はフレームの長さで重みを付けて均す（時定数 [s]）。挂点の位置は 1 フレーム遅れることがあり
// （VFX は LateUpdate で動く物体を前のフレームの位置で読む）、フレームの長さが揺れると移動量 / 時間が大きく跳ねるため。
// 1 フレームの速度の変化の上限 [m/s]（顿帧の後で烟が吹き飛ばないように）。kFluidTeleportSpeed を超えたフレームは
// 見積もりを止め、烟を押さない。
constexpr float kMotionSmoothingSeconds = 0.1f;
constexpr float kMaximumFrameVelocityChange = 12.0f;
// 烟も烟を入れるものも無い状態がこのゲーム時間 [s] 続いたら域を眠らせる。
constexpr float kSleepQuietSeconds = 0.5f;
// 圧力を解く窓を、烟があり得る砖块（烟のある砖块から既に 2 砖块外まで）の更に外へ広げる余白 [m]（砖块 1 つより狭くはしない）。
constexpr float kPressureWindowMarginMeters = 1.0f;
// 模型の形の距離の体積を、どの域も使わなくなってから GPU に残しておくフレーム数（同じ技を続けて出す間は作り直さない）。
constexpr uint64_t kShapeVolumeIdleFrames = 600u;

// 速度・密度・燃料の体積がこれ以上の域は、烟のある辺りの分块だけを住まわせる（Tiled Resources Tier 3 の装置）。
// 128³ の域（約 64 MiB）から。小さな域は密なまま（分块の貸し借りの手間に見合わない）。
constexpr uint64_t kSparseStateBytes = 32ull * 1024u * 1024u;
// 一度に溜めておく汇と発光の報告の上限（受け取る場面が無い間に増え続けないように）。
constexpr size_t kMaximumPendingSinkReports = 4096u;
constexpr size_t kMaximumPendingGlowReports = 256u;

bool IsFenceComplete(const GFX::Context& context, uint64_t fence) noexcept {
    return fence == 0u || (context.frameFence != nullptr && context.frameFence->GetCompletedValue() >= fence);
}

// 預熱の 1 フレームの子步の数：仕事の上限を域の格の数で割る（1〜kPrewarmStepsPerFrame）。
uint32_t PrewarmStepsPerFrame(const FluidGridLayout& layout) noexcept {
    const uint64_t cells = uint64_t{layout.cells[0]} * layout.cells[1] * layout.cells[2];
    return static_cast<uint32_t>(
        std::clamp<uint64_t>(kPrewarmCellStepsPerFrame / (std::max<uint64_t>)(cells, 1u), 1u, kPrewarmStepsPerFrame));
}

// 預熱を終える前に作り直され続けて描かれない域の警告（どの層の、どんな域か、作り直しの理由）。
void WarnUnfinishedPrewarm(const FluidDomainSubmission& submission, const FluidGridLayout& layout, bool relayout) {
    const FluidDomainSettings& settings = submission.settings;
    char message[512];
    std::snprintf(message, sizeof(message),
                  "[FluidSmoke] Fluid domain (VFX layer %u, %.1f x %.1f x %.1f m, %u x %u x %u cells, prewarm %.1f s "
                  "at %.0f Hz) restarted %u times before its prewarm finished and is not drawn: %s.",
                  submission.key.emitterIndex, settings.domainSize.x, settings.domainSize.y, settings.domainSize.z,
                  layout.cells[0], layout.cells[1], layout.cells[2], settings.prewarmSeconds,
                  1.0 / FluidSubstepSeconds(settings, 0u), kUnfinishedRestartWarning,
                  relayout ? "the grid keeps changing (domain size, resolution or fluid quality)"
                           : "playback keeps restarting it (seek, time jump or replay every frame)");
    HIKARI_LOG_WARN(message);
}

void WarnDomainLimit(const FluidDomainSubmission& submission, uint32_t limit, float distance) {
    char message[512];
    std::snprintf(message, sizeof(message),
                  "[FluidSmoke] Fluid domain '%s' is not simulated or drawn: more than %u domains this frame (fluid "
                  "quality limit). It has priority %u and is %.1f m from the camera; raise its priority to keep it.",
                  submission.name.c_str(), limit, submission.settings.priority, distance);
    HIKARI_LOG_WARN(message);
}

// 相機から域の外接球までの距離（中なら 0）。
float DomainDistance(const FluidDomainSubmission& submission, const MATH::Vec3& viewer) noexcept {
    return (std::max)(0.0f, MATH::Length(submission.worldPosition - viewer) -
                                0.5f * MATH::Length(submission.settings.domainSize));
}

// 注入のこの子步の終わり（域の局所）：残りの時間のうちこの子步が受け持つ割合だけ、始点から提交した位置へ進んだ所。
MATH::Vec3 EmitSubstepEnd(const CarriedInteraction& event, double step) {
    const float portion = static_cast<float>((std::min)(event.remainingSeconds, step) / event.remainingSeconds);
    return MATH::Lerp(event.start, event.position, portion);
}

// このフレームの圧力を解く窓：烟があり得る砖块（domain.needed）と、向きの無い押し（湧き出し・汇。烟の無い所からも圧力で
// 流れを作る）の球を囲む箱を余白ぶん広げる。余白は kPressureWindowMarginMeters 以上（回読が数フレーム遅れる間に烟が窓を
// 出ないように）。全部の砖块が要る域（預熱、粒子の注入を受ける域）は域全体、何も無ければ解かない。
FluidPressureWindow ResolvePressureWindow(const DomainState& domain, std::span<const FluidInteraction> steady,
                                          uint32_t closedFaces) {
    const FluidGridLayout& layout = domain.resources.layout;
    uint32_t bricks[3]{};
    uint32_t low[3]{};
    uint32_t high[3]{};
    for (int axis = 0; axis < 3; ++axis) {
        bricks[axis] = (layout.cells[axis] + kFluidBrickCells - 1u) / kFluidBrickCells;
        high[axis] = bricks[axis] - 1u;
    }
    const INTERNAL::FluidNeededBricks& needed = domain.needed;
    if (needed.everything)
        return ResolveFluidPressureWindow(layout, low, high, 0u, closedFaces);
    bool any = needed.any;
    if (any) {
        std::copy(std::begin(needed.low), std::end(needed.low), low);
        std::copy(std::begin(needed.high), std::end(needed.high), high);
    }
    const auto include = [&](const FluidInteraction& interaction) {
        const bool push =
            interaction.kind == FluidInteractionKind::Force || interaction.kind == FluidInteractionKind::Impulse;
        if (!push || MATH::Length(interaction.direction) > 0.0f)
            return;
        const MATH::Vec3 center =
            INTERNAL::RotateToFluidLocal(domain.frameRotation, interaction.worldPosition - domain.framePosition);
        for (int axis = 0; axis < 3; ++axis) {
            const float grid = (&center.x)[axis] / layout.cellSize + 0.5f * static_cast<float>(layout.cells[axis]);
            const float reach = interaction.extents.x / layout.cellSize;
            const float last = static_cast<float>(bricks[axis] - 1u);
            const float brickCells = static_cast<float>(kFluidBrickCells);
            const uint32_t from =
                static_cast<uint32_t>(std::clamp(std::floor((grid - reach) / brickCells), 0.0f, last));
            const uint32_t to = static_cast<uint32_t>(std::clamp(std::floor((grid + reach) / brickCells), 0.0f, last));
            low[axis] = any ? (std::min)(low[axis], from) : from;
            high[axis] = any ? (std::max)(high[axis], to) : to;
        }
        any = true;
    };
    for (const FluidInteraction& interaction : steady)
        include(interaction);
    for (const CarriedInteraction& event : domain.carried)
        include(event.interaction);
    if (!any) {
        FluidPressureWindow none{};
        none.empty = true;
        return none;
    }
    const uint32_t margin =
        (std::max)(1u, static_cast<uint32_t>(std::ceil(kPressureWindowMarginMeters /
                                                       (static_cast<float>(kFluidBrickCells) * layout.cellSize))));
    return ResolveFluidPressureWindow(layout, low, high, margin, closedFaces);
}

} // namespace

struct FluidVolumePass::Impl {
    INTERNAL::FluidSolverPipeline pipeline{};
    std::array<DX::DynamicUploadBuffer, GFX::kFrameResourceCount> uploads{};
    std::vector<std::unique_ptr<DomainState>> domains{};
    GFX::Context context{};
    FluidVolumePassStats stats{};
    uint64_t statsFrameFence = 0u;
    std::optional<FluidDebugSliceRequest> sliceRequest{};
    INTERNAL::FluidVolume slice{};
    FluidDebugSliceView sliceView{};
    FluidFlowView flowView{};
    INTERNAL::FluidRenderer renderer{};
    // 最後の PrepareFrame で解いた、描く域（預熱の済んだもの）。続く RenderVolumes がその視図へ描く。
    std::vector<INTERNAL::FluidRenderDomain> renderList{};
    // 域ごとに選んだ、このフレームの子步すべてへ渡す障碍物と力（作業用）。
    std::vector<FluidInteraction> steadyInteractions{};
    // 域ごとに選んだ、このフレームの源（域自身の源と、届く場面の源）とその動き（作業用）。
    std::vector<FluidSourceSubmission> frameSources{};
    std::vector<SourceMotion> frameMotion{};
    // 域ごとに選んだ、このフレームの模型の形の源が読む距離の体積（作業用。模型の源が無ければ空）。
    std::shared_ptr<const FluidShapeVolume> frameShape{};
    // GPU へ送った距離の体積。同じ体積を使う域と源は同じ貼図を読む。使われなくなって kShapeVolumeIdleFrames フレーム経つと退役する。
    // emptyShape は、模型の源の無い域の根の表を埋める「どこも外」の 1 格。
    struct ShapeVolumeGpu {
        std::shared_ptr<const FluidShapeVolume> shape{};
        INTERNAL::FluidVolume volume{};
        uint64_t lastUsedFrame = 0u;
    };
    std::vector<std::unique_ptr<ShapeVolumeGpu>> shapeVolumes{};
    // 流体を解いたフレームの通し番号（距離の体積を最後に使ったフレームを量る）。
    uint64_t shapeFrame = 0u;
    std::shared_ptr<const FluidShapeVolume> emptyShape{};
    // 域を解く順（優先度の高い順、同じなら近い順。作業用）。
    std::vector<uint32_t> order{};
    std::vector<float> rank{};
    // このフレーム（GPU の退役 fence）に解く域に選んだ域。上限は視図をまたいで数え、後の視図は先の視図が選んだ域を
    // そのまま解き、新しい域は残りの枠だけ選ぶ。
    std::vector<ParticleEmitterInstanceKey> admitted{};
    // このフレームに解く（か止めて描く）域と描画入力の番号、その予算の割り振り（重要な順。作業用）。
    std::vector<std::pair<DomainState*, uint32_t>> planned{};
    std::vector<INTERNAL::FluidBudgetEntry> budget{};
    INTERNAL::FluidBudgetCalibration calibration{};
    INTERNAL::FluidPlanSeconds planSeconds{};
    // このフレームに流体へ注入する粒子の層がある（解く域が注入の緩衝を持つ）。
    bool injectionWanted = false;
    // 回読が届いた汇の吸い込み量と域の発光（TakeSinkReports / TakeGlowReports で場面へ渡す）。
    std::vector<FluidSinkReport> sinkReports{};
    std::vector<FluidGlowReport> glowReports{};
    // 大きな域へ貸す分块の貯めと、装置が予約資源の 3D の分块を使えるか。
    INTERNAL::FluidTilePool tilePool{};
    ID3D12Device* sparseDevice = nullptr;
    bool sparseSupported = false;
    // 消えた域の資源を格子の形ごとに預かり、同じ形の次の域へ渡す。poolFrame はフレーム（GPU の退役 fence）の通し番号。
    INTERNAL::FluidDomainResourcePool resourcePool{};
    uint64_t poolFrame = 0u;

    // shape（空なら「どこも外」の 1 格）の GPU の貼図。まだ無ければ作って送る。作れなければ nullptr。
    INTERNAL::FluidVolume* EnsureShapeVolume(std::shared_ptr<const FluidShapeVolume> shape) {
        if (!shape) {
            if (!emptyShape) {
                FluidShapeVolume empty{};
                empty.cells[0] = empty.cells[1] = empty.cells[2] = 1u;
                empty.distance.assign(1u, int8_t{127});
                emptyShape = std::make_shared<const FluidShapeVolume>(std::move(empty));
            }
            shape = emptyShape;
        }
        for (auto& entry : shapeVolumes)
            if (entry->shape == shape) {
                entry->lastUsedFrame = shapeFrame;
                return &entry->volume;
            }
        auto entry = std::make_unique<ShapeVolumeGpu>();
        if (!INTERNAL::CreateFluidShapeVolumeTexture(context, uploads[context.frameIndex % GFX::kFrameResourceCount],
                                                     *shape, entry->volume))
            return nullptr;
        entry->shape = std::move(shape);
        entry->lastUsedFrame = shapeFrame;
        shapeVolumes.push_back(std::move(entry));
        return &shapeVolumes.back()->volume;
    }

    // 使われなくなった距離の体積を退役する。眠ったままの域が指していれば外す（起きて解く時に指し直す）。
    void RetireIdleShapeVolumes() {
        std::erase_if(shapeVolumes, [&](std::unique_ptr<ShapeVolumeGpu>& entry) {
            if (shapeFrame - entry->lastUsedFrame < kShapeVolumeIdleFrames)
                return false;
            for (auto& domain : domains)
                if (domain->resources.shapeVolume == &entry->volume)
                    domain->resources.shapeVolume = nullptr;
            INTERNAL::RetireVolume(context, entry->volume);
            return true;
        });
    }

    DomainState* Find(const ParticleEmitterInstanceKey& key) noexcept {
        for (auto& domain : domains)
            if (domain->key == key)
                return domain.get();
        return nullptr;
    }

    void Retire(size_t index) {
        resourcePool.Release(context, tilePool, domains[index]->resources, poolFrame);
        domains.erase(domains.begin() + static_cast<std::ptrdiff_t>(index));
    }

    void ReadCompleted(DomainState& domain);
    void ReportGlow(DomainState& domain, const float* words, const DomainState::GlowReadback& glow);
    void PushGlow(DomainState& domain, const FluidGlowReport& report);
    bool PrepareDomain(DomainState& domain, const FluidDomainSubmission& submission, const FluidQualityPolicy& policy);
    void GatherSources(DomainState& domain, const FluidDomainSubmission& submission,
                       std::span<const FluidSourceSubmission> sceneSources, double step, bool advance);
    void Solve(DomainState& domain, const FluidDomainSubmission& submission,
               std::span<const FluidSourceSubmission> sceneSources, const FluidQualityPolicy& policy,
               const FluidFrameSettings& settings, bool advance);
};

// 回読の輪で GPU が終えた分を読む：汇の吸い込み量（フレームごとに別の量なので古い回読でも読む）と、砖块ごとの最大密度
// （占有）、診断を記録した時は散度・密度の総量。
void FluidVolumePass::Impl::ReadCompleted(DomainState& domain) {
    for (uint32_t slot = 0u; slot < GFX::kFrameResourceCount; ++slot) {
        if (!domain.readbackPending[slot] || !IsFenceComplete(context, domain.readbackFence[slot]))
            continue;
        // 届いた槽は必ず空ける（次のフレームの回読に使う）。
        domain.readbackPending[slot] = false;
        ID3D12Resource* readback = domain.resources.readback[slot].Get();
        const D3D12_RANGE range{0, domain.resources.statsBytes};
        void* mapped = nullptr;
        if (FAILED(readback->Map(0, &range, &mapped)) || mapped == nullptr)
            continue;
        const auto* words = static_cast<const float*>(mapped);
        if (domain.readbackSinks[slot]) {
            const float* removed = words + domain.resources.SinkOffset() / 4u;
            for (uint32_t row = 0u; row < kMaximumFluidInteractionsPerDomain; ++row) {
                const uint64_t key = domain.readbackSinkKeys[slot][row];
                if (key != 0u && removed[row] > 0.0f && sinkReports.size() < kMaximumPendingSinkReports)
                    sinkReports.push_back({key, static_cast<double>(removed[row])});
            }
        }
        // 占有と診断は読んだものより古い回読を捨てる。
        if (domain.readbackSteps[slot] < domain.stats.readbackSteps) {
            const D3D12_RANGE none{0, 0};
            readback->Unmap(0, &none);
            continue;
        }
        const uint32_t bricks = domain.resources.BrickCount();
        uint32_t active = 0u;
        for (uint32_t brick = 0u; brick < bricks; ++brick)
            active += words[brick] > domain.occupiedDensity ? 1u : 0u;
        domain.stats.activeBricks = active;
        domain.stats.totalBricks = bricks;
        const auto* activity = static_cast<const uint32_t*>(mapped) + domain.resources.ActivityOffset() / 4u;
        domain.activity.resize(bricks);
        for (uint32_t brick = 0u; brick < bricks; ++brick)
            domain.activity[brick] = (activity[brick] & 1u) != 0u || words[brick] > domain.occupiedDensity ? 1u : 0u;
        domain.stats.readbackSteps = domain.readbackSteps[slot];
        domain.stats.diagnosticsValid = domain.readbackDiagnostics[slot];
        if (domain.readbackDiagnostics[slot]) {
            const float* diagnostics = words + bricks;
            float maxDivergence = 0.0f;
            double total = 0.0;
            for (uint32_t brick = 0u; brick < bricks; ++brick) {
                maxDivergence = (std::max)(maxDivergence, diagnostics[brick * 2u]);
                total += diagnostics[brick * 2u + 1u];
            }
            domain.stats.maxDivergence = maxDivergence;
            domain.stats.densityTotal = static_cast<float>(total);
        }
        if (domain.readbackGlow[slot].requested)
            ReportGlow(domain, words, domain.readbackGlow[slot]);
        const D3D12_RANGE written{0, 0};
        readback->Unmap(0, &written);
    }
}

// 砖块ごとの発光を足し、重心を今の域の変換で世界へ移す（回読の遅れの間に域が動いても光源は域に付いて行く）。
void FluidVolumePass::Impl::ReportGlow(DomainState& domain, const float* words, const DomainState::GlowReadback& glow) {
    const FluidGridLayout& layout = domain.resources.layout;
    const float* bricks = words + domain.resources.GlowOffset() / 4u;
    double sums[12]{};
    for (uint32_t brick = 0u; brick < domain.resources.BrickCount(); ++brick)
        for (uint32_t index = 0u; index < 12u; ++index)
            sums[index] += bricks[brick * 12u + index];
    const double amount = sums[3];
    FluidGlowReport report{};
    report.key = domain.key;
    report.localSpace = glow.localSpace;
    report.worldPosition = domain.framePosition;
    if (amount > 1.0e-6) {
        const float h = layout.cellSize;
        report.localPosition = {(static_cast<float>(sums[8] / amount) - 0.5f * static_cast<float>(layout.cells[0])) * h,
                                (static_cast<float>(sums[9] / amount) - 0.5f * static_cast<float>(layout.cells[1])) * h,
                                (static_cast<float>(sums[10] / amount) - 0.5f * static_cast<float>(layout.cells[2])) *
                                    h};
        report.worldPosition = domain.framePosition + MATH::RotateVector(domain.frameRotation, report.localPosition);
        // 格ごとの発光 a × lerp(起亮の色, 熱い端の色, t) × 格の色を、起亮の色の分と熱い端の分に分けて rgb で足してある。
        const float volume = h * h * h;
        const auto component = [&](uint32_t channel) {
            return ((&glow.emission.x)[channel] * static_cast<float>(sums[channel]) +
                    (&glow.hotEmission.x)[channel] * static_cast<float>(sums[4u + channel])) *
                   volume;
        };
        report.intensity = {component(0u), component(1u), component(2u)};
    }
    PushGlow(domain, report);
}

void FluidVolumePass::Impl::PushGlow(DomainState& domain, const FluidGlowReport& report) {
    domain.glowLit = report.intensity.x > 0.0f || report.intensity.y > 0.0f || report.intensity.z > 0.0f;
    if (glowReports.size() < kMaximumPendingGlowReports)
        glowReports.push_back(report);
}

// 作り直しの判断：初めて・再生側の作り直し・格子の大きさ（域の大きさ、分辨率、画質の倍率）が変わった時。
bool FluidVolumePass::Impl::PrepareDomain(DomainState& domain, const FluidDomainSubmission& submission,
                                          const FluidQualityPolicy& policy) {
    // 域の大きさは作者の domainSize だけで決める（層の拡縮・その動画で格子を作り直さない）。
    const MATH::Vec3 size = submission.settings.domainSize;
    const uint32_t resolution = std::clamp(
        static_cast<uint32_t>(std::lround(static_cast<float>(submission.settings.resolution) * policy.resolutionScale)),
        kFluidResolutionMin, kFluidResolutionMax);
    const bool cellColor = submission.settings.cellColor;
    const bool combustion = submission.settings.combustion;
    const bool relayout =
        !domain.resources.stats || domain.layoutResolution != resolution ||
        domain.resources.layout.cellColor != cellColor || domain.resources.layout.combustion != combustion ||
        std::abs(domain.layoutSize.x - size.x) > 1.0e-4f || std::abs(domain.layoutSize.y - size.y) > 1.0e-4f ||
        std::abs(domain.layoutSize.z - size.z) > 1.0e-4f;
    if (relayout) {
        resourcePool.Release(context, tilePool, domain.resources, poolFrame);
        FluidGridLayout layout = ResolveFluidGridLayout(size, resolution);
        layout.cellColor = cellColor;
        layout.combustion = combustion;
        const bool sparse = sparseSupported && EstimateFluidStateBytes(layout) >= kSparseStateBytes;
        bool reused = false;
        if (!resourcePool.Acquire(context.device, layout, sparse, domain.resources, reused)) {
            INTERNAL::ReleaseFluidResidency(tilePool, domain.resources);
            INTERNAL::RetireFluidDomainResources(context, domain.resources);
            ++stats.resourceFailures;
            return false;
        }
        domain.layoutSize = size;
        domain.layoutResolution = resolution;
        domain.readbackPending = {};
    }
    if (relayout || submission.resetSimulation) {
        // 預熱が終わる前の作り直しが続く域（毎フレームの拖时间や格子の変更）は描かれない。黙って消えないよう警告する。
        if (domain.generation != 0u && domain.prewarmSteps > 0u &&
            ++domain.unfinishedRestarts == kUnfinishedRestartWarning)
            WarnUnfinishedPrewarm(submission, domain.resources.layout, relayout);
        domain.needsClear = true;
        ++domain.generation;
        domain.clock = {};
        const double prewarm = static_cast<double>((std::max)(0.0f, submission.settings.prewarmSeconds));
        domain.prewarmSteps = static_cast<uint64_t>(
            (std::max)(0.0, std::ceil(prewarm / FluidSubstepSeconds(submission.settings, 0u) - 1.0e-6)));
        domain.velocityIndex = domain.densityIndex = 0u;
        domain.framePosition = submission.worldPosition;
        domain.frameRotation = submission.worldRotation;
        domain.motionInitialized = false;
        domain.smoothedVelocity = {};
        domain.pendingInertia = {};
        domain.tracks.clear();
        domain.carried.clear();
        domain.stats = {};
        domain.activity.assign(domain.resources.BrickCount(), 0u);
        domain.asleep = false;
        domain.lastFedStep = 0u;
        domain.quietSeconds = 0.0f;
        domain.pressureFraction = 1.0f;
        // 再起動の前に記録した回読（大きな子步数）が新しい統計を上書きしないよう、輪ごと捨てる。
        domain.readbackPending = {};
    }
    return true;
}

// このフレームの源を選び（域自身の源、続いて形の届く場面の源。表の上限まで）、追っている源の始点を進める：新しい源は
// 今の位置から、瞬間移動（生まれ直し・大きく飛んだ）は掃かずに今の位置から始め、出てこなくなった源は忘れる。
void FluidVolumePass::Impl::GatherSources(DomainState& domain, const FluidDomainSubmission& submission,
                                          std::span<const FluidSourceSubmission> sceneSources, double step,
                                          bool advance) {
    const auto toLocal = [&](const MATH::Vec3& world) {
        return INTERNAL::RotateToFluidLocal(domain.frameRotation, world - domain.framePosition);
    };
    const auto find = [&](uint64_t id) -> int {
        for (size_t index = 0u; index < domain.tracks.size(); ++index)
            if (domain.tracks[index].id == id)
                return static_cast<int>(index);
        return -1;
    };
    // 模型の形の源：一つの域が読める距離の体積は 1 つ。最初に来た体積を域の体積にし、体積の無い源（模型が読めていない）、
    // 填充の割合が 0 の源、別の体積の源は入れない。
    frameShape.reset();
    const auto shaped = [&](const FluidSourceSubmission& source) {
        if (source.shape != FluidSourceShape::Model)
            return true;
        if (!source.shapeVolume || source.shapeFill <= 0.0f)
            return false;
        if (!frameShape)
            frameShape = source.shapeVolume;
        return frameShape == source.shapeVolume;
    };
    frameSources.clear();
    for (const FluidSourceSubmission& source : submission.sources)
        if (frameSources.size() < kMaximumFluidSourcesPerDomain && shaped(source))
            frameSources.push_back(source);
    const float domainRadius = 0.5f * MATH::Length(domain.layoutSize);
    const uint32_t domainChannels = FluidChannelMask(submission.settings.channel);
    for (const FluidSourceSubmission& source : sceneSources) {
        if (frameSources.size() >= kMaximumFluidSourcesPerDomain)
            break;
        if ((FluidChannelMask(source.settings.channel) & domainChannels) == 0u)
            continue;
        // 今の位置か、まだ掃いていない始点から届けば入れる（域を横切って出ていく速い源の尾迹も残す）。
        // 形の体積を域に固定する shaped は届くと決まった源にだけ使う（届かない源に体積を取られないように）。
        const float reach = domainRadius + INTERNAL::FluidSourceReach(source, domain.resources.layout.cellSize);
        const int track = find(source.id);
        if ((MATH::Length(toLocal(source.worldPosition)) <= reach ||
             (track >= 0 && MATH::Length(domain.tracks[static_cast<size_t>(track)].position) <= reach)) &&
            shaped(source))
            frameSources.push_back(source);
    }
    const MATH::Quat inverseFrame{-domain.frameRotation.x, -domain.frameRotation.y, -domain.frameRotation.z,
                                  domain.frameRotation.w};
    frameMotion.assign(frameSources.size(), {});
    for (size_t index = 0u; index < frameSources.size(); ++index) {
        frameMotion[index].position = toLocal(frameSources[index].worldPosition);
        frameMotion[index].rotation = MATH::MultiplyQ(inverseFrame, frameSources[index].worldRotation);
    }
    if (advance) {
        for (SourceTrack& track : domain.tracks)
            track.seen = false;
        for (size_t index = 0u; index < frameSources.size(); ++index) {
            const FluidSourceSubmission& source = frameSources[index];
            if (source.id == 0u)
                continue;
            const SourceMotion& motion = frameMotion[index];
            int track = find(source.id);
            if (track < 0) {
                domain.tracks.push_back({source.id, motion.position, motion.rotation, source.worldScale});
                track = static_cast<int>(domain.tracks.size() - 1u);
            }
            SourceTrack& tracked = domain.tracks[static_cast<size_t>(track)];
            tracked.seen = true;
            tracked.elapsedSeconds += submission.deltaSeconds;
            tracked.pendingBurst += source.burstDensity;
            const float limit = kFluidTeleportSpeed * (std::max)(tracked.elapsedSeconds, static_cast<float>(step));
            if (MATH::Length(motion.position - tracked.position) > limit) {
                tracked.position = motion.position;
                tracked.rotation = motion.rotation;
                tracked.scale = source.worldScale;
            }
        }
        std::erase_if(domain.tracks, [](const SourceTrack& track) { return !track.seen; });
    }
    for (size_t index = 0u; index < frameSources.size(); ++index)
        frameMotion[index].track = frameSources[index].id != 0u ? find(frameSources[index].id) : -1;
}

void FluidVolumePass::Impl::Solve(DomainState& domain, const FluidDomainSubmission& submission,
                                  std::span<const FluidSourceSubmission> sceneSources, const FluidQualityPolicy& policy,
                                  const FluidFrameSettings& settings, bool advance) {
    const FluidDomainSettings& authored = submission.settings;
    const FluidGridLayout& layout = domain.resources.layout;
    // 預熱は作者の子步のまま（預熱の子步の数はその長さで数えてある）。
    const uint32_t lod = domain.prewarmSteps > 0u ? 0u : domain.lod;
    const double step = FluidSubstepSeconds(authored, lod);
    const uint32_t vCycles = FluidVCycles(policy, lod);
    domain.stepSeconds = step;
    domain.occupiedDensity = INTERNAL::FluidOccupiedDensity(authored.extinction, layout.cellSize);
    domain.stats.lod = lod;
    domain.stats.substepSeconds = static_cast<float>(step);
    // 局所空間の域は毎フレーム層の変換へ付いていき、挂点の速度の変化を逆向きに烟へ入れる（冲刺の拖尾、急停の回卷）。
    if (submission.localSpace) {
        domain.framePosition = submission.worldPosition;
        domain.frameRotation = submission.worldRotation;
        if (advance && submission.deltaSeconds > 0.0f) {
            const float dt = submission.deltaSeconds;
            const MATH::Vec3 velocity = (submission.worldPosition - domain.previousPosition) * (1.0f / dt);
            // 作り直した最初のフレームは前の位置が無い。瞬間移動のフレームは見積もりを止め、烟を押さない。
            if (domain.motionInitialized && MATH::Length(velocity) <= kFluidTeleportSpeed) {
                const float weight = 1.0f - std::exp(-dt / kMotionSmoothingSeconds);
                MATH::Vec3 change = (velocity - domain.smoothedVelocity) * weight;
                const float magnitude = MATH::Length(change);
                if (magnitude > kMaximumFrameVelocityChange)
                    change = change * (kMaximumFrameVelocityChange / magnitude);
                domain.smoothedVelocity = domain.smoothedVelocity + change;
                domain.pendingInertia = domain.pendingInertia + change;
            }
            domain.motionInitialized = true;
        }
        domain.previousPosition = submission.worldPosition;
    }
    GatherSources(domain, submission, sceneSources, step, advance);
    // 押すもの：域の外接球に届くものだけ。障碍物と力はこのフレームの子步すべてへ、冲量と注入は新しいフレームの分を溜めて
    // 次の子步から渡す（注入はこのフレームの時間ぶん）。局所空間の域は障碍物と注入の速度を域に対する速度にする。
    // 相対風の割合：速度場はその分だけ空気の世界での速さを持つので、押すものの速さ（域に対する）・挂点の加速度の押し・
    // 粒子が読む域の速さは (1 - wind) 倍、平流には -wind × 域の速さを足す。
    const float wind = submission.localSpace ? std::clamp(authored.relativeWind, 0.0f, 1.0f) : 0.0f;
    const MATH::Vec3 domainMotion = submission.localSpace ? domain.smoothedVelocity : MATH::Vec3{};
    const MATH::Vec3 domainVelocity = domainMotion * (1.0f - wind);
    const MATH::Vec3 frameWind = INTERNAL::RotateToFluidLocal(domain.frameRotation, domain.smoothedVelocity) * -wind;
    const float domainRadius = 0.5f * MATH::Length(domain.layoutSize);
    const bool newInteractions = settings.interactionFrame != domain.lastInteractionFrame;
    domain.lastInteractionFrame = settings.interactionFrame;
    steadyInteractions.clear();
    const uint32_t domainChannels = FluidChannelMask(authored.channel);
    for (const FluidInteraction& interaction : settings.interactions) {
        // 通道の重ならないものと、燃えない域への燃料は届かない。
        if ((interaction.channels & domainChannels) == 0u || (interaction.fuel && !layout.combustion))
            continue;
        const MATH::Vec3& extents = interaction.extents;
        const bool obstacle = interaction.kind == FluidInteractionKind::Obstacle;
        const float reach = obstacle && interaction.shape == FluidInteractionShape::Capsule ? extents.x + extents.y
                            : obstacle && interaction.shape == FluidInteractionShape::Box   ? MATH::Length(extents)
                                                                                            : extents.x;
        const bool emit = interaction.kind == FluidInteractionKind::Emit;
        // 注入はこのフレームに動いた線分のどこかが届けば入れる。
        const float swept = emit ? MATH::Length(interaction.displacement) : 0.0f;
        if (MATH::Length(interaction.worldPosition - domain.framePosition) > domainRadius + reach + swept)
            continue;
        if (interaction.kind == FluidInteractionKind::Impulse) {
            if (newInteractions && domain.carried.size() < kMaximumFluidInteractionsPerDomain) {
                const bool radial = MATH::Length(interaction.direction) <= 0.0f;
                domain.carried.push_back({interaction, radial ? kFluidRadialImpulseSeconds : 0.0});
            }
        } else if (emit) {
            if (newInteractions && advance && submission.deltaSeconds > 0.0f) {
                const MATH::Vec3 position = INTERNAL::RotateToFluidLocal(
                    domain.frameRotation, interaction.worldPosition - domain.framePosition);
                // 同じ注入（鍵）がまだ子步に入り切っていなければ同じ行へまとめる（子步の無いフレームが続いても 1 行）：
                // 残りの時間を足し、位置と強さは今のフレームのもの。掃く始点（最後に走った子步の終わり）は動かさない
                // （刻みがずれて行が残り続けても、掃く線分は前の子步の終わりから今の位置までに収まる）。
                const auto same = std::find_if(domain.carried.begin(), domain.carried.end(), [&](const auto& event) {
                    return interaction.key != 0u && event.interaction.kind == FluidInteractionKind::Emit &&
                           event.interaction.key == interaction.key;
                });
                if (same != domain.carried.end()) {
                    same->interaction = interaction;
                    same->remainingSeconds += submission.deltaSeconds;
                    same->position = position;
                    // 瞬間移動（生まれ直し・大きく飛んだ）は掃かず今の位置から（流体源の GatherSources と同じ）。
                    if (MATH::Length(position - same->start) >
                        kFluidTeleportSpeed * (std::max)(same->remainingSeconds, step))
                        same->start = position;
                } else if (domain.carried.size() < kMaximumFluidInteractionsPerDomain) {
                    // 新しい行の始点は、このフレームに域に対して動いた分だけ手前（服务が記した移動。瞬間移動は 0）。
                    const MATH::Vec3 moved = INTERNAL::RotateToFluidLocal(
                        domain.frameRotation, interaction.displacement - domainMotion * submission.deltaSeconds);
                    domain.carried.push_back({interaction, submission.deltaSeconds, position - moved, position});
                }
            }
        } else if (steadyInteractions.size() < kMaximumFluidInteractionsPerDomain) {
            steadyInteractions.push_back(interaction);
        }
    }

    // このフレームに烟があり得る砖块（預熱は 1 フレームに多くの子步を進めるので全部）。
    INTERNAL::ComputeFluidNeededBricks(domain, frameSources, frameMotion, advance && domain.prewarmSteps > 0u);
    const INTERNAL::FluidNeededBricks& needed = domain.needed;
    // 域の休眠：烟を入れるものが無く、それが最後にあった子步より後の回読が空（烟も活動も無い）の状態が続いたら眠る。
    // 粒子から注入を受けるフレームは注入の位置が分からないので眠らない。眠る時に体積を 0 に戻し（起きた時の空気は静止）、
    // 眠っている間は解かず描かない。烟を入れるものが現れたフレームに起きる。
    const bool quiet = !needed.everything && !needed.fed && !needed.any && domain.carried.empty() &&
                       !domain.needsClear && domain.prewarmSteps == 0u && !injectionWanted &&
                       domain.stats.totalBricks > 0u && domain.stats.readbackSteps >= domain.lastFedStep;
    bool enteringSleep = false;
    if (advance) {
        domain.quietSeconds = quiet ? domain.quietSeconds + submission.deltaSeconds : 0.0f;
        const bool sleep = quiet && domain.quietSeconds >= kSleepQuietSeconds;
        enteringSleep = sleep && !domain.asleep;
        domain.asleep = sleep;
    }
    uint32_t prewarmSteps = 0u;
    if (advance && domain.prewarmSteps > 0u) {
        prewarmSteps = static_cast<uint32_t>((std::min<uint64_t>)(domain.prewarmSteps, PrewarmStepsPerFrame(layout)));
        domain.prewarmSteps -= prewarmSteps;
        domain.clock.completedSteps += prewarmSteps;
    }
    if (domain.asleep)
        domain.clock.pendingSeconds = 0.0;
    const uint32_t steps = prewarmSteps + (domain.prewarmSteps > 0u || domain.asleep
                                               ? 0u
                                               : domain.clock.Advance(advance ? submission.deltaSeconds : 0.0, step,
                                                                      (std::max)(authored.maxSubsteps, 1u)));
    // 疎な域の住まい：子步の前に、この子步たちが烟を書く分块を貸す。眠っている域は貸した分块を返し切るまで続ける。
    if (steps > 0u || (domain.asleep && domain.resources.residency.residentTiles > 0u))
        INTERNAL::UpdateFluidDomainResidency(context, tilePool, domain);
    domain.stats.key = submission.key;
    std::copy(std::begin(layout.cells), std::end(layout.cells), domain.stats.cells);
    domain.stats.levels = layout.levels;
    domain.stats.bytes = domain.resources.bytes;
    domain.stats.sparse = domain.resources.residency.sparse;
    domain.stats.completedSteps = domain.clock.completedSteps;
    domain.stats.stepsThisFrame = steps;
    domain.stats.prewarmRemainingSeconds = static_cast<float>(static_cast<double>(domain.prewarmSteps) * step);
    domain.stats.asleep = domain.asleep;
    // 圧力を解く窓（このフレームの子步すべてが同じ窓）。眠っている域は解かない。
    domain.window = ResolvePressureWindow(domain, steadyInteractions, FluidClosedFaces(authored.boundary));
    if (domain.asleep) {
        domain.window = {};
        domain.window.empty = true;
    }
    const FluidPressureWindow& window = domain.window;
    for (int axis = 0; axis < 3; ++axis)
        domain.stats.pressureCells[axis] = window.empty ? 0u : window.size[axis];
    domain.pressureFraction = static_cast<float>(
        static_cast<double>(domain.stats.pressureCells[0]) * domain.stats.pressureCells[1] *
        domain.stats.pressureCells[2] / (static_cast<double>(layout.cells[0]) * layout.cells[1] * layout.cells[2]));
    domain.simulationSeconds =
        static_cast<float>(std::fmod(static_cast<double>(domain.clock.completedSteps) * step, 4096.0));
    if (domain.asleep && !enteringSleep)
        return;

    // 模型の形の源が読む距離の体積（無ければ「どこも外」の 1 格）。根の表はいつも埋めるので、作れなければこのフレームは解かない。
    domain.resources.shapeVolume = EnsureShapeVolume(frameShape);
    if (domain.resources.shapeVolume == nullptr)
        return;
    auto& upload = uploads[context.frameIndex % GFX::kFrameResourceCount];
    ID3D12GraphicsCommandList* commands = context.cmdList;
    const MATH::Vec3 up = INTERNAL::RotateToFluidLocal(domain.frameRotation, MATH::Vec3{0.0f, 1.0f, 0.0f});
    // flags：1 でこの子步の頭に汇の吸い込み量を 0 に戻す（フレームの最初の子步）、2 でこの子步の吸い込みを数える（預熱は数えない）。
    const auto uploadConstants = [&](uint64_t stepIndex, uint32_t interactionCount, const MATH::Vec3& inertia,
                                     uint32_t flags) -> D3D12_GPU_VIRTUAL_ADDRESS {
        const INTERNAL::FluidDomainConstantsGpu constants = INTERNAL::PackFluidDomainConstants(
            authored, domain.resources, static_cast<uint32_t>(frameSources.size()), step, stepIndex, up, inertia,
            frameWind, window, interactionCount, flags);
        const auto allocation = upload.Allocate(sizeof(constants));
        if (!allocation)
            return 0u;
        std::memcpy(allocation.cpuAddress, &constants, sizeof(constants));
        return allocation.gpuAddress;
    };
    // 子步 stepIndex の源の表。追っている源は始点から今の位置までを、預熱でない子步の数で等分した区間の終わりに置き、
    // その区間を掃かせる（預熱の子步は今の位置で掃かない）。burst は最初の子步だけ。
    const auto uploadSources = [&](uint32_t stepIndex) -> D3D12_GPU_VIRTUAL_ADDRESS {
        const size_t count = (std::max<size_t>)(1u, frameSources.size());
        const auto allocation = upload.Allocate(count * sizeof(INTERNAL::FluidSourceGpu));
        if (!allocation)
            return 0u;
        auto* table = static_cast<INTERNAL::FluidSourceGpu*>(allocation.cpuAddress);
        std::memset(table, 0, count * sizeof(INTERNAL::FluidSourceGpu));
        const float moving = static_cast<float>(steps - prewarmSteps);
        const float from = stepIndex < prewarmSteps ? 1.0f : static_cast<float>(stepIndex - prewarmSteps) / moving;
        const float to = stepIndex < prewarmSteps ? 1.0f : static_cast<float>(stepIndex - prewarmSteps + 1u) / moving;
        for (size_t index = 0; index < frameSources.size(); ++index) {
            FluidSourceSubmission placed = frameSources[index];
            const SourceMotion& motion = frameMotion[index];
            float burst = placed.burstDensity;
            MATH::Vec3 sweep{};
            if (motion.track >= 0) {
                const SourceTrack& track = domain.tracks[static_cast<size_t>(motion.track)];
                burst = track.pendingBurst;
                const MATH::Vec3 begin = MATH::Lerp(track.position, motion.position, from);
                const MATH::Vec3 end = MATH::Lerp(track.position, motion.position, to);
                placed.worldPosition = domain.framePosition + MATH::RotateVector(domain.frameRotation, end);
                placed.worldRotation =
                    MATH::MultiplyQ(domain.frameRotation, MATH::NlerpQ(track.rotation, motion.rotation, to));
                placed.worldScale = MATH::Lerp(track.scale, placed.worldScale, to);
                sweep = MATH::RotateVector(domain.frameRotation, end - begin);
            }
            table[index] = INTERNAL::PackFluidSource(placed, domain.framePosition, domain.frameRotation,
                                                     layout.cellSize, stepIndex == 0u ? burst : 0.0f, sweep);
        }
        return allocation.gpuAddress;
    };
    // 障碍物・力を先に、冲量と注入を後に置く（汇の吸い込み量は表の行ごとに数えるので、冲量と注入が子步の途中で切れても
    // 汇の行が動かないように）。冲量と注入は一度きりの事件なので落とさず、障碍物・力はその残りの席に入る。注入は残りの
    // 時間のうちこの子步の分（最大 1 子步）を入れる。
    const size_t steadyRows =
        (std::min)(steadyInteractions.size(), static_cast<size_t>(kMaximumFluidInteractionsPerDomain));
    const auto uploadInteractions = [&](uint32_t& outCount) -> D3D12_GPU_VIRTUAL_ADDRESS {
        const size_t carried = domain.carried.size();
        const size_t steady = (std::min)(steadyRows, kMaximumFluidInteractionsPerDomain - carried);
        const size_t count = steady + carried;
        outCount = static_cast<uint32_t>(count);
        const auto allocation = upload.Allocate((std::max<size_t>)(count, 1u) * sizeof(INTERNAL::FluidInteractionGpu));
        if (!allocation)
            return 0u;
        auto* table = static_cast<INTERNAL::FluidInteractionGpu*>(allocation.cpuAddress);
        std::memset(table, 0, sizeof(INTERNAL::FluidInteractionGpu));
        for (size_t index = 0; index < count; ++index) {
            if (index < steady) {
                table[index] = INTERNAL::PackFluidInteraction(steadyInteractions[index], domain.framePosition,
                                                              domain.frameRotation, domainVelocity, MATH::Vec3{}, 1.0f);
                continue;
            }
            const CarriedInteraction& event = domain.carried[index - steady];
            if (event.interaction.kind != FluidInteractionKind::Emit) {
                table[index] = INTERNAL::PackFluidInteraction(event.interaction, domain.framePosition,
                                                              domain.frameRotation, domainVelocity, MATH::Vec3{}, 1.0f);
                continue;
            }
            // 注入：この子步は始点からその終わりまでを掃く。相対風の域では、空気が域に対して流れた分も線分に足す。
            const MATH::Vec3 end = EmitSubstepEnd(event, step);
            FluidInteraction placed = event.interaction;
            placed.worldPosition = domain.framePosition + MATH::RotateVector(domain.frameRotation, end);
            table[index] =
                INTERNAL::PackFluidInteraction(placed, domain.framePosition, domain.frameRotation, domainVelocity,
                                               event.start - end + frameWind * static_cast<float>(step),
                                               static_cast<float>((std::min)(event.remainingSeconds, step) / step));
        }
        return allocation.gpuAddress;
    };

    // 粒子から注入を受ける域（このフレームに注入する層がある時、一度作った域はその後も）は注入の緩衝を持つ。
    bool injectionCreated = false;
    if ((injectionWanted || domain.resources.injection) &&
        !INTERNAL::EnsureFluidInjection(context.device, domain.resources, injectionCreated))
        HIKARI_LOG_WARN("[Fluid] particle injection buffer unavailable for " + submission.name);
    const D3D12_GPU_VIRTUAL_ADDRESS baseConstants = uploadConstants(domain.clock.completedSteps, 0u, {}, 0u);
    if (baseConstants == 0u)
        return;
    FluidRecorder recorder(commands, pipeline, domain.resources, baseConstants);
    if (injectionCreated)
        recorder.ClearInjection();
    if (domain.needsClear || enteringSleep) {
        for (auto& volume : domain.resources.velocity)
            recorder.Clear(volume);
        for (auto& volume : domain.resources.density)
            recorder.Clear(volume);
        for (auto& volume : domain.resources.fuel)
            recorder.Clear(volume);
        for (auto& volume : domain.resources.pressure)
            recorder.Clear(volume);
        domain.resources.pressureWindow = {};
        domain.needsClear = false;
        ++domain.densityVersion;
    }
    const uint64_t firstStep = domain.clock.completedSteps - steps;
    for (uint32_t index = 0u; index < steps; ++index) {
        uint32_t interactionCount = 0u;
        const D3D12_GPU_VIRTUAL_ADDRESS interactions = uploadInteractions(interactionCount);
        // 挂点の速度の変化は最初の子步で一度に入れる（その子步の加速度 = -Δv / 子步の時間）。
        const MATH::Vec3 inertia = index == 0u
                                       ? INTERNAL::RotateToFluidLocal(domain.frameRotation, domain.pendingInertia) *
                                             static_cast<float>(-authored.inertia * (1.0f - wind) / step)
                                       : MATH::Vec3{};
        // 4：粒子がこれまでに書いた注入をこの子步で受け取る（預熱でない最初の子步。子步の無いフレームは貯めたまま）。
        const uint32_t flags = (index == 0u ? 1u : 0u) | (index >= prewarmSteps ? 2u : 0u) |
                               (index == prewarmSteps && domain.resources.injection ? 4u : 0u);
        const D3D12_GPU_VIRTUAL_ADDRESS constants =
            uploadConstants(firstStep + index, interactionCount, inertia, flags);
        const D3D12_GPU_VIRTUAL_ADDRESS sources = uploadSources(index);
        if (constants == 0u || sources == 0u || interactions == 0u)
            break;
        FluidRecorder stepRecorder(commands, pipeline, domain.resources, constants);
        stepRecorder.Substep(domain.velocityIndex, domain.densityIndex, sources, interactions, vCycles, window);
        if (index == 0u)
            domain.pendingInertia = {};
        // 注入の始点を、この子步が掃いた終わりへ進める。
        for (CarriedInteraction& event : domain.carried) {
            if (event.interaction.kind == FluidInteractionKind::Emit)
                event.start = EmitSubstepEnd(event, step);
            event.remainingSeconds -= step;
        }
        std::erase_if(domain.carried, [](const CarriedInteraction& event) { return event.remainingSeconds <= 1.0e-9; });
    }
    stats.stepsThisFrame += steps;
    if (steps > prewarmSteps && domain.resources.injection)
        recorder.ClearInjection();
    if (steps > 0u) {
        ++domain.densityVersion;
        // 子步が今の位置まで掃いたので、始点を今の位置へ進める。
        for (size_t index = 0u; index < frameSources.size(); ++index) {
            if (frameMotion[index].track < 0)
                continue;
            SourceTrack& track = domain.tracks[static_cast<size_t>(frameMotion[index].track)];
            track.position = frameMotion[index].position;
            track.rotation = frameMotion[index].rotation;
            track.scale = frameSources[index].worldScale;
            track.elapsedSeconds = 0.0f;
            track.pendingBurst = 0.0f;
        }
    }
    // 烟を入れるものがあったフレーム：その子步を含む回読が届くまでは眠らない（子步がまだ走っていなければ次の子步から）。
    if (needed.fed || !domain.carried.empty())
        domain.lastFedStep = domain.clock.completedSteps + (steps > 0u ? 0u : 1u);

    // 占有・診断・汇の吸い込み量の回読は、子步を進めたフレームだけ（止まっている間は密度が変わらない）。
    const uint32_t slot = context.frameIndex % GFX::kFrameResourceCount;
    if (steps > 0u && !domain.readbackPending[slot]) {
        FluidRecorder statsRecorder(commands, pipeline, domain.resources, baseConstants);
        statsRecorder.Occupancy(domain.densityIndex);
        if (settings.diagnostics)
            statsRecorder.Diagnostics(domain.velocityIndex, domain.densityIndex);
        const bool glow = submission.reportGlow && authored.emissionIntensity > 0.0f;
        if (glow)
            statsRecorder.Glow(domain.velocityIndex, domain.densityIndex, authored.emissionTemperature,
                               authored.emissionHotTemperature);
        statsRecorder.CopyStats(domain.resources.readback[slot].Get());
        domain.readbackGlow[slot] = {glow, authored.emissionColor * authored.emissionIntensity,
                                     authored.emissionHotColor * authored.emissionIntensity, submission.localSpace};
        domain.readbackPending[slot] = true;
        domain.readbackFence[slot] = context.currentFrameRetireFenceValue;
        domain.readbackSteps[slot] = domain.clock.completedSteps;
        domain.readbackDiagnostics[slot] = settings.diagnostics;
        domain.readbackSinks[slot] = steps > prewarmSteps;
        auto& keys = domain.readbackSinkKeys[slot];
        keys.fill(0u);
        for (size_t row = 0u; row < steadyRows; ++row)
            keys[row] = steadyInteractions[row].reportKey;
    }
    if (sliceRequest && sliceRequest->key == domain.key) {
        const uint32_t axis = (std::min)(sliceRequest->axis, 2u);
        const uint32_t u = axis == 0u ? 1u : 0u, v = axis == 2u ? 1u : 2u;
        const uint32_t width = layout.cells[u], height = layout.cells[v];
        if (slice.size[0] != width || slice.size[1] != height) {
            INTERNAL::RetireVolume(context, slice);
            if (!INTERNAL::CreateFluidSliceTexture(context.device, DXGI_FORMAT_R16G16B16A16_FLOAT, width, height,
                                                   slice))
                INTERNAL::RetireVolume(context, slice);
        }
        if (slice.resource) {
            const uint32_t index =
                (std::min)(static_cast<uint32_t>(std::clamp(sliceRequest->position, 0.0f, 1.0f) * layout.cells[axis]),
                           layout.cells[axis] - 1u);
            recorder.Slice(domain.velocityIndex, domain.densityIndex, slice, sliceRequest->field, axis, index,
                           sliceRequest->visualize);
            const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(slice.resource.Get(), slice.state,
                                                                      D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                                                          D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            commands->ResourceBarrier(1, &barrier);
            slice.state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            sliceView = {slice.resource.Get(), slice.srv.gpu, width, height, true};
        }
    }
}

FluidVolumePass::FluidVolumePass() : impl_(std::make_unique<Impl>()) {}
FluidVolumePass::~FluidVolumePass() = default;

bool FluidVolumePass::PrepareFrame(const GFX::Context& context, const PARTICLES::ParticleRenderInput* input,
                                   const FluidFrameSettings& settings) {
    Impl& impl = *impl_;
    // 1 フレームに主視図と編集器の視図が続けて呼ぶ。数はフレーム（GPU の退役 fence）ごとに足し合わせる。
    if (context.currentFrameRetireFenceValue != impl.statsFrameFence || context.currentFrameRetireFenceValue == 0u) {
        impl.statsFrameFence = context.currentFrameRetireFenceValue;
        impl.stats.domains = 0u;
        impl.stats.lodDomains = 0u;
        impl.stats.frozenDomains = 0u;
        impl.stats.skippedDomains = 0u;
        impl.stats.stepsThisFrame = 0u;
        impl.stats.renderedDomains = 0u;
        impl.admitted.clear();
        impl.sliceView.valid = false;
        ++impl.poolFrame;
    }
    impl.stats.perDomain.clear();
    impl.renderList.clear();
    impl.flowView = {};
    if (context.device == nullptr || context.cmdList == nullptr)
        return true;
    if (impl.context.device != nullptr && impl.context.device != context.device) {
        Shutdown();
    }
    impl.context = context;
    impl.resourcePool.Trim(context, impl.poolFrame);
    {
        const INTERNAL::FluidDomainPoolStats pool = impl.resourcePool.GetStats();
        impl.stats.poolIdleDomains = pool.idleDomains;
        impl.stats.poolIdleBytes = pool.idleBytes;
        impl.stats.poolReused = pool.reused;
        impl.stats.poolCreated = pool.created;
        impl.stats.poolEvicted = pool.evicted;
        uint32_t descriptors = pool.idleDescriptors;
        for (const auto& domain : impl.domains)
            descriptors += INTERNAL::CountFluidDomainDescriptors(domain->resources);
        impl.stats.domainDescriptors = descriptors;
    }
    if (impl.sparseDevice != context.device) {
        impl.sparseDevice = context.device;
        impl.sparseSupported = INTERNAL::QueryFluidSparseSupport(context.device);
    }
    // 透明物体の描画は流体の無いフレームでも相機体積を束ねる。
    if (!impl.renderer.BeginFrame(context))
        ++impl.stats.resourceFailures;
    if (input == nullptr) {
        // 入力の無い視図でも、他の視図の域の統計は見せ続ける（編集器が読む）。
        for (const auto& domain : impl.domains)
            impl.stats.perDomain.push_back(domain->stats);
        return true;
    }
    for (const auto& key : input->retiredEmitters)
        for (size_t index = impl.domains.size(); index-- > 0u;)
            if (impl.domains[index]->key == key)
                impl.Retire(index);
    for (auto& domain : impl.domains)
        impl.ReadCompleted(*domain);
    if (input->fluids.empty()) {
        for (const auto& domain : impl.domains)
            impl.stats.perDomain.push_back(domain->stats);
        return true;
    }
    if (!impl.pipeline.Ensure(context.device))
        return false;
    ++impl.shapeFrame;
    impl.RetireIdleShapeVolumes();
    auto& uploads = impl.uploads[context.frameIndex % GFX::kFrameResourceCount];
    if (!uploads.IsInitialized() && !uploads.Init(context.device, 64u * 1024u, GFX::UPLOAD_TRAFFIC::Owner::Fluids))
        return false;
    uploads.ResetForFrame(context.currentFrameRetireFenceValue);
    impl.injectionWanted = std::any_of(
        input->emitters.begin(), input->emitters.end(),
        [](const PARTICLES::ParticleEmitterSubmission& emitter) { return emitter.simulation.InjectsFluid(); });

    const FluidQualityPolicy policy = ResolveFluidQualityPolicy(settings.quality);
    GFX::PIX::ScopedGpuEvent event(context.cmdList, GFX::PIX::kColorRender, "FluidSmoke.Simulate");
    GFX::GPU_PROFILE::ScopedGpuTimer timer(context.cmdList, GFX::GPU_PROFILE::Pass::FluidSimulation);
    ID3D12DescriptorHeap* heaps[] = {context.srvHeap};
    if (context.srvHeap != nullptr)
        context.cmdList->SetDescriptorHeaps(1, heaps);
    // 上限（画質の maxDomains）を超える時は、優先度の高い域から、同じ優先度なら相機に近い域から解く（Niagara が重要度と
    // 距離で残す実例を選ぶのと同じ）。前のフレームに解いた域は距離を 0.8 倍で比べ、ほぼ同じ距離の二つが相機の小さな動きで
    // フレームごとに入れ替わって烟が点滅しないようにする。
    const size_t count = input->fluids.size();
    impl.order.resize(count);
    impl.rank.resize(count);
    for (uint32_t index = 0u; index < count; ++index) {
        const FluidDomainSubmission& submission = input->fluids[index];
        const DomainState* previous = impl.Find(submission.key);
        const bool kept = previous != nullptr && previous->admittedFrame != UINT64_MAX &&
                          previous->admittedFrame + 1u >= input->frameIndex;
        impl.order[index] = index;
        impl.rank[index] = DomainDistance(submission, settings.viewerPosition) * (kept ? 0.8f : 1.0f);
    }
    std::stable_sort(impl.order.begin(), impl.order.end(), [&](uint32_t left, uint32_t right) {
        const FluidDomainSubmission& a = input->fluids[left];
        const FluidDomainSubmission& b = input->fluids[right];
        if (a.settings.priority != b.settings.priority)
            return a.settings.priority > b.settings.priority;
        return impl.rank[left] < impl.rank[right];
    });
    // 1 周目：解く域を選び（見えない域と上限を超えた域を外す）、作り直し、視図の LOD を決める。
    impl.planned.clear();
    for (const uint32_t order : impl.order) {
        const FluidDomainSubmission& submission = input->fluids[order];
        DomainState* domain = impl.Find(submission.key);
        if (domain == nullptr) {
            impl.domains.push_back(std::make_unique<DomainState>());
            domain = impl.domains.back().get();
            domain->key = submission.key;
        }
        domain->stats.key = submission.key;
        domain->stats.priority = submission.settings.priority;
        domain->stats.skippedByLimit = false;
        // 見えない（层の有効区間の外の）域と、上限を超えた域は解かない（状態はそのまま残る）。上限で外れた域は統計に印を
        // 付け、域ごとに一度だけ日誌へ書く。
        // 解かない域の光源は消す（光っていた域に一度だけ 0 を送る）。
        const bool admitted =
            std::find(impl.admitted.begin(), impl.admitted.end(), submission.key) != impl.admitted.end();
        const bool full = !admitted && impl.admitted.size() >= policy.maxDomains;
        const bool skip = !submission.visible || full;
        if (skip && submission.reportGlow && domain->glowLit)
            impl.PushGlow(*domain, {submission.key, submission.worldPosition, {}, submission.localSpace, {}});
        if (!submission.visible) {
            ++impl.stats.skippedDomains;
            continue;
        }
        if (full) {
            ++impl.stats.skippedDomains;
            domain->stats.skippedByLimit = true;
            if (!domain->limitWarned) {
                domain->limitWarned = true;
                WarnDomainLimit(submission, policy.maxDomains, DomainDistance(submission, settings.viewerPosition));
            }
            continue;
        }
        if (!admitted)
            impl.admitted.push_back(submission.key);
        domain->admittedFrame = input->frameIndex;
        if (!impl.PrepareDomain(*domain, submission, policy))
            continue;
        domain->lod = ResolveFluidSimulationLod(submission, domain->resources.layout.cellSize, settings, policy,
                                                (std::max)(domain->lod, domain->budgetLevel) - domain->budgetLevel);
        impl.planned.emplace_back(domain, order);
    }
    // 2 周目：見積もり（活動する砖块の割合は回読の値、まだ無ければ全部）が予算を超えれば、重要でない域から子步を長くし、
    // それでも超える域は止める。見積もりのフレームの時間は、1 フレームだけの詰まりを数えない（FluidPlanSeconds）。
    float longestSeconds = 0.0f;
    for (const auto& plan : impl.planned)
        longestSeconds = (std::max)(longestSeconds, input->fluids[plan.second].deltaSeconds);
    const double planScale = impl.planSeconds.Scale(input->frameIndex, longestSeconds);
    impl.budget.resize(impl.planned.size());
    for (size_t index = 0u; index < impl.planned.size(); ++index) {
        const DomainState& domain = *impl.planned[index].first;
        const FluidDomainSubmission& submission = input->fluids[impl.planned[index].second];
        const float active = domain.stats.totalBricks > 0u ? static_cast<float>(domain.stats.activeBricks) /
                                                                 static_cast<float>(domain.stats.totalBricks)
                                                           : 1.0f;
        INTERNAL::FluidBudgetEntry& entry = impl.budget[index];
        entry.level = domain.budgetLevel;
        entry.frozen = domain.frozen;
        entry.frozenFrames = domain.frozen ? static_cast<uint32_t>(input->frameIndex - domain.frozenSinceFrame) : 0u;
        for (uint32_t level = 0u; level < 3u; ++level) {
            const uint32_t lod = (std::min)(domain.lod + level, 2u);
            // 眠っている域は解かない。
            entry.cost[level] =
                domain.asleep
                    ? 0.0
                    : INTERNAL::EstimateFluidSolveCost(domain.resources.layout, active, domain.pressureFraction,
                                                       submission.deltaSeconds * planScale,
                                                       FluidSubstepSeconds(submission.settings, lod),
                                                       submission.settings.maxSubsteps, FluidVCycles(policy, lod));
        }
    }
    INTERNAL::AssignFluidBudget(impl.budget, impl.calibration.BudgetUnits(policy.solveBudgetMs));
    // 3 周目：解いて描く。止めた域は時間を進めず前の烟を描く（一度も解いていない域と預熱中の域は止めない）。
    uint32_t solved = 0u;
    double solvedUnits = 0.0;
    // 詰まったフレームは、見積もりより多くの子步を実際に解くので、換算の較正には使わない。
    bool unmodeled = planScale < 1.0;
    // 特効ごとの耗時（性能捕獲の perEffect）：域ごとの様子と見積もりをこのフレームの行へ渡す。
    const uint64_t profileFrame = TIME::GetFrameContext().frameIndex;
    const auto noteDomain = [profileFrame](const DomainState& domain, uint32_t tag) {
        if (tag == EFFECT_PROFILE::kNoTag)
            return;
        EFFECT_PROFILE::FluidDomainSample sample{};
        std::copy(std::begin(domain.stats.cells), std::end(domain.stats.cells), sample.cells);
        sample.levels = domain.stats.levels;
        sample.bytes = domain.stats.bytes;
        sample.activeBricks = domain.stats.activeBricks;
        sample.totalBricks = domain.stats.totalBricks;
        sample.stepsThisFrame = domain.stats.stepsThisFrame;
        sample.lod = domain.stats.lod;
        sample.budgetLevel = domain.stats.budgetLevel;
        sample.frozen = domain.stats.frozen;
        sample.asleep = domain.stats.asleep;
        sample.estimatedSolveMs = domain.stats.estimatedSolveMs;
        EFFECT_PROFILE::SetFluidDomain(profileFrame, tag, sample);
    };
    for (size_t index = 0u; index < impl.planned.size(); ++index) {
        DomainState* domain = impl.planned[index].first;
        const FluidDomainSubmission& submission = input->fluids[impl.planned[index].second];
        domain->budgetLevel = impl.budget[index].level;
        const bool wasFrozen = domain->frozen;
        domain->frozen =
            impl.budget[index].frozen && domain->prewarmSteps == 0u && domain->lastSimulatedFrame != UINT64_MAX;
        if (domain->frozen && !wasFrozen)
            domain->frozenSinceFrame = input->frameIndex;
        domain->lod = (std::min)(domain->lod + domain->budgetLevel, 2u);
        domain->stats.budgetLevel = domain->budgetLevel;
        domain->stats.frozen = domain->frozen;
        domain->stats.estimatedSolveMs = 0.0f;
        // 特効ごとの耗時：域ごとに解算の GPU 区間を測る（止めた域は解かないので区間なし）。
        const uint32_t profileTag =
            EFFECT_PROFILE::IsEnabled()
                ? EFFECT_PROFILE::BeginFluidDomain(profileFrame,
                                                   {submission.key.playbackNamespace, submission.key.playbackSlot,
                                                    submission.key.playbackGeneration},
                                                   submission.key.emitterIndex)
                : EFFECT_PROFILE::kNoTag;
        if (domain->frozen) {
            ++impl.stats.frozenDomains;
            noteDomain(*domain, profileTag);
        } else {
            const bool advance = domain->lastSimulatedFrame != input->frameIndex;
            domain->lastSimulatedFrame = input->frameIndex;
            unmodeled = unmodeled || domain->prewarmSteps > 0u;
            {
                const GFX::GPU_PROFILE::ScopedTaggedSpan solveSpan(
                    context.cmdList, EFFECT_PROFILE::GpuKind::FluidSimulation, profileTag);
                impl.Solve(*domain, submission, input->fluidSources, policy, settings, advance);
            }
            if (advance && !domain->asleep) {
                const INTERNAL::FluidBudgetEntry& entry = impl.budget[index];
                domain->stats.estimatedSolveMs =
                    static_cast<float>(impl.calibration.UnitsToMs(entry.cost[entry.level]));
            }
            noteDomain(*domain, profileTag);
            if (domain->asleep) {
                // 眠った域は描かない。光っていた域の光源は消す（一度だけ 0 を送る）。
                if (submission.reportGlow && domain->glowLit)
                    impl.PushGlow(*domain, {submission.key, submission.worldPosition, {}, submission.localSpace, {}});
                continue;
            }
            if (advance)
                solvedUnits += impl.budget[index].cost[impl.budget[index].level];
            ++solved;
            if (domain->stats.lod > 0u)
                ++impl.stats.lodDomains;
        }
        if (domain->prewarmSteps > 0u || impl.renderList.size() >= INTERNAL::kMaximumRenderedFluidDomains)
            continue;
        domain->unfinishedRestarts = 0u;
        // 描画の合計を域へ分ける重み：格の数 × 烟のある砖块の割合（多少でも描くので下限を置く）。
        EFFECT_PROFILE::MarkFluidDomainRendered(
            profileFrame, profileTag,
            static_cast<double>(domain->resources.layout.cells[0]) * domain->resources.layout.cells[1] *
                domain->resources.layout.cells[2] *
                (std::max)(domain->stats.totalBricks > 0u ? static_cast<double>(domain->stats.activeBricks) /
                                                                static_cast<double>(domain->stats.totalBricks)
                                                          : 1.0,
                           0.05));
        INTERNAL::FluidRenderDomain& render = impl.renderList.emplace_back();
        render.density = &domain->resources.density[domain->densityIndex];
        render.velocity = &domain->resources.velocity[domain->velocityIndex];
        render.light = &domain->resources.light;
        render.lightKey = &domain->resources.lightKey;
        render.densityVersion = domain->densityVersion;
        render.layout = domain->resources.layout;
        render.position = domain->framePosition;
        render.rotation = domain->frameRotation;
        render.settings = submission.settings;
        render.colorMultiplier = submission.colorMultiplier;
        render.simulationSeconds = domain->simulationSeconds;
        render.pendingSeconds =
            domain->frozen ? 0.0f : static_cast<float>((std::min)(domain->clock.pendingSeconds, domain->stepSeconds));
        render.frameVelocity =
            submission.localSpace
                ? domain->smoothedVelocity * (1.0f - std::clamp(submission.settings.relativeWind, 0.0f, 1.0f))
                : MATH::Vec3{};
        render.stats = domain->resources.stats.Get();
        render.statsState = &domain->resources.statsState;
        if (domain->resources.injection) {
            render.injection = domain->resources.injection->GetGPUVirtualAddress();
            std::copy(std::begin(domain->resources.injectionCells), std::end(domain->resources.injectionCells),
                      render.injectionCells);
        }
    }
    impl.flowView = impl.renderer.PrepareFlow(context, impl.renderList);
    impl.tilePool.Trim(context);
    // 解算の計時はフレームごとなので、時間を進めた視図（同じ描画入力の後の視図は進めない）の分だけ数える。
    if (solvedUnits > 0.0 || unmodeled)
        impl.calibration.Record(TIME::GetFrameContext().frameIndex, solvedUnits, unmodeled);
    impl.calibration.Update();
    impl.stats.domains += solved;
    impl.stats.bytes = 0u;
    for (const auto& domain : impl.domains) {
        impl.stats.bytes += domain->resources.bytes;
        impl.stats.perDomain.push_back(domain->stats);
    }
    return true;
}

bool FluidVolumePass::RenderVolumes(const GFX::Context& context, const FluidRenderView& view,
                                    const std::function<bool()>& bindSceneTarget) {
    Impl& impl = *impl_;
    if (impl.renderList.empty())
        return true;
    if (!impl.renderer.Render(context, view, impl.renderList, ResolveFluidQualityPolicy(view.quality),
                              bindSceneTarget)) {
        ++impl.stats.resourceFailures;
        return false;
    }
    impl.stats.renderedDomains = (std::max)(impl.stats.renderedDomains, static_cast<uint32_t>(impl.renderList.size()));
    return true;
}

bool FluidVolumePass::HasRenderableDomains() const noexcept { return !impl_->renderList.empty(); }

LIGHTING::CloudSolarVisibilityGpuData FluidVolumePass::PrepareSolarVisibility(const GFX::Context& context,
                                                                              const SceneEnvironment& environment) {
    Impl& impl = *impl_;
    std::array<INTERNAL::FluidRenderDomain, INTERNAL::kMaximumRenderedFluidDomains> casters{};
    size_t count = 0u;
    for (const INTERNAL::FluidRenderDomain& domain : impl.renderList)
        if (domain.settings.castShadows && count < casters.size())
            casters[count++] = domain;
    if (count == 0u)
        return {};
    const ATMOSPHERE::AtmosphereSolarState solar = ATMOSPHERE::BuildAtmosphereSolarState(environment);
    if (solar.sunRadiance <= 0.0f)
        return {};
    return impl.renderer.RenderSolarVisibility(context, {casters.data(), count}, solar.sunDirection);
}
FluidCameraVolumeView FluidVolumePass::GetCameraVolume() const noexcept { return impl_->renderer.GetCameraVolume(); }
FluidFlowView FluidVolumePass::GetFlowView() const noexcept { return impl_->flowView; }

void FluidVolumePass::ReleaseNamespace(uint64_t playbackNamespace) {
    impl_->renderList.clear();
    for (size_t index = impl_->domains.size(); index-- > 0u;)
        if (impl_->domains[index]->key.playbackNamespace == playbackNamespace)
            impl_->Retire(index);
}

void FluidVolumePass::Shutdown() {
    Impl& impl = *impl_;
    impl.renderList.clear();
    impl.renderer.Shutdown(impl.context);
    while (!impl.domains.empty())
        impl.Retire(impl.domains.size() - 1u);
    impl.resourcePool.Clear(impl.context);
    INTERNAL::RetireVolume(impl.context, impl.slice);
    for (auto& entry : impl.shapeVolumes)
        INTERNAL::RetireVolume(impl.context, entry->volume);
    impl.shapeVolumes.clear();
    impl.tilePool.Reset(impl.context);
    impl.sparseDevice = nullptr;
    impl.sparseSupported = false;
    impl.pipeline.Retire(impl.context);
    for (auto& upload : impl.uploads)
        upload.Finalize(&impl.context);
    impl.stats = {};
    impl.sliceView = {};
}

void FluidVolumePass::RequestDebugSlice(const FluidDebugSliceRequest& request) { impl_->sliceRequest = request; }
void FluidVolumePass::ClearDebugSlice() {
    impl_->sliceRequest.reset();
    impl_->sliceView = {};
}
FluidDebugSliceView FluidVolumePass::GetDebugSlice() const noexcept { return impl_->sliceView; }
const FluidVolumePassStats& FluidVolumePass::GetStats() const noexcept { return impl_->stats; }

void FluidVolumePass::TakeSinkReports(std::vector<FluidSinkReport>& out) {
    out.insert(out.end(), impl_->sinkReports.begin(), impl_->sinkReports.end());
    impl_->sinkReports.clear();
}

void FluidVolumePass::TakeGlowReports(const PARTICLES::ParticleRenderInput* input, std::vector<FluidGlowReport>& out) {
    if (input == nullptr)
        return;
    std::erase_if(impl_->glowReports, [&](const FluidGlowReport& report) {
        if (impl_->Find(report.key) == nullptr)
            return true;
        const bool mine = std::any_of(input->fluids.begin(), input->fluids.end(),
                                      [&](const FluidDomainSubmission& domain) { return domain.key == report.key; });
        if (mine)
            out.push_back(report);
        return mine;
    });
}

} // namespace HIKARI::RENDER3D::FLUID

#include "Render3D/Vfx/HIKARI_ParticleGpuDrivenPass.h"
#include "Core/Hashing/HIKARI_HashCombine.h"
#include "Gfx/HIKARI_UploadTraffic.h"
#include "Core/Numeric/HIKARI_NonZero.h"
#include "Render3D/Vfx/HIKARI_ParticleCapacity.h"
#include "Render3D/Vfx/HIKARI_ParticleGeometryLayout.h"
#include "Render3D/Vfx/HIKARI_ParticleCompositionRenderer.h"
#include "Render3D/Vfx/HIKARI_FluidVolumePass.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "RenderContracts/Asset/HIKARI_AssetRegistry.h"
#include "Core/HIKARI_Logger.h"
#include "Core/HIKARI_TimeService.h"
#include "Gfx/HIKARI_GpuFrameProfiler.h"
#include "Gfx/HIKARI_PixProfiler.h"
#include "Render3D/Core/HIKARI_Material.h"
#include "Render3D/Material/HIKARI_GpuMaterialProjection.h"
#include "Render3D/Material/HIKARI_GpuMaterialRegistry.h"
#include "Render3D/Material/HIKARI_MaterialTextureUsage.h"
#include "RenderCore/Resources/Descriptors/HIKARI_RenderResourceDescriptorAccess.h"
#include "RenderCore/Resources/Descriptors/HIKARI_RenderResourceDescriptorPool.h"
#include "RenderCore/Resources/HIKARI_TextureResourceSystem.h"
#include "Render3D/Resources/HIKARI_ClusterGeometryResourceSystem.h"
#include "Render3D/Vfx/HIKARI_GpuParticleParameterPacking.h"
#include "Render3D/Vfx/Internal/HIKARI_GpuParticleShaderInterop.h"
#include "Render3D/Vfx/Internal/HIKARI_GpuParticleStorage.h"
#include "Render3D/Vfx/Internal/HIKARI_ParticleGpuDrivenPipelineState.h"
#include "Render3D/Vfx/Internal/HIKARI_ParticleMaterialResolver.h"
#include "RenderCore/Targets/HIKARI_RenderTarget2D.h"

namespace HIKARI::RENDER3D::PARTICLES {
namespace {
using INTERNAL::BuildGpuParticleEmitterParameters;
using INTERNAL::GpuParticleCompactConstants;
using INTERNAL::GpuParticleDrawConstants;
using INTERNAL::GpuParticleEmitterParameters;
using INTERNAL::GpuParticleShapeState;
using INTERNAL::GpuParticleSimulationConstants;
using INTERNAL::MakeGpuParticleFloat4;
using INTERNAL::ResolvedParticleMaterial;

inline constexpr uint32_t kThreadGroupSize = kParticleAllocationGranularity;

uint64_t HashEmitterKey(const ParticleEmitterInstanceKey& key) noexcept {
    uint64_t value = key.playbackNamespace;
    value = HASH::Combine(value, key.playbackSlot);
    value = HASH::Combine(value, key.playbackGeneration);
    return HASH::Combine(value, key.emitterIndex);
}

struct ParticleEmitterInstanceKeyHasher {
    size_t operator()(const ParticleEmitterInstanceKey& key) const noexcept {
        return static_cast<size_t>(HashEmitterKey(key));
    }
};

// 特効ごとの耗時（EFFECT_PROFILE）用。実例の鍵は層の番号を除いたもの。
EFFECT_PROFILE::InstanceKey ProfileKey(const ParticleEmitterInstanceKey& key) noexcept {
    return {key.playbackNamespace, key.playbackSlot, key.playbackGeneration};
}

bool SameInstance(const ParticleEmitterInstanceKey& left, const ParticleEmitterInstanceKey& right) noexcept {
    return left.playbackNamespace == right.playbackNamespace && left.playbackSlot == right.playbackSlot &&
           left.playbackGeneration == right.playbackGeneration;
}

// 模擬の GPU 区間：同じ実例の層は連続した 1 区間にし、実例が変わるたびに切り替える（有効でなければ何もしない）。
class SimulationSpanSwitcher final {
public:
    explicit SimulationSpanSwitcher(ID3D12GraphicsCommandList* cmd) noexcept : cmd_(cmd) {}
    ~SimulationSpanSwitcher() { Close(); }
    SimulationSpanSwitcher(const SimulationSpanSwitcher&) = delete;
    SimulationSpanSwitcher& operator=(const SimulationSpanSwitcher&) = delete;

    void Switch(uint32_t tag) {
        if (tag == tag_)
            return;
        Close();
        tag_ = tag;
        active_ = GFX::GPU_PROFILE::BeginTaggedSpan(cmd_, EFFECT_PROFILE::GpuKind::Simulation, tag);
    }
    void Close() {
        if (active_)
            GFX::GPU_PROFILE::EndTaggedSpan(cmd_);
        active_ = false;
        tag_ = EFFECT_PROFILE::kNoTag;
    }

private:
    ID3D12GraphicsCommandList* cmd_ = nullptr;
    uint32_t tag_ = EFFECT_PROFILE::kNoTag;
    bool active_ = false;
};

// 描画 1 つぶんの GPU 区間（隣り合う描画は GPU 上で重なるので近似）と、コマンドを記録する CPU の時間。合成は合成ごとに
// 1 つ作り、その中の層の描画には作らない（二重に数えない）。
class DrawProfileScope final {
public:
    DrawProfileScope(ID3D12GraphicsCommandList* cmd, uint64_t frame, const ParticleEmitterInstanceKey& key)
        : tag_(EFFECT_PROFILE::IsEnabled() ? EFFECT_PROFILE::FindOrAddInstance(frame, ProfileKey(key))
                                           : EFFECT_PROFILE::kNoTag),
          span_(cmd, EFFECT_PROFILE::GpuKind::Draw, tag_), record_(frame, tag_, EFFECT_PROFILE::CpuKind::Record) {}

private:
    uint32_t tag_;
    GFX::GPU_PROFILE::ScopedTaggedSpan span_;
    EFFECT_PROFILE::ScopedCpuTime record_;
};

struct FreeRange {
    uint32_t offset = 0u;
    uint32_t count = 0u;
};

struct EmitterAllocation {
    uint32_t offset = 0u;
    uint32_t reservedCapacity = 0u;
    uint32_t activeCapacity = 0u;
    uint32_t spawnCursor = 0u;
    bool resetPending = true;
    uint64_t lastSimulatedFrame = (std::numeric_limits<uint64_t>::max)();
    uint32_t highestSimulationOrdinal = 0u;
    bool simulatedThisFrame = false;
    // 事件で生成する層の GPU の游標の番号（使う時に割り当て、割り当てを返す時に戻す）と、事件で生成したフレーム。
    uint32_t eventCursor = UINT32_MAX;
    uint64_t eventSpawnFrame = (std::numeric_limits<uint64_t>::max)();
};

// 網格出力（Model 形状）の層が描く模型の簇（GpuParticleShapeState の末尾へ写す）。
struct ParticleModelDraw {
    uint32_t descriptorIndex = UINT32_MAX;
    uint32_t clusterCount = 0u;
    uint32_t spanCount = 0u;
    float radius = 0.0f;
    std::array<uint32_t, kMaximumParticleModelClusterSpans> spanFirst{};
    std::array<uint32_t, kMaximumParticleModelClusterSpans> spanEnd{};
};

struct DrawItem {
    ParticleEmitterInstanceKey key{};
    ParticleEmitterRenderParameters render{};
    ParticleModelDraw model{};
    MATH::Vec3 worldPosition{0.0f, 0.0f, 0.0f};
    uint32_t particleOffset = 0u;
    uint32_t particleCapacity = 0u;
    uint32_t aliveIndexBase = 0u;
    uint32_t materialIndex = 0u;
    uint32_t drawIndex = 0u;
    bool materialReady = false;
    ResolvedParticleMaterial resolvedMaterial{};
};

struct DrawOrderEntry {
    uint32_t itemIndex = 0u;
    float cameraDistanceSquared = 0.0f;
};

uint32_t AlignParticleCount(uint32_t value) noexcept {
    const auto aligned = AlignParticleCapacity(value);
    return aligned <= UINT32_MAX ? static_cast<uint32_t>(aligned) : 0u;
}

uint32_t DispatchGroupCount(uint32_t value) noexcept { return (value + kThreadGroupSize - 1u) / kThreadGroupSize; }

// 形状（ジオメトリ）段が読む per-draw パラメータを組み立てる唯一の実装。
GpuParticleShapeState BuildShapeState(const ParticleEmitterRenderParameters& render, const ParticleModelDraw& model) {
    GpuParticleShapeState state{};
    state.renderShapeParamsA = MakeGpuParticleFloat4(render.ribbonWidth, render.ringOuterRadius, render.ringInnerRadius,
                                                     render.ringStartAngleRadians);
    // 変形パラメータは専用フィールド（バッファに余裕があるため
    // 形状ごとのスロット使い回しは不要）。
    state.bendAmount = render.bendAmount;
    state.twistRadians = render.twistRadians;
    state.renderUvParams = MakeGpuParticleFloat4((std::max)(render.uvTileLength, 1.0e-4f), render.uvTilingU,
                                                 render.uvTilingV, render.uvRotationRadians);
    state.renderAnchor = MakeGpuParticleFloat4(render.anchor.x, render.anchor.y, render.anchor.z, 0.0f);
    state.renderUvMode = (render.uvMode == 1u ? 1u : 0u) | (render.uvSwapAxes != 0u ? 2u : 0u);
    state.shapeParam0 = std::bit_cast<uint32_t>(render.cylinderTopRadius);
    state.shapeParam1 = std::bit_cast<uint32_t>(render.cylinderBottomRadius);
    state.shapeParam2 = std::bit_cast<uint32_t>(render.coneBaseRadius);
    state.shapeParam3 = render.torusMajorRadius;
    state.shapeParam4 = render.torusMinorRadius;
    state.shapeParam5 = render.capsuleRadius;
    state.billboardAxis = static_cast<float>(render.billboardAxis);
    state.spatialCount = static_cast<uint32_t>((std::min)(render.spatialEffects.size(), state.spatialEffects.size()));
    const auto pack = [](const MATH::Vec4& v) { return MakeGpuParticleFloat4(v.x, v.y, v.z, v.w); };
    for (uint32_t i = 0; i < state.spatialCount; ++i) {
        const auto& effect = render.spatialEffects[i];
        auto& gpu = state.spatialEffects[i];
        gpu.metadata =
            MakeGpuParticleFloat4(float(effect.kind), effect.mix, float(effect.mask), effect.maskInvert ? 1.0f : 0.0f);
        gpu.parameters = pack(effect.parameters);
        gpu.parameters2 = pack(effect.parameters2);
        gpu.maskParameters = pack(effect.maskParameters);
        gpu.origin = MakeGpuParticleFloat4(effect.origin.x, effect.origin.y, effect.origin.z, 0);
        gpu.rotation =
            MakeGpuParticleFloat4(effect.rotation.x, effect.rotation.y, effect.rotation.z, effect.rotation.w);
        gpu.scale = MakeGpuParticleFloat4(effect.scale.x, effect.scale.y, effect.scale.z, 0);
    }
    state.modelDescriptorIndex = model.descriptorIndex;
    state.modelClusterCount = model.clusterCount;
    state.modelSpanCount = model.spanCount;
    state.modelRadius = model.radius;
    state.modelSpanFirst = model.spanFirst;
    state.modelSpanEnd = model.spanEnd;
    return state;
}

// 読み込み済みの簇幾何から、最も細かい LOD の簇の区間・総数・包囲半径を取る。区間が多すぎる・簇が多すぎる模型は
// 描かない（失敗の理由を返す）。
const char* BuildParticleModelDraw(const ClusterGeometryResourceRecord& record, ParticleModelDraw& outDraw) {
    outDraw = {};
    std::vector<std::pair<uint32_t, uint32_t>> ranges{};
    for (const CLUSTER::ClusterGeometrySurfaceLodRange& range : record.surfaceLodRanges)
        if (range.lodIndex == 0u && range.clusterCount != 0u)
            ranges.emplace_back(range.firstCluster, range.clusterCount);
    std::sort(ranges.begin(), ranges.end());
    // 隣り合う区間は一つにまとめる（簇番号が続いていれば同じ区間）。
    uint32_t total = 0u;
    uint32_t nextCluster = 0u;
    for (const auto& [first, count] : ranges) {
        if (outDraw.spanCount == 0u || first != nextCluster) {
            if (outDraw.spanCount == kMaximumParticleModelClusterSpans)
                return "the model has too many separate surfaces for mesh output";
            outDraw.spanFirst[outDraw.spanCount++] = first;
        }
        total += count;
        outDraw.spanEnd[outDraw.spanCount - 1u] = total;
        nextCluster = first + count;
    }
    if (total == 0u)
        return "the model has no clusters";
    if (total > kMaximumParticleModelClusters)
        return "the model has more clusters than mesh output can draw";
    const MATH::Vec4& minimum = record.layout.localBoundsMin;
    const MATH::Vec4& maximum = record.layout.localBoundsMax;
    const float x = (std::max)(std::abs(minimum.x), std::abs(maximum.x));
    const float y = (std::max)(std::abs(minimum.y), std::abs(maximum.y));
    const float z = (std::max)(std::abs(minimum.z), std::abs(maximum.z));
    outDraw.radius = std::sqrt(x * x + y * y + z * z);
    outDraw.clusterCount = total;
    outDraw.descriptorIndex = record.srv.descriptorIndex;
    return nullptr;
}
} // namespace

struct ParticleGpuDrivenPass::Impl {
    GFX::Context context{};
    // このフレームに粒子が乗る流体（Render3D_ParticleSimulation.hlsl の t1..t4 と b1）。流体の無い枠を埋める空の
    // Texture3D 記述子（資源なし、読むと 0）。
    FLUID::FluidFlowView fluidFlow{};
    RenderResourceView fluidFlowFallback{};
    // 場景深度碰撞：主視图の透明の段で撮った深度の視图（次のフレームの模拟が b2 で読む）と、撮ったフレーム。
    INTERNAL::GpuParticleCollisionView collisionView{};
    uint64_t collisionCaptureFrame = (std::numeric_limits<uint64_t>::max)();
    // 粒子の事件：このフレームに事件の区を振った層（区の番号は並びの位置）、区を清めたフレーム、事件で生成する層の游標の
    // 空き番号と次に配る番号、全ての層を進めた後に派発する事件の生成。
    std::vector<ParticleEmitterInstanceKey> eventRegions{};
    uint64_t eventClearFrame = (std::numeric_limits<uint64_t>::max)();
    std::vector<uint32_t> freeEventCursors{};
    uint32_t nextEventCursor = 0u;
    struct EventSpawn {
        GpuParticleSimulationConstants constants{};
        uint32_t threads = 0u;
        D3D12_GPU_VIRTUAL_ADDRESS emitterAddress = 0u;
        // 特効ごとの耗時の実例の行（有効でなければ kNoTag）。
        uint32_t profileTag = EFFECT_PROFILE::kNoTag;
    };
    std::vector<EventSpawn> eventSpawns{};
    // 特効ごとの耗時：存活粒子数の回読の待ち（フレーム槽ごと）。圧縮した draw counter を写したフレームと、そのフレームの
    // GPU の fence、写しの数と、写しごとの draw index → 実例の行（tag）の表。同じ槽を使い直す時に読む。
    struct AliveSlot {
        uint64_t frame = (std::numeric_limits<uint64_t>::max)();
        uint64_t fence = 0u;
        uint32_t snapshots = 0u;
        std::array<std::vector<uint32_t>, INTERNAL::GpuParticleStorage::kAliveSnapshots> tags{};
    };
    std::array<AliveSlot, GFX::kFrameResourceCount> aliveSlots{};
    std::vector<uint32_t> aliveScratch{};
    std::vector<uint32_t> aliveBest{};
    // 碰撞の視図の定数を書いたフレーム。同じフレームの二つ目の視図は書かない（常駐の定数は GPU が最後の値を読むので、
    // 先の視図が撮った後に書くと先の視図の模拟まで「碰撞しない」になる）。
    uint64_t collisionViewFrame = (std::numeric_limits<uint64_t>::max)();
    INTERNAL::GpuParticleStorage storage{};
    INTERNAL::ParticleGpuDrivenPipelineState pipelines{};
    INTERNAL::ParticleMaterialResolver materialResolver{};
    std::unordered_map<ParticleEmitterInstanceKey, EmitterAllocation, ParticleEmitterInstanceKeyHasher> allocations{};
    std::vector<FreeRange> freeRanges{};
    std::vector<ParticleComposition> compositions;
    ParticleCompositionRenderer compositionRenderer;
    std::unordered_map<ParticleEmitterInstanceKey, size_t, ParticleEmitterInstanceKeyHasher> compositionIndices;
    std::unordered_map<ParticleEmitterInstanceKey, uint32_t, ParticleEmitterInstanceKeyHasher> itemIndices;
    std::vector<ParticleEmitterInstanceKey> compositionLookupKeys, itemLookupKeys;
    std::vector<bool> renderedCompositions;
    std::vector<DrawItem> drawItems{};
    std::vector<DrawOrderEntry> drawOrder{};
    // 歪み層の的（戦闘の画面歪み遮罩）。この view の描画解像度で持ち、歪み層のある frame だけ描き直す
    RenderTarget2D distortionMask{};
    std::unordered_set<std::string> residentStandardTextures{};
    // 網格出力の模型：GUID ごとの簇幾何のパスと源の鍵（資産登録の版ごとに引き直す）、その版で読み込みを試したか。
    // 報告済みの問題（一つの模型の同じ問題は一度だけ書く）と、描画の時に未準備だった模型（次のフレームの頭で予熱する）。
    struct ModelEntry {
        uint64_t registryId = 0u;
        uint64_t registryRevision = 0u;
        std::string path{};
        std::string sourceKey{};
        bool loadAttempted = false;
    };
    std::unordered_map<std::string, ModelEntry> modelEntries{};
    std::unordered_set<std::string> reportedModelProblems{};
    std::vector<std::string> pendingModelLoads{};
    uint64_t prewarmedRegistryId = 0u;
    uint64_t prewarmedRegistryRevision = 0u;
    const std::vector<VfxPrewarmMaterial>* prewarmedEngineMaterials = nullptr;
    ParticleGpuDrivenPassStats stats{};
    uint32_t emitterPageCapacity = 0u;
    uint32_t emitterUploadCapacity = 0u;
    uint32_t emitterUploadCursor = 0u;
    uint32_t shapeUploadCursor = 0u;
    D3D12_GPU_VIRTUAL_ADDRESS preparedShapeAddress = 0u;
    uint32_t uploadFrameSlot = (std::numeric_limits<uint32_t>::max)();
    uint64_t uploadFrameSerial = (std::numeric_limits<uint64_t>::max)();
    uint64_t lastCompactionLayoutVersion = 0u;
    uint64_t materialSyncRetryVersion = 0u;
    bool drawBuffersValid = false;
    bool initialized = false;
    bool initializationAttempted = false;
    // 直前の準備が失敗した理由（成功時は空）。呼び出し側の診断用。
    const char* lastPrepareFailure = "";

    void ResetFrameStats() noexcept {
        stats.simulatedEmitters = 0u;
        stats.simulationSkippedEmitters = 0u;
        stats.compactedEmitters = 0u;
        stats.compactionReuseFrames = 0u;
        stats.drawnEmitters = 0u;
        stats.spawnedParticles = 0u;
        stats.simulationFailures = 0u;
        stats.materialFailures = 0u;
        stats.compactedCapacityThreads = 0u;
        stats.indirectDispatchCommands = 0u;
        stats.spriteDispatchCommands = 0u;
        stats.stripDispatchCommands = 0u;
        stats.inputAccepted = false;
        stats.simulationAccepted = false;
        stats.simulationAcceptedToken = {};
    }

    bool EnsureStandardTextureResidency(const ParticleRenderFrameSource& source, const ParticleRenderInput& input) {
        if (source.assetRegistry == nullptr) {
            return std::none_of(input.emitters.begin(), input.emitters.end(),
                                [](const ParticleEmitterSubmission& submission) {
                                    return submission.drawAfterSimulation &&
                                           (IsCustomParticleMaterial(submission.render.materialMode) ||
                                            !submission.render.colorTextureAssetGuid.empty());
                                });
        }

        std::vector<TextureResourceLoadRequest> requests{};
        std::vector<std::string> residencyKeys{};
        std::unordered_set<std::string> queuedResidencyKeys{};
        std::unordered_set<std::string> requiredGuids{};
        // 一つの破損した VFX が、他の正常な依存資源の予熱まで妨げないようにする。
        bool dependenciesValid = true;

        const auto queueTexture = [&source, this, &requests, &residencyKeys, &queuedResidencyKeys](
                                      std::string_view guid, std::string name, TextureResourceColorSpace colorSpace) {
            const auto* descriptor = source.assetRegistry->FindAs<TextureAssetDescriptor>(AssetGuid{std::string(guid)});
            if (descriptor == nullptr || descriptor->sourcePath.empty()) {
                HIKARI_LOG_ERROR("[ParticleGpuDrivenPass][TexturePreloadMissing] " + std::string(guid));
                return false;
            }
            const std::string residencyKey = std::to_string(source.assetRegistry->GetInstanceId()) + ":" +
                                             std::to_string(source.assetRegistry->GetRevision()) + ":" +
                                             std::string(guid) + ":" + descriptor->sourcePath + ":" +
                                             std::to_string(static_cast<uint32_t>(colorSpace));
            if (residentStandardTextures.contains(residencyKey) || !queuedResidencyKeys.insert(residencyKey).second) {
                return true;
            }
            requests.push_back({
                std::move(name),
                descriptor->sourcePath,
                colorSpace,
            });
            residencyKeys.push_back(residencyKey);
            return true;
        };

        for (const ParticleEmitterSubmission& submission : input.emitters) {
            if (!submission.drawAfterSimulation || IsCustomParticleMaterial(submission.render.materialMode) ||
                submission.render.colorTextureAssetGuid.empty()) {
                continue;
            }
            requiredGuids.insert(submission.render.colorTextureAssetGuid);
        }

        for (const std::string& guid : requiredGuids) {
            if (!queueTexture(guid, "material_asset/standard:" + guid + "/baseColor",
                              MaterialTextureColorSpace(MaterialTextureUsage::BaseColor))) {
                dependenciesValid = false;
            }
        }

        std::unordered_set<std::string> customMaterialGuids{};
        for (const ParticleEmitterSubmission& submission : input.emitters) {
            if (!submission.drawAfterSimulation || !IsCustomParticleMaterial(submission.render.materialMode) ||
                submission.render.materialAssetGuid.empty() ||
                !customMaterialGuids.insert(submission.render.materialAssetGuid).second) {
                continue;
            }
            const std::string& materialGuid = submission.render.materialAssetGuid;
            const auto* material = source.assetRegistry->FindAs<MaterialAssetDescriptor>(AssetGuid{materialGuid});
            if (material == nullptr || !material->compileResult.success) {
                HIKARI_LOG_ERROR("[ParticleGpuDrivenPass]"
                                 "[MaterialPreloadMissing] " +
                                 materialGuid);
                dependenciesValid = false;
                continue;
            }
            for (const MaterialProgramResourceBinding& binding : material->compileResult.program.resources) {
                if (!binding.assetGuid.IsValid() || binding.type != MaterialResourceType::Texture2D ||
                    binding.semantic == MaterialResourceSemantic::Ramp) {
                    continue;
                }
                const bool srgb = binding.semantic == MaterialResourceSemantic::BaseColor ||
                                  binding.semantic == MaterialResourceSemantic::Emissive ||
                                  binding.semantic == MaterialResourceSemantic::SpecularColor ||
                                  binding.semantic == MaterialResourceSemantic::MatCap;
                if (!queueTexture(binding.assetGuid.value,
                                  "material_program/" + materialGuid + "/" + binding.resourceId,
                                  srgb ? TextureResourceColorSpace::Srgb : TextureResourceColorSpace::Linear)) {
                    dependenciesValid = false;
                }
            }
        }
        if (requests.empty())
            return dependenciesValid;

        TextureResourceBatchLoadStats loadStats{};
        const std::vector<TextureResourceHandle> handles = PreloadTextureResourcesWithColorSpace(requests, &loadStats);
        bool resident = handles.size() == requests.size();
        const size_t count = (std::min)(handles.size(), residencyKeys.size());
        for (size_t index = 0u; index < count; ++index) {
            if (GetTextureResourceBackendHandle(handles[index]) < 0) {
                resident = false;
                continue;
            }
            residentStandardTextures.insert(residencyKeys[index]);
        }
        if (!resident) {
            HIKARI_LOG_ERROR("[ParticleGpuDrivenPass][TexturePreloadFailed] requested=" +
                             std::to_string(loadStats.requested) + " failed=" + std::to_string(loadStats.failed));
        }
        return resident && dependenciesValid;
    }

    ModelEntry& FindModelEntry(const std::string& guid, const AssetRegistry* registry) {
        ModelEntry& entry = modelEntries[guid];
        const uint64_t registryId = registry != nullptr ? registry->GetInstanceId() : 0u;
        const uint64_t registryRevision = registry != nullptr ? registry->GetRevision() : 0u;
        if (entry.registryId != registryId || entry.registryRevision != registryRevision) {
            entry = {};
            entry.registryId = registryId;
            entry.registryRevision = registryRevision;
            const auto* descriptor =
                registry != nullptr ? registry->FindAs<ModelAssetDescriptor>(AssetGuid{guid}) : nullptr;
            // パスの組み立ては場面の物体と同じ関数（相対パスは作業ディレクトリ＝プロジェクトの根から解決）。
            if (descriptor != nullptr) {
                entry.path = ResolveModelClusteredGeometryPath(*descriptor, {});
                entry.sourceKey = BuildClusterGeometryResourceSourceKey(entry.path);
            }
        }
        return entry;
    }

    void ReportModelProblem(const std::string& guid, const std::string& problem, bool warning) {
        if (!reportedModelProblems.insert(guid + ":" + problem).second)
            return;
        const std::string message = "[ParticleGpuDrivenPass][ModelOutput] model " + guid + ": " + problem;
        if (warning)
            HIKARI_LOG_WARN(message);
        else
            HIKARI_LOG_INFO(message);
    }

    // 予熱：資産登録の版ごとに一度だけ簇幾何を読み込む（読み込み済みなら更新だけ確かめる）。描画の途中では呼ばない。
    void PrewarmModel(const std::string& guid, const AssetRegistry* registry) {
        ModelEntry& entry = FindModelEntry(guid, registry);
        if (entry.sourceKey.empty()) {
            ReportModelProblem(guid, "it is not registered or has no imported cluster geometry", true);
            return;
        }
        if (entry.loadAttempted)
            return;
        entry.loadAttempted = true;
        if (!LoadClusterGeometryResource(entry.path))
            ReportModelProblem(guid, "failed to load its cluster geometry " + entry.path, true);
    }

    // 描画の準備：読み込み済みの簇幾何だけを引く。未準備ならこのフレームは描かず、次のフレームの頭で予熱する。
    bool ResolveModel(const std::string& guid, const AssetRegistry* registry, ParticleModelDraw& outDraw) {
        ModelEntry& entry = FindModelEntry(guid, registry);
        const ClusterGeometryResourceRecord* record =
            entry.sourceKey.empty() ? nullptr : FindReadyClusterGeometryResource(entry.sourceKey);
        if (record == nullptr) {
            if (!entry.loadAttempted &&
                std::find(pendingModelLoads.begin(), pendingModelLoads.end(), guid) == pendingModelLoads.end())
                pendingModelLoads.push_back(guid);
            if (entry.loadAttempted)
                ReportModelProblem(guid, "its cluster geometry is not available; the layer is not drawn", true);
            else
                ReportModelProblem(guid, "its cluster geometry is not loaded yet; the layer is skipped until it is",
                                   false);
            return false;
        }
        if (const char* problem = BuildParticleModelDraw(*record, outDraw)) {
            ReportModelProblem(guid, problem, true);
            return false;
        }
        return true;
    }

    void CoalesceFreeRanges() {
        std::sort(freeRanges.begin(), freeRanges.end(),
                  [](const FreeRange& lhs, const FreeRange& rhs) { return lhs.offset < rhs.offset; });
        std::vector<FreeRange> merged{};
        merged.reserve(freeRanges.size());
        for (const FreeRange& range : freeRanges) {
            if (range.count == 0u)
                continue;
            if (!merged.empty() && merged.back().offset + merged.back().count == range.offset) {
                merged.back().count += range.count;
            } else {
                merged.push_back(range);
            }
        }
        freeRanges = std::move(merged);
    }

    uint32_t RegionOf(const ParticleEmitterInstanceKey& key) const noexcept {
        const auto found = std::find(eventRegions.begin(), eventRegions.end(), key);
        return found == eventRegions.end() ? UINT32_MAX : static_cast<uint32_t>(found - eventRegions.begin());
    }

    uint32_t AcquireEventCursor() noexcept {
        if (!freeEventCursors.empty()) {
            const uint32_t cursor = freeEventCursors.back();
            freeEventCursors.pop_back();
            return cursor;
        }
        return nextEventCursor < INTERNAL::HIKARI_PARTICLE_EVENT_CURSORS ? nextEventCursor++ : UINT32_MAX;
    }

    void ReturnEventCursor(EmitterAllocation& allocation) {
        if (allocation.eventCursor != UINT32_MAX)
            freeEventCursors.push_back(allocation.eventCursor);
        allocation.eventCursor = UINT32_MAX;
    }

    void ReleaseAllocation(const ParticleEmitterInstanceKey& key) {
        const auto found = allocations.find(key);
        if (found == allocations.end())
            return;
        ReturnEventCursor(found->second);
        freeRanges.push_back({found->second.offset, found->second.reservedCapacity});
        allocations.erase(found);
        drawBuffersValid = false;
        CoalesceFreeRanges();
    }

    void ReleaseNamespace(uint64_t playbackNamespace) {
        if (playbackNamespace == 0u)
            return;
        for (auto allocation = allocations.begin(); allocation != allocations.end();) {
            if (allocation->first.playbackNamespace != playbackNamespace) {
                ++allocation;
                continue;
            }
            ReturnEventCursor(allocation->second);
            freeRanges.push_back({allocation->second.offset, allocation->second.reservedCapacity});
            allocation = allocations.erase(allocation);
        }
        std::erase_if(drawItems, [playbackNamespace](const DrawItem& item) {
            return item.key.playbackNamespace == playbackNamespace;
        });
        drawBuffersValid = false;
        CoalesceFreeRanges();
        RefreshAllocationStats();
    }

    void RefreshAllocationStats() {
        stats.activeEmitters = static_cast<uint32_t>(allocations.size());
        stats.allocatedParticles = 0u;
        for (const auto& [key, allocation] : allocations) {
            (void)key;
            stats.allocatedParticles += allocation.reservedCapacity;
        }
    }

    EmitterAllocation* AcquireAllocation(const ParticleEmitterInstanceKey& key, uint32_t requestedCapacity,
                                         bool& outputReset) {
        outputReset = false;
        const uint32_t alignedCapacity = AlignParticleCount(requestedCapacity);
        if (alignedCapacity == 0u || alignedCapacity > stats.particleCapacity) {
            ++stats.allocationFailures;
            return nullptr;
        }
        auto existing = allocations.find(key);
        if (existing != allocations.end() && existing->second.reservedCapacity >= alignedCapacity) {
            if (existing->second.activeCapacity != requestedCapacity) {
                existing->second.activeCapacity = requestedCapacity;
                existing->second.spawnCursor = 0u;
                existing->second.resetPending = true;
                outputReset = true;
            }
            return &existing->second;
        }
        if (existing != allocations.end()) {
            ReleaseAllocation(key);
            outputReset = true;
        }
        for (size_t index = 0u; index < freeRanges.size(); ++index) {
            FreeRange& range = freeRanges[index];
            if (range.count < alignedCapacity)
                continue;
            EmitterAllocation allocation{};
            allocation.offset = range.offset;
            allocation.reservedCapacity = alignedCapacity;
            allocation.activeCapacity = requestedCapacity;
            range.offset += alignedCapacity;
            range.count -= alignedCapacity;
            if (range.count == 0u) {
                freeRanges.erase(freeRanges.begin() + static_cast<std::ptrdiff_t>(index));
            }
            auto [inserted, success] = allocations.emplace(key, allocation);
            (void)success;
            outputReset = true;
            return &inserted->second;
        }
        ++stats.allocationFailures;
        return nullptr;
    }

    void DispatchSimulation(uint32_t pipelineIndex, const GpuParticleSimulationConstants& constants,
                            uint32_t threadCount, D3D12_GPU_VIRTUAL_ADDRESS emitterAddress) {
        ID3D12PipelineState* pipeline = pipelines.GetSimulationPipeline(pipelineIndex);
        if (threadCount == 0u || pipeline == nullptr || emitterAddress == 0u || context.cmdList == nullptr) {
            return;
        }
        context.cmdList->SetComputeRootSignature(pipelines.GetSimulationRootSignature());
        context.cmdList->SetPipelineState(pipeline);
        context.cmdList->SetComputeRootDescriptorTable(0u, storage.GetParticleUavGpuHandle());
        context.cmdList->SetComputeRootShaderResourceView(1u, emitterAddress);
        context.cmdList->SetComputeRoot32BitConstants(2u, sizeof(constants) / sizeof(uint32_t), &constants, 0u);
        // 根の 3..7 は流体が無い時も有効な値で埋める（D3D12 は根の引数を全て設定してから派発する）。域の数は
        // constants.flags にあり、その先の枠と域の表は shader が読まない：空いた枠は空の記述子、域が無ければ域の表の
        // 位置にこの派発の発射器の上传を置く。
        for (uint32_t slot = 0u; slot < FLUID::kMaximumFluidFlowDomains; ++slot)
            context.cmdList->SetComputeRootDescriptorTable(3u + slot, slot < fluidFlow.count ? fluidFlow.velocity[slot]
                                                                                             : fluidFlowFallback.gpu);
        context.cmdList->SetComputeRootConstantBufferView(7u,
                                                          fluidFlow.count > 0u ? fluidFlow.domains : emitterAddress);
        const D3D12_GPU_VIRTUAL_ADDRESS collisionViewAddress =
            storage.GetCollisionViewGpuAddress(context.frameIndex % GFX::kFrameResourceCount);
        context.cmdList->SetComputeRootDescriptorTable(8u, storage.GetCollisionDepthSrv());
        context.cmdList->SetComputeRootConstantBufferView(9u, collisionViewAddress != 0u ? collisionViewAddress
                                                                                         : emitterAddress);
        context.cmdList->SetComputeRootDescriptorTable(10u, storage.GetNullCollisionDepthUav());
        context.cmdList->SetComputeRootUnorderedAccessView(11u, storage.GetEventGpuAddress());
        BindFluidInjection();
        context.cmdList->Dispatch(DispatchGroupCount(threadCount), 1u, 1u);
    }

    // 12〜15：流体への注入の緩衝（受け取らない域と空きの枠は事件の緩衝で埋める。shader は域の表の印で読み分ける）。
    void BindFluidInjection() const {
        for (uint32_t slot = 0u; slot < FLUID::kMaximumFluidFlowDomains; ++slot)
            context.cmdList->SetComputeRootUnorderedAccessView(
                12u + slot, slot < fluidFlow.count && fluidFlow.injection[slot] != 0u ? fluidFlow.injection[slot]
                                                                                      : storage.GetEventGpuAddress());
    }

    void InsertGlobalUavBarrier() const {
        const D3D12_RESOURCE_BARRIER barrier = CD3DX12_RESOURCE_BARRIER::UAV(nullptr);
        context.cmdList->ResourceBarrier(1u, &barrier);
    }

    // 視図の深度を半解像度の碰撞深度へ撮り、その視图を次のフレームの模拟へ残す（1 フレームに最初の 1 度）。深度は透明の段で
    // 読み取りの状態（NON_PIXEL_SHADER_RESOURCE を含む）。
    void CaptureCollisionDepth(const ParticleGpuDrivenDrawBindings& bindings) {
        const uint64_t frame = TIME::GetFrameContext().frameIndex;
        ID3D12PipelineState* pipeline = pipelines.GetSimulationPipeline(INTERNAL::kParticleCollisionDepthPipeline);
        const uint32_t width = (bindings.width + 1u) / 2u;
        const uint32_t height = (bindings.height + 1u) / 2u;
        if (collisionCaptureFrame == frame || pipeline == nullptr || bindings.sceneDepth.ptr == 0u ||
            !storage.EnsureCollisionDepth(context, width, height))
            return;
        collisionCaptureFrame = frame;
        storage.TransitionCollisionDepth(context, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        ID3D12DescriptorHeap* heaps[] = {context.srvHeap};
        context.cmdList->SetDescriptorHeaps(1u, heaps);
        context.cmdList->SetComputeRootSignature(pipelines.GetSimulationRootSignature());
        context.cmdList->SetPipelineState(pipeline);
        // CollisionDepthCS が読むのは 8（場景の深度）と 10（書き先）だけ。他の根も有効な値で埋める。
        const GpuParticleSimulationConstants unused{};
        const D3D12_GPU_VIRTUAL_ADDRESS anyBuffer = storage.GetParticleGpuAddress();
        context.cmdList->SetComputeRootDescriptorTable(0u, storage.GetParticleUavGpuHandle());
        context.cmdList->SetComputeRootShaderResourceView(1u, anyBuffer);
        context.cmdList->SetComputeRoot32BitConstants(2u, sizeof(unused) / sizeof(uint32_t), &unused, 0u);
        for (uint32_t slot = 0u; slot < FLUID::kMaximumFluidFlowDomains; ++slot)
            context.cmdList->SetComputeRootDescriptorTable(3u + slot, fluidFlowFallback.gpu);
        context.cmdList->SetComputeRootConstantBufferView(7u, anyBuffer);
        context.cmdList->SetComputeRootDescriptorTable(8u, bindings.sceneDepth);
        context.cmdList->SetComputeRootConstantBufferView(9u, anyBuffer);
        context.cmdList->SetComputeRootDescriptorTable(10u, storage.GetCollisionDepthUav());
        context.cmdList->SetComputeRootUnorderedAccessView(11u, storage.GetEventGpuAddress());
        BindFluidInjection();
        context.cmdList->Dispatch((width + 7u) / 8u, (height + 7u) / 8u, 1u);
        storage.TransitionCollisionDepth(context, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        collisionView.viewProj = bindings.collisionViewProj;
        collisionView.invViewProj = MATH::Inverse(bindings.collisionViewProj);
        collisionView.size = {static_cast<float>(width), static_cast<float>(height), 1.0f / static_cast<float>(width),
                              1.0f / static_cast<float>(height)};
        collisionView.camera = {bindings.cameraPosition.x, bindings.cameraPosition.y, bindings.cameraPosition.z, 1.0f};
    }

    bool SimulateEmitter(const ParticleEmitterSubmission& submission, EmitterAllocation& allocation, bool reset,
                         uint32_t emitterUploadIndex, uint32_t frameResourceIndex) {
        const INTERNAL::GpuParticleEmitterUploadAddress address =
            INTERNAL::ResolveGpuParticleEmitterUploadAddress(emitterUploadIndex, emitterPageCapacity);
        if (!address.valid)
            return false;
        const D3D12_GPU_VIRTUAL_ADDRESS emitterAddress =
            storage.GetEmitterUploadGpuAddress(frameResourceIndex, address.pageIndex);
        if (emitterAddress == 0u)
            return false;

        GpuParticleSimulationConstants constants{};
        constants.particleOffset = allocation.offset;
        constants.particleCapacity = allocation.activeCapacity;
        constants.emitterIndex = address.elementIndex;
        constants.spawnCursor = allocation.spawnCursor;
        constants.spawnCount = (std::min)(submission.spawnCount, allocation.activeCapacity);
        constants.randomSeed = submission.randomSeed;
        constants.deltaSeconds = (std::max)(submission.deltaSeconds, 0.0f);
        constants.flags = fluidFlow.count << INTERNAL::kGpuParticleFluidFlowShift;
        if (submission.directShape) {
            constants.flags |= 1u;
            DispatchSimulation(0u, constants, allocation.activeCapacity, emitterAddress);
            storage.InsertUavBarrier(context);
            ++stats.simulatedEmitters;
            return true;
        }
        if (reset || submission.resetSimulation) {
            DispatchSimulation(0u, constants, allocation.activeCapacity, emitterAddress);
            storage.InsertUavBarrier(context);
        } else if (constants.deltaSeconds > 0.0f) {
            DispatchSimulation(1u, constants, allocation.activeCapacity, emitterAddress);
            storage.InsertUavBarrier(context);
        }
        if (constants.spawnCount > 0u) {
            DispatchSimulation(2u, constants, constants.spawnCount, emitterAddress);
            storage.InsertUavBarrier(context);
            allocation.spawnCursor = (allocation.spawnCursor + constants.spawnCount) % allocation.activeCapacity;
            stats.spawnedParticles += constants.spawnCount;
        }
        ++stats.simulatedEmitters;
        return true;
    }

    bool SyncMaterials(const ParticleRenderFrameSource& source, MATERIAL::GpuMaterialRegistry& registry,
                       uint64_t layoutVersion, uint64_t sourceVersion) {
        const ParticleRenderInput& input = *source.input;
        const uintptr_t identity = MakeParticleMaterialSourceIdentity(input.sourceIdentity, source.input);
        const MATERIAL::GpuMaterialSourceSyncMode mode = registry.BeginSourceSync(
            identity, layoutVersion, sourceVersion, sourceVersion, static_cast<uint32_t>(drawItems.size()));
        if (mode == MATERIAL::GpuMaterialSourceSyncMode::None) {
            const std::span<const uint32_t> bindings = registry.GetSourceBindings(identity);
            if (bindings.size() < drawItems.size())
                return false;
            bool allResolved = true;
            for (size_t index = 0u; index < drawItems.size(); ++index) {
                drawItems[index].materialIndex = bindings[index];
                drawItems[index].materialReady = bindings[index] != MATERIAL::kInvalidGpuMaterialIndex;
                allResolved = drawItems[index].materialReady && allResolved;
            }
            return allResolved;
        }

        bool allResolved = true;
        for (uint32_t index = 0u; index < static_cast<uint32_t>(drawItems.size()); ++index) {
            DrawItem& item = drawItems[index];
            MATERIAL::GpuMaterialProjection projection{};
            if (item.resolvedMaterial.rejected) {
                projection.baseColor = {1.0f, 0.0f, 1.0f, 1.0f};
            }
            const Material* material = item.resolvedMaterial.material;
            if (material != nullptr) {
                projection = MATERIAL::BuildRuntimeMaterialGpuProjection(*material);
            }
            const auto key = INTERNAL::BuildParticleMaterialSourceKey(material, item.render, HashEmitterKey(item.key),
                                                                      identity, item.resolvedMaterial.rejected);
            item.materialIndex =
                registry.ResolveAndBindSource(index, key, MATERIAL::PackGpuMaterialData(projection), true);
            if (item.materialIndex == MATERIAL::kInvalidGpuMaterialIndex) {
                allResolved = false;
                continue;
            }
            if (material != nullptr) {
                const std::vector<uint32_t> resources =
                    MATERIAL::ResolveMaterialProgramResourceDescriptorIndices(*material);
                auto parameters = material->GetMaterialProgramParameterBlock();
                std::vector<MATH::Vec4> animated;
                if (!item.render.animatedParameters.empty()) {
                    animated.assign(parameters.begin(), parameters.end());
                    for (const auto& value : item.render.animatedParameters)
                        if (value.slot < animated.size())
                            animated[value.slot].x = value.value;
                    parameters = animated;
                }
                if (!registry.UpdateProgramBlocks(item.materialIndex, material->GetMaterialProgramId(), parameters,
                                                  resources, material->GetMaterialProgramInstanceFlags())) {
                    allResolved = false;
                    item.materialIndex = MATERIAL::kInvalidGpuMaterialIndex;
                    continue;
                }
            }
            item.materialReady = true;
        }
        registry.EndSourceSync();
        return allResolved;
    }

    // 特効ごとの耗時：圧縮の区間は 1 フレームに 1 つで、実例の容量の比で分けて数える（その重みをここで渡す）。
    void NoteCompactionWeights(uint64_t frameSerial) const {
        for (const DrawItem& item : drawItems) {
            EFFECT_PROFILE::AddCompactWeight(frameSerial,
                                             EFFECT_PROFILE::FindOrAddInstance(frameSerial, ProfileKey(item.key)),
                                             item.particleCapacity);
        }
    }

    // 同じ槽を前に使ったフレームの存活数を読み、特効ごとの耗時へ渡す。同じ実例の層は合計し、視図ごとの写しは最大を取る。
    void ConsumeAliveReadback(uint32_t frameSlot, uint64_t frameSerial) {
        AliveSlot& slot = aliveSlots[frameSlot];
        if (slot.snapshots == 0u || slot.frame == frameSerial)
            return;
        const uint32_t snapshots = slot.snapshots;
        slot.snapshots = 0u;
        // GPU が写しを終えていなければ読まない（待たない）。
        if (!EFFECT_PROFILE::IsEnabled() || context.frameFence == nullptr ||
            context.frameFence->GetCompletedValue() < slot.fence)
            return;
        aliveBest.clear();
        for (uint32_t snapshot = 0u; snapshot < snapshots; ++snapshot) {
            const std::vector<uint32_t>& tags = slot.tags[snapshot];
            const uint32_t* counters =
                storage.MapAliveReadback(frameSlot, snapshot, static_cast<uint32_t>(tags.size()));
            if (counters == nullptr)
                continue;
            aliveScratch.clear();
            for (size_t index = 0u; index < tags.size(); ++index) {
                if (tags[index] == EFFECT_PROFILE::kNoTag)
                    continue;
                if (aliveScratch.size() <= tags[index])
                    aliveScratch.resize(size_t{tags[index]} + 1u, 0u);
                aliveScratch[tags[index]] += counters[index];
            }
            storage.UnmapAliveReadback();
            if (aliveBest.size() < aliveScratch.size())
                aliveBest.resize(aliveScratch.size(), 0u);
            for (size_t tag = 0u; tag < aliveScratch.size(); ++tag)
                aliveBest[tag] = (std::max)(aliveBest[tag], aliveScratch[tag]);
        }
        for (size_t tag = 0u; tag < aliveBest.size(); ++tag)
            EFFECT_PROFILE::SubmitAlive(slot.frame, static_cast<uint32_t>(tag), aliveBest[tag]);
    }

    // 特効ごとの耗時：圧縮した draw counter（層ごとの存活数）をこのフレーム槽の読み戻しへ写す。視図ごとに 1 枚。
    void RecordAliveSnapshot(uint32_t frameSlot, uint64_t frameSerial) {
        AliveSlot& slot = aliveSlots[frameSlot];
        if (slot.frame != frameSerial) {
            slot.frame = frameSerial;
            slot.fence = context.currentFrameRetireFenceValue;
            slot.snapshots = 0u;
        }
        const uint32_t count = static_cast<uint32_t>(drawItems.size());
        if (slot.snapshots >= INTERNAL::GpuParticleStorage::kAliveSnapshots || count == 0u ||
            !storage.EnsureAliveReadback(context.device) ||
            !storage.CopyDrawCountersToReadback(context, frameSlot, slot.snapshots, count)) {
            return;
        }
        std::vector<uint32_t>& tags = slot.tags[slot.snapshots];
        tags.assign(count, EFFECT_PROFILE::kNoTag);
        for (const DrawItem& item : drawItems) {
            if (item.drawIndex < count)
                tags[item.drawIndex] = EFFECT_PROFILE::FindOrAddInstance(frameSerial, ProfileKey(item.key));
        }
        ++slot.snapshots;
    }

    void CompactDrawItems() {
        if (context.cmdList == nullptr || drawItems.empty())
            return;
        const uint64_t profileFrame = TIME::GetFrameContext().frameIndex;
        if (EFFECT_PROFILE::IsEnabled())
            NoteCompactionWeights(profileFrame);
        GFX::GPU_PROFILE::ScopedTaggedSpan compactSpan(context.cmdList, EFFECT_PROFILE::GpuKind::Compact, 0u);
        storage.Transition(context, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        storage.TransitionAliveIndices(context, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        storage.TransitionDrawCounters(context, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        storage.TransitionDrawArguments(context, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        context.cmdList->SetComputeRootSignature(pipelines.GetCompactionRootSignature());
        context.cmdList->SetComputeRootDescriptorTable(0u, storage.GetParticleUavGpuHandle());
        context.cmdList->SetComputeRootUnorderedAccessView(1u, storage.GetAliveIndexGpuAddress());
        context.cmdList->SetComputeRootUnorderedAccessView(2u, storage.GetDrawCounterGpuAddress());
        context.cmdList->SetComputeRootUnorderedAccessView(3u, storage.GetDrawArgumentGpuAddress());
        // 独立した emitter の UAV は段階ごとにまとめて同期する。
        // reset -> compact -> args の依存は保持し、emitter 間の不要な停止を除く。
        for (uint32_t phase = 0; phase < 3; ++phase) {
            context.cmdList->SetPipelineState(pipelines.GetCompactionPipeline(phase));
            for (const DrawItem& item : drawItems) {
                GpuParticleCompactConstants constants{};
                constants.particleOffset = item.particleOffset;
                constants.particleCapacity = item.particleCapacity;
                constants.drawIndex = item.drawIndex;
                constants.aliveIndexBase = item.aliveIndexBase;
                context.cmdList->SetComputeRoot32BitConstants(4u, sizeof(constants) / sizeof(uint32_t), &constants, 0u);
                context.cmdList->Dispatch(phase == 1 ? DispatchGroupCount(item.particleCapacity) : 1u, 1u, 1u);
            }
            if (phase == 0)
                storage.InsertDrawResetUavBarrier(context);
            if (phase == 1)
                storage.InsertDrawCounterUavBarrier(context);
        }
        stats.compactedEmitters += static_cast<uint32_t>(drawItems.size());
        for (const auto& item : drawItems)
            stats.compactedCapacityThreads += item.particleCapacity;
        storage.Transition(context, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        storage.TransitionAliveIndices(context, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        storage.TransitionDrawCounters(context, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        storage.TransitionDrawArguments(context, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
    }

    bool PrepareFrame(const GFX::Context& newContext, const ParticleRenderFrameSource* source,
                      MATERIAL::GpuMaterialRegistry& registry) {
        context = newContext;
        drawItems.clear();
        compositions.clear();
        ResetFrameStats();
        if (source == nullptr || source->input == nullptr) {
            drawBuffersValid = false;
            stats.inputAccepted = true;
            return true;
        }
        const ParticleRenderInput& input = *source->input;
        compositions = input.compositions;
        for (const ParticleEmitterInstanceKey& retired : input.retiredEmitters) {
            ReleaseAllocation(retired);
        }
        if (input.emitters.empty()) {
            drawBuffersValid = false;
            RefreshAllocationStats();
            stats.inputAccepted = true;
            stats.simulationAccepted = true;
            stats.simulationAcceptedToken = input.GetDeliveryToken();
            return true;
        }
        if (!initialized) {
            lastPrepareFailure = initializationAttempted ? "initialization failed" : "not initialized";
            return false;
        }
        if (context.cmdList == nullptr || context.srvHeap == nullptr || !storage.IsReady()) {
            lastPrepareFailure = "storage not ready";
            return false;
        }
        if (!EnsureStandardTextureResidency(*source, input)) {
            ++stats.materialFailures;
            RefreshAllocationStats();
            lastPrepareFailure = "texture residency";
            return false;
        }
        GFX::PIX::ScopedGpuEvent simulationEvent(context.cmdList, GFX::PIX::kColorRender, "Particles.SimulateCompact");
        GFX::GPU_PROFILE::ScopedGpuTimer simulationTimer(context.cmdList, GFX::GPU_PROFILE::Pass::ParticleSimulation);
        const uint64_t frameSerial = TIME::GetFrameContext().frameIndex;
        if (uploadFrameSerial != frameSerial || uploadFrameSlot != context.frameIndex) {
            uploadFrameSerial = frameSerial;
            uploadFrameSlot = context.frameIndex;
            emitterUploadCursor = 0u;
            shapeUploadCursor = 0u;
        }
        ID3D12DescriptorHeap* heaps[] = {context.srvHeap};
        context.cmdList->SetDescriptorHeaps(1u, heaps);
        const uint32_t frameResourceIndex = context.frameIndex % GFX::kFrameResourceCount;
        // 特効ごとの耗時：模擬は実例ごとの GPU 区間に分け、CPU の準備時間は層ごとに実例の行へ足す。前に使った槽の存活数も読む。
        const bool profiling = EFFECT_PROFILE::IsEnabled();
        ConsumeAliveReadback(frameResourceIndex, frameSerial);
        SimulationSpanSwitcher simulationSpans(context.cmdList);
        if (!input.emitters.empty() && collisionViewFrame != frameSerial) {
            collisionViewFrame = frameSerial;
            // 撮ったのが前のフレームでなければ（主視图が描かれていない間、相機は動いているかもしれない）碰撞しない。
            INTERNAL::GpuParticleCollisionView view = collisionView;
            if (collisionCaptureFrame + 1u != frameSerial)
                view.camera.w = 0.0f;
            storage.WriteCollisionView(frameResourceIndex, view);
        }
        // 粒子の事件：事件を出す層へこのフレームの区を順に振る（事件で生成する層は元の層の区を読む）。区の数はフレームに一度
        // だけ、どの層も進める前に清める（同じフレームの二つ目の視図は層を進めないので事件を出さない）。
        eventRegions.clear();
        eventSpawns.clear();
        for (const ParticleEmitterSubmission& submission : input.emitters)
            if (submission.simulation.eventKinds != 0u && eventRegions.size() < INTERNAL::HIKARI_PARTICLE_EVENT_REGIONS)
                eventRegions.push_back(submission.key);
        if (!eventRegions.empty() && eventClearFrame != frameSerial) {
            eventClearFrame = frameSerial;
            DispatchSimulation(INTERNAL::kParticleEventClearPipeline, {}, INTERNAL::HIKARI_PARTICLE_EVENT_REGIONS,
                               storage.GetParticleGpuAddress());
            InsertGlobalUavBarrier();
        }
        std::unordered_map<ParticleEmitterInstanceKey, size_t, ParticleEmitterInstanceKeyHasher> drawItemIndices{};
        uint64_t layoutVersion = 1469598103934665603ull;
        uint64_t materialVersion = 1099511628211ull;
        bool simulatedAny = false;
        bool inputAccepted = true;
        bool simulationAccepted = true;
        ParticleEmitterInstanceKey profileKey{};
        uint32_t profileTag = EFFECT_PROFILE::kNoTag;
        for (const ParticleEmitterSubmission& submission : input.emitters) {
            // 同じ実例の層は連続して並ぶので、実例が変わった時だけ行を引く。
            if (profiling && (profileTag == EFFECT_PROFILE::kNoTag || !SameInstance(profileKey, submission.key))) {
                profileKey = submission.key;
                profileTag = EFFECT_PROFILE::FindOrAddInstance(frameSerial, ProfileKey(submission.key));
            }
            const EFFECT_PROFILE::ScopedCpuTime prepareTime(
                frameSerial, profiling ? profileTag : EFFECT_PROFILE::kNoTag, EFFECT_PROFILE::CpuKind::Prepare);
            bool reset = false;
            EmitterAllocation* allocation = AcquireAllocation(submission.key, submission.simulation.capacity, reset);
            if (allocation == nullptr) {
                inputAccepted = false;
                simulationAccepted = false;
                continue;
            }
            if (allocation->lastSimulatedFrame != input.frameIndex) {
                allocation->lastSimulatedFrame = input.frameIndex;
                allocation->highestSimulationOrdinal = 0u;
                allocation->simulatedThisFrame = false;
            }
            const bool hasSimulationWork = reset || allocation->resetPending || submission.directShape ||
                                           submission.resetSimulation || submission.spawnCount > 0u ||
                                           submission.deltaSeconds > 0.0f;
            const bool needsSimulation =
                hasSimulationWork && (!allocation->simulatedThisFrame ||
                                      submission.simulationOrdinal > allocation->highestSimulationOrdinal);
            if (needsSimulation) {
                if (emitterUploadCursor >= emitterUploadCapacity) {
                    ++stats.simulationFailures;
                    inputAccepted = false;
                    simulationAccepted = false;
                    continue;
                }
                simulationSpans.Switch(profiling ? profileTag : EFFECT_PROFILE::kNoTag);
                const uint32_t emitterUploadIndex = emitterUploadCursor++;
                storage.Transition(context, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                const INTERNAL::GpuParticleEmitterUploadAddress address =
                    INTERNAL::ResolveGpuParticleEmitterUploadAddress(emitterUploadIndex, emitterPageCapacity);
                GpuParticleEmitterParameters parameters = BuildGpuParticleEmitterParameters(submission);
                const uint32_t producerRegion = RegionOf(submission.key);
                const ParticleEmitterInstanceKey sourceKey{
                    submission.key.playbackNamespace, submission.key.playbackSlot, submission.key.playbackGeneration,
                    submission.simulation.eventSourceEmitter};
                const uint32_t consumerRegion =
                    submission.simulation.eventSourceEmitter != UINT32_MAX ? RegionOf(sourceKey) : UINT32_MAX;
                if (consumerRegion != UINT32_MAX && allocation->eventCursor == UINT32_MAX)
                    allocation->eventCursor = AcquireEventCursor();
                INTERNAL::SetGpuParticleEventRegions(parameters, producerRegion, consumerRegion,
                                                     allocation->eventCursor);
                if (!storage.WriteEmitterParameters(context.device, frameResourceIndex, address, parameters) ||
                    !SimulateEmitter(submission, *allocation, reset || allocation->resetPending, emitterUploadIndex,
                                     frameResourceIndex)) {
                    ++stats.simulationFailures;
                    inputAccepted = false;
                    simulationAccepted = false;
                    continue;
                }
                allocation->simulatedThisFrame = true;
                allocation->highestSimulationOrdinal = submission.simulationOrdinal;
                allocation->resetPending = false;
                // 事件で生成する層：全ての層を進めて事件が揃ってから生成する（下で派発）。
                if (consumerRegion != UINT32_MAX && allocation->eventCursor != UINT32_MAX &&
                    allocation->eventSpawnFrame != frameSerial) {
                    allocation->eventSpawnFrame = frameSerial;
                    EventSpawn spawn{};
                    spawn.constants.particleOffset = allocation->offset;
                    spawn.constants.particleCapacity = allocation->activeCapacity;
                    spawn.constants.emitterIndex = address.elementIndex;
                    spawn.constants.randomSeed =
                        submission.randomSeed ^ static_cast<uint32_t>(frameSerial * 2654435761ull);
                    spawn.threads = INTERNAL::HIKARI_PARTICLE_EVENTS_PER_REGION *
                                    (std::max)(submission.simulation.particlesPerEvent, 1u);
                    spawn.emitterAddress = storage.GetEmitterUploadGpuAddress(frameResourceIndex, address.pageIndex);
                    spawn.profileTag = profiling ? profileTag : EFFECT_PROFILE::kNoTag;
                    eventSpawns.push_back(spawn);
                }
                simulatedAny = true;
            } else if (!hasSimulationWork) {
                ++stats.simulationSkippedEmitters;
            }
            if (!submission.drawAfterSimulation)
                continue;

            DrawItem item{};
            // 網格出力：模型の簇が読み込み済みでなければこのフレームは描かない（模拟は進める）。
            if (submission.render.shape == ParticleRenderShape::Model &&
                !ResolveModel(submission.render.meshAssetGuid, source->assetRegistry, item.model))
                continue;
            item.key = submission.key;
            item.render = submission.render;
            item.worldPosition = submission.worldPosition;
            item.particleOffset = allocation->offset;
            item.particleCapacity = allocation->activeCapacity;
            item.aliveIndexBase = allocation->offset;
            item.resolvedMaterial =
                materialResolver.Resolve(submission.render, source->assetRegistry, source->externalValues);
            const auto existing = drawItemIndices.find(submission.key);
            if (existing == drawItemIndices.end()) {
                drawItemIndices.emplace(submission.key, drawItems.size());
                drawItems.push_back(std::move(item));
            } else {
                drawItems[existing->second] = std::move(item);
            }
        }
        simulationSpans.Close();
        if (!eventSpawns.empty()) {
            InsertGlobalUavBarrier();
            for (const EventSpawn& spawn : eventSpawns) {
                simulationSpans.Switch(spawn.profileTag);
                DispatchSimulation(INTERNAL::kParticleEventSpawnPipeline, spawn.constants, spawn.threads,
                                   spawn.emitterAddress);
            }
            simulationSpans.Close();
            InsertGlobalUavBarrier();
        }
        stats.simulationAccepted = simulationAccepted;
        if (simulationAccepted) {
            stats.simulationAcceptedToken = input.GetDeliveryToken();
        }
        if (source->assetRegistry != nullptr) {
            materialVersion = HASH::Combine(materialVersion, source->assetRegistry->GetInstanceId());
            materialVersion = HASH::Combine(materialVersion, source->assetRegistry->GetRevision());
        }
        for (uint32_t index = 0u; index < static_cast<uint32_t>(drawItems.size()); ++index) {
            DrawItem& item = drawItems[index];
            materialVersion = HASH::Combine(materialVersion, std::hash<std::string>{}(item.render.effectMaterialKey));
            for (const auto& value : item.render.animatedParameters) {
                const uint32_t bits = std::bit_cast<uint32_t>(value.value);
                materialVersion = HASH::Combine(materialVersion, value.slot);
                materialVersion = HASH::Combine(materialVersion, bits);
            }
            item.drawIndex = index;
            layoutVersion = HASH::Combine(layoutVersion, static_cast<uint32_t>(item.render.shape));
            layoutVersion = HASH::Combine(layoutVersion, item.render.ribbonSegmentCount);
            layoutVersion = HASH::Combine(layoutVersion, item.render.ringSegmentCount);
            layoutVersion = HASH::Combine(layoutVersion, !item.render.spatialEffects.empty());
            layoutVersion = HASH::Combine(layoutVersion, HashEmitterKey(item.key));
            layoutVersion = HASH::Combine(layoutVersion, item.particleOffset);
            layoutVersion = HASH::Combine(layoutVersion, item.particleCapacity);
            materialVersion = HASH::Combine(materialVersion, static_cast<uint64_t>(item.render.materialMode));
            const std::string_view renderResourceGuid = !IsCustomParticleMaterial(item.render.materialMode)
                                                            ? std::string_view(item.render.colorTextureAssetGuid)
                                                            : std::string_view(item.render.materialAssetGuid);
            materialVersion = HASH::Combine(materialVersion, std::hash<std::string_view>{}(renderResourceGuid));
            materialVersion =
                HASH::Combine(materialVersion, reinterpret_cast<uintptr_t>(item.resolvedMaterial.material));
            materialVersion = HASH::Combine(materialVersion, item.resolvedMaterial.material != nullptr
                                                                 ? item.resolvedMaterial.material->GetRevision()
                                                                 : (item.resolvedMaterial.rejected ? 2u : 1u));
        }
        materialVersion = HASH::Combine(materialVersion, materialSyncRetryVersion);
        if (!SyncMaterials(*source, registry, layoutVersion, materialVersion)) {
            ++stats.materialFailures;
            inputAccepted = false;
            NUMERIC::AdvanceNonZero(materialSyncRetryVersion);
            std::erase_if(drawItems, [](const DrawItem& item) { return !item.materialReady; });
            layoutVersion = 1469598103934665603ull;
            for (uint32_t index = 0u; index < static_cast<uint32_t>(drawItems.size()); ++index) {
                DrawItem& item = drawItems[index];
                item.drawIndex = index;
                layoutVersion = HASH::Combine(layoutVersion, static_cast<uint32_t>(item.render.shape));
                layoutVersion = HASH::Combine(layoutVersion, item.render.ribbonSegmentCount);
                layoutVersion = HASH::Combine(layoutVersion, item.render.ringSegmentCount);
                layoutVersion = HASH::Combine(layoutVersion, !item.render.spatialEffects.empty());
                layoutVersion = HASH::Combine(layoutVersion, HashEmitterKey(item.key));
                layoutVersion = HASH::Combine(layoutVersion, item.particleOffset);
                layoutVersion = HASH::Combine(layoutVersion, item.particleCapacity);
            }
        }
        const bool compactDrawItems =
            !drawItems.empty() && (simulatedAny || !drawBuffersValid || lastCompactionLayoutVersion != layoutVersion);
        if (compactDrawItems) {
            CompactDrawItems();
            lastCompactionLayoutVersion = layoutVersion;
            drawBuffersValid = true;
        } else if (!drawItems.empty()) {
            ++stats.compactionReuseFrames;
        } else {
            drawBuffersValid = false;
        }
        // One upload slice per prepared view. Scene/PreserveColor reuse immutable shape data.
        preparedShapeAddress = 0u;
        const uint32_t shapeCount = static_cast<uint32_t>(drawItems.size());
        auto* shapes = storage.MappedShapeStates(uploadFrameSlot);
        if (shapeCount > kMaximumParticleEmitterSubmissionsPerFrame - shapeUploadCursor || (shapeCount && !shapes)) {
            ++stats.materialFailures;
            inputAccepted = false;
        } else if (shapeCount) {
            preparedShapeAddress = storage.GetShapeStateGpuAddress(uploadFrameSlot) +
                                   uint64_t{shapeUploadCursor} * sizeof(GpuParticleShapeState);
            for (const auto& item : drawItems)
                shapes[shapeUploadCursor + item.drawIndex] = BuildShapeState(item.render, item.model);
            GFX::UPLOAD_TRAFFIC::Record(GFX::UPLOAD_TRAFFIC::Owner::Particles,
                                        uint64_t{shapeCount} * sizeof(GpuParticleShapeState));
            shapeUploadCursor += shapeCount;
        }
        if (profiling && drawBuffersValid && !drawItems.empty())
            RecordAliveSnapshot(frameResourceIndex, frameSerial);
        RefreshAllocationStats();
        stats.inputAccepted = inputAccepted;
        return inputAccepted;
    }

    bool BeginDistortionMask(const ParticleGpuDrivenDrawBindings& bindings) {
        if (bindings.width == 0u || bindings.height == 0u || context.cmdList == nullptr)
            return false;
        distortionMask.UpdateContext(context);
        if (!distortionMask.IsInitialized() || distortionMask.GetWidth() != static_cast<int>(bindings.width) ||
            distortionMask.GetHeight() != static_cast<int>(bindings.height)) {
            distortionMask.Finalize();
            if (!distortionMask.Init(GFX::VIDEO_MEMORY::Owner::Vfx, static_cast<int>(bindings.width),
                                     static_cast<int>(bindings.height), DXGI_FORMAT_R16G16B16A16_FLOAT, false))
                return false;
            distortionMask.SetDebugName("Particles.DistortionMask");
        }
        distortionMask.BeginCapture();
        // 深度は場面の読み取り専用 DSV を借りる（遮られた歪みは描かない）
        if (bindings.compositionDepth.ptr != 0u) {
            const D3D12_CPU_DESCRIPTOR_HANDLE rtv = distortionMask.GetRtvHandle();
            context.cmdList->OMSetRenderTargets(1u, &rtv, FALSE, &bindings.compositionDepth);
        }
        return true;
    }

    void EndDistortionMask(const ParticleGpuDrivenDrawBindings& bindings) {
        distortionMask.EndCapture();
        (void)bindings.compositionTarget.Rebind();
    }

    bool ExecuteForwardTransparent(const GFX::Context& newContext, const ParticleGpuDrivenDrawBindings& bindings) {
        context = newContext;
        if (!initialized || drawItems.empty())
            return true;
        if (context.cmdList == nullptr || bindings.camera == 0u || bindings.materialData == 0u ||
            bindings.materialParameters == 0u || bindings.materialResources == 0u) {
            return false;
        }
        if (bindings.captureCollisionDepth && bindings.cameraPositionValid)
            CaptureCollisionDepth(bindings);
        if (!preparedShapeAddress)
            return false;
        GFX::PIX::ScopedGpuEvent drawEvent(context.cmdList, GFX::PIX::kColorRender, "Particles.DrawIndirect");
        GFX::GPU_PROFILE::ScopedGpuTimer drawTimer(context.cmdList, GFX::GPU_PROFILE::Pass::ParticleDraw);
        const D3D12_GPU_DESCRIPTOR_HANDLE texturePool = GetMaterialTexturePoolSrvGpuHandle(context);
        if (texturePool.ptr == 0u)
            return false;
        // 歪み経路：色の的ではなく歪み遮罩へ描き、終わったら合成の的へ戻す
        struct MaskScope {
            Impl* owner;
            const ParticleGpuDrivenDrawBindings& bindings;
            bool active;
            ~MaskScope() {
                if (active)
                    owner->EndDistortionMask(bindings);
            }
        } maskScope{this, bindings, false};
        if (bindings.distortionMask) {
            if (!BeginDistortionMask(bindings))
                return false;
            maskScope.active = true;
        }
        // 歪み層は歪み経路だけ、それ以外の層は色の経路だけ（後処理の経路が指定されていればそれにも合わせる）
        const auto routed = [&](const DrawItem& item) {
            const bool distortion = item.render.blendMode == ParticleBlendMode::Distortion;
            if (distortion != bindings.distortionMask)
                return false;
            return bindings.distortionMask || !bindings.postProcessMode ||
                   item.render.postProcessMode == *bindings.postProcessMode;
        };
        const bool sceneDepthAvailable = bindings.sceneDepth.ptr != 0u;
        const auto bindParticleState = [&] {
            ID3D12DescriptorHeap* heaps[]{context.srvHeap};
            context.cmdList->SetDescriptorHeaps(1, heaps);
            context.cmdList->SetGraphicsRootSignature(pipelines.GetDrawRootSignature());
            context.cmdList->SetGraphicsRootConstantBufferView(0u, bindings.camera);
            context.cmdList->SetGraphicsRootShaderResourceView(1u, storage.GetParticleGpuAddress());
            context.cmdList->SetGraphicsRootShaderResourceView(2u, storage.GetAliveIndexGpuAddress());
            context.cmdList->SetGraphicsRootShaderResourceView(3u, bindings.materialData);
            context.cmdList->SetGraphicsRootShaderResourceView(4u, bindings.materialParameters);
            context.cmdList->SetGraphicsRootShaderResourceView(5u, bindings.materialResources);
            context.cmdList->SetGraphicsRootDescriptorTable(6u, texturePool);

            context.cmdList->SetGraphicsRootDescriptorTable(9u,
                                                            sceneDepthAvailable ? bindings.sceneDepth : texturePool);
            context.cmdList->SetGraphicsRootConstantBufferView(10u, bindings.light);
            context.cmdList->SetGraphicsRootConstantBufferView(11u, bindings.shadow);
            context.cmdList->SetGraphicsRootConstantBufferView(12u, bindings.skyEnvironment);
            context.cmdList->SetGraphicsRootShaderResourceView(13u, bindings.localLights);
            context.cmdList->SetGraphicsRootShaderResourceView(14u, bindings.localLightHeaders);
            context.cmdList->SetGraphicsRootShaderResourceView(15u, bindings.localLightIndices);
            context.cmdList->SetGraphicsRootShaderResourceView(16u, storage.GetDrawCounterGpuAddress());
            context.cmdList->SetGraphicsRootDescriptorTable(17u,
                                                            bindings.shadowMap.ptr ? bindings.shadowMap : texturePool);
            context.cmdList->SetGraphicsRootDescriptorTable(18u, bindings.irradiance.ptr ? bindings.irradiance
                                                                                         : texturePool);
            context.cmdList->SetGraphicsRootDescriptorTable(19u, bindings.prefiltered.ptr ? bindings.prefiltered
                                                                                          : texturePool);
            // 流体の無い視図は params.w = 0 で shader が体積を読まない。表は空の Texture3D で埋める（貼図の池は Texture2D で、
            // 次元の違う記述子は読まなくても未定義）。
            const bool fluid = bindings.fluidCameraVolume.ptr != 0u;
            const MATH::Vec4 fluidParams =
                fluid ? bindings.fluidCameraVolumeParams : MATH::Vec4{0.0f, 0.0f, 0.0f, 0.0f};
            context.cmdList->SetGraphicsRootDescriptorTable(21u,
                                                            fluid ? bindings.fluidCameraVolume : fluidFlowFallback.gpu);
            context.cmdList->SetGraphicsRoot32BitConstants(22u, 4u, &fluidParams, 0u);
        };
        drawOrder.clear();
        drawOrder.reserve(drawItems.size());
        for (uint32_t itemIndex = 0u; itemIndex < static_cast<uint32_t>(drawItems.size()); ++itemIndex) {
            if (!routed(drawItems[itemIndex]))
                continue;
            float distanceSquared = 0.0f;
            if (bindings.cameraPositionValid) {
                const MATH::Vec3 delta = drawItems[itemIndex].worldPosition - bindings.cameraPosition;
                distanceSquared = delta.x * delta.x + delta.y * delta.y + delta.z * delta.z;
                if (!std::isfinite(distanceSquared)) {
                    distanceSquared = 0.0f;
                }
            }
            drawOrder.push_back({itemIndex, distanceSquared});
        }
        if (bindings.cameraPositionValid) {
            std::sort(drawOrder.begin(), drawOrder.end(), [&](const DrawOrderEntry& lhs, const DrawOrderEntry& rhs) {
                const DrawItem& lhsItem = drawItems[lhs.itemIndex];
                const DrawItem& rhsItem = drawItems[rhs.itemIndex];
                const uint32_t lhsQueue = lhsItem.render.depthMode == ParticleDepthMode::ForegroundAccent ? 1u : 0u;
                const uint32_t rhsQueue = rhsItem.render.depthMode == ParticleDepthMode::ForegroundAccent ? 1u : 0u;
                if (lhsQueue != rhsQueue) {
                    return lhsQueue < rhsQueue;
                }
                if (lhsQueue == 0u && lhs.cameraDistanceSquared != rhs.cameraDistanceSquared) {
                    return lhs.cameraDistanceSquared > rhs.cameraDistanceSquared;
                }
                return lhs.itemIndex < rhs.itemIndex;
            });
        }
        const auto drawItem = [&](uint32_t itemIndex) {
            bindParticleState();
            context.cmdList->SetGraphicsRootShaderResourceView(20u, preparedShapeAddress);
            const DrawItem& item = drawItems[itemIndex];
            if (!routed(item)) {
                // 歪み層とその他の層は別経路なので飛ばす。後処理の経路をまたぐ生の合成は不正として拒む
                return item.render.blendMode == ParticleBlendMode::Distortion || bindings.distortionMask;
            }
            const uint32_t blendIndex = item.render.blendMode == ParticleBlendMode::Distortion ? 2u
                                        : item.render.blendMode == ParticleBlendMode::Additive ? 1u
                                                                                               : 0u;
            const uint32_t depthIndex = item.render.depthMode == ParticleDepthMode::ForegroundAccent ? 0u : 1u;
            const uint32_t shapeIndex =
                item.render.shape == ParticleRenderShape::Model ? INTERNAL::kParticleDrawModelShape
                : item.render.shape == ParticleRenderShape::Sprite && item.render.spatialEffects.empty()
                    ? INTERNAL::kParticleDrawSpriteShape
                    : INTERNAL::kParticleDrawProceduralShape;
            ID3D12PipelineState* pipeline = pipelines.GetDrawPipeline(shapeIndex, blendIndex, depthIndex);
            if (pipeline == nullptr) {
                ++stats.materialFailures;
                return false;
            }
            context.cmdList->SetPipelineState(pipeline);
            GpuParticleDrawConstants constants{};
            constants.aliveIndexBase = item.aliveIndexBase;
            constants.reserved = item.drawIndex;
            constants.billboardMode = static_cast<uint32_t>(item.render.billboardMode);
            constants.renderShapeMode = static_cast<uint32_t>(item.render.shape);
            constants.segmentCount = ParticleGeometrySegments(item.render);
            const uint32_t flipbookGrid =
                INTERNAL::PackGpuParticleFlipbookGrid(item.render.flipbookColumns, item.render.flipbookRows);
            const uint32_t flipbookFlags =
                (item.render.flipbookLoop ? 1u : 0u) | (item.render.flipbookRandomStart ? 2u : 0u);
            const uint32_t flipbookPlayback =
                INTERNAL::PackGpuParticleFlipbookPlayback(item.render.flipbookFrameCount, flipbookFlags);
            constants.renderShapeParamsB =
                MakeGpuParticleFloat4(item.render.ringEndAngleRadians, item.render.flipbookFramesPerSecond,
                                      std::bit_cast<float>(flipbookGrid), std::bit_cast<float>(flipbookPlayback));
            constants.depthMode = static_cast<uint32_t>(item.render.depthMode);
            constants.sceneDepthAvailable = sceneDepthAvailable ? 1u : 0u;
            constants.materialFlags =
                (IsLitParticleMaterial(item.render.materialMode) && bindings.IsValid() ? 1u : 0u) |
                (item.render.effectMaterialIncludesParticleColor ? 2u : 0u) |
                (item.render.blendMode == ParticleBlendMode::Distortion ? 4u : 0u) |
                (item.render.blendMode == ParticleBlendMode::Additive ? 8u : 0u);
            // z/w は形状の幅テーパー。ルートシグネチャを増やさずに運ぶ。
            constants.depthParams = MakeGpuParticleFloat4(item.render.softIntersectionDistance, item.render.depthBias,
                                                          item.render.taperStart, item.render.taperEnd);
            // プレビュー等で照明資源が無い場合、無効な CBV/SRV を参照しない。
            if (IsLitParticleMaterial(item.render.materialMode) && !bindings.IsValid())
                ++stats.lightingFallbackEmitters;
            context.cmdList->SetGraphicsRoot32BitConstants(7u, sizeof(constants) / sizeof(uint32_t), &constants, 0u);
            context.cmdList->SetGraphicsRoot32BitConstant(8u, item.materialIndex, 0u);
            context.cmdList->ExecuteIndirect(pipelines.GetDrawCommandSignature(), 1u, storage.GetDrawArgumentResource(),
                                             static_cast<UINT64>(item.drawIndex) *
                                                 INTERNAL::kGpuParticleDrawArgumentStride,
                                             nullptr, 0u);
            ++stats.drawnEmitters;
            ++stats.indirectDispatchCommands;
            if (shapeIndex == 0u) {
                ++stats.spriteDispatchCommands;
            } else {
                ++stats.stripDispatchCommands;
            }
            return true;
        };
        // 合成所属と描画レイヤーは一度だけ索引化し、各合成から全 drawItems を走査しない。
        renderedCompositions.assign(compositions.size(), false);
        const auto instanceKey = [](ParticleEmitterInstanceKey key) {
            key.emitterIndex = UINT32_MAX;
            return key;
        };
        bool changed = compositionLookupKeys.size() != compositions.size();
        for (size_t i = 0; !changed && i < compositions.size(); ++i)
            changed = compositionLookupKeys[i] != instanceKey(compositions[i].instance);
        if (changed) {
            compositionIndices.clear();
            compositionLookupKeys.clear();
            for (size_t i = 0; i < compositions.size(); ++i) {
                const auto key = instanceKey(compositions[i].instance);
                compositionLookupKeys.push_back(key);
                compositionIndices.try_emplace(key, i);
            }
        }
        changed = itemLookupKeys.size() != drawItems.size();
        for (size_t i = 0; !changed && i < drawItems.size(); ++i)
            changed = itemLookupKeys[i] != drawItems[i].key;
        if (!compositions.empty() && changed) {
            itemIndices.clear();
            itemLookupKeys.clear();
            for (uint32_t i = 0; i < drawItems.size(); ++i) {
                itemLookupKeys.push_back(drawItems[i].key);
                itemIndices.try_emplace(drawItems[i].key, i);
            }
        }
        // 特効ごとの耗時：非合成の層と合成の実例ごとに GPU 区間と CPU の記録時間を測る（合成の中の層では測らない）。
        const uint64_t profileFrame = TIME::GetFrameContext().frameIndex;
        for (const auto& order : drawOrder) {
            const auto found = bindings.distortionMask
                                   ? compositionIndices.end()
                                   : compositionIndices.find(instanceKey(drawItems[order.itemIndex].key));
            if (found == compositionIndices.end()) {
                const DrawProfileScope profileScope(context.cmdList, profileFrame, drawItems[order.itemIndex].key);
                if (!drawItem(order.itemIndex))
                    return false;
                continue;
            }
            const size_t compositionIndex = found->second;
            if (renderedCompositions[compositionIndex])
                continue;
            renderedCompositions[compositionIndex] = true;
            const auto& composition = compositions[compositionIndex];
            const DrawProfileScope profileScope(context.cmdList, profileFrame, composition.instance);
            if (!compositionRenderer.Render(context, bindings, composition, [&](uint32_t layer) {
                    auto key = composition.instance;
                    key.emitterIndex = layer;
                    const auto item = itemIndices.find(key);
                    return item == itemIndices.end() || drawItem(item->second);
                })) {
                ++stats.materialFailures;
                return false;
            }
        }
        return true;
    }

    void Shutdown() {
        if (fluidFlowFallback.IsValid())
            (void)ReleaseRenderResourceDescriptor(fluidFlowFallback);
        fluidFlowFallback = {};
        storage.Shutdown(context);
        pipelines.Shutdown();
        compositionRenderer.Release();
        compositionIndices.clear();
        itemIndices.clear();
        compositionLookupKeys.clear();
        itemLookupKeys.clear();
        renderedCompositions.clear();
        compositions.clear();
        materialResolver.Clear();
        allocations.clear();
        freeRanges.clear();
        drawItems.clear();
        drawOrder.clear();
        residentStandardTextures.clear();
        modelEntries.clear();
        reportedModelProblems.clear();
        pendingModelLoads.clear();
        prewarmedRegistryId = 0u;
        prewarmedRegistryRevision = 0u;
        prewarmedEngineMaterials = nullptr;
        stats = {};
        emitterPageCapacity = 0u;
        emitterUploadCapacity = 0u;
        emitterUploadCursor = 0u;
        shapeUploadCursor = 0u;
        preparedShapeAddress = 0u;
        uploadFrameSerial = (std::numeric_limits<uint64_t>::max)();
        uploadFrameSlot = (std::numeric_limits<uint32_t>::max)();
        lastCompactionLayoutVersion = 0u;
        materialSyncRetryVersion = 0u;
        drawBuffersValid = false;
        initialized = false;
        initializationAttempted = false;
        context = {};
    }
};

ParticleGpuDrivenPass::ParticleGpuDrivenPass() : impl_(std::make_unique<Impl>()) {}

ParticleGpuDrivenPass::~ParticleGpuDrivenPass() { Shutdown(); }

bool ParticleGpuDrivenPass::Initialize(const GFX::Context& context, uint32_t particleCapacity,
                                       uint32_t emitterPageCapacity) {
    Shutdown();
    if (context.device == nullptr || context.srvHeap == nullptr || particleCapacity == 0u ||
        emitterPageCapacity == 0u) {
        return false;
    }
    impl_->context = context;
    impl_->stats.particleCapacity = AlignParticleCount(particleCapacity);
    impl_->emitterPageCapacity = emitterPageCapacity;
    impl_->emitterUploadCapacity = emitterPageCapacity * INTERNAL::kGpuParticleEmitterUploadPageCount;
    if (!impl_->storage.Initialize(context, impl_->stats.particleCapacity, emitterPageCapacity,
                                   kMaximumParticleEmitterSubmissionsPerFrame) ||
        !impl_->pipelines.Initialize(context.device)) {
        HIKARI_LOG_ERROR("[ParticleGpuDrivenPass][Initialize] failed.");
        impl_->Shutdown();
        return false;
    }
    impl_->fluidFlowFallback = AllocateRenderResourceDescriptor();
    if (!impl_->fluidFlowFallback.IsValid()) {
        HIKARI_LOG_ERROR("[ParticleGpuDrivenPass][Initialize] fluid flow fallback descriptor failed.");
        impl_->Shutdown();
        return false;
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC nullVolume{};
    nullVolume.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    nullVolume.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
    nullVolume.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    nullVolume.Texture3D.MipLevels = 1u;
    context.device->CreateShaderResourceView(nullptr, &nullVolume, impl_->fluidFlowFallback.cpu);
    impl_->freeRanges.push_back({0u, impl_->stats.particleCapacity});
    impl_->initialized = true;
    impl_->stats.ready = true;
    return true;
}

void ParticleGpuDrivenPass::Shutdown() {
    if (impl_ != nullptr)
        impl_->Shutdown();
}

bool ParticleGpuDrivenPass::PrepareFrame(const GFX::Context& context, const ParticleRenderFrameSource* source,
                                         MATERIAL::GpuMaterialRegistry& materialRegistry,
                                         const FLUID::FluidFlowView* fluidFlow) {
    if (impl_ && context.device && context.srvHeap && source && source->input && source->assetRegistry) {
        const AssetRegistry& assets = *source->assetRegistry;
        const bool registryChanged = impl_->prewarmedRegistryId != assets.GetInstanceId() ||
                                     impl_->prewarmedRegistryRevision != assets.GetRevision();
        // 内蔵 VFX を渡さない view（ツールの直接再生など）が混ざっても、用意し直しを繰り返さない。
        const bool engineMaterialsChanged = source->enginePrewarmMaterials != nullptr &&
                                            source->enginePrewarmMaterials != impl_->prewarmedEngineMaterials;
        if (registryChanged || engineMaterialsChanged) {
            // 空の初回フレームでも、登録済み VFX と内蔵 VFX の描画資源を準備する。事件の再生・時刻・乱数は進めない。
            // 実際に参照する貼図だけを同じ常駐経路へ渡し、内蔵カタログ全体の遅延読込を避ける。
            ParticleRenderInput dependencies{};
            std::vector<std::string> models{};
            const auto addDependency = [&dependencies, &models](const VfxPrewarmMaterial& material) {
                if (!material.modelAssetGuid.empty())
                    models.push_back(material.modelAssetGuid);
                ParticleEmitterRenderParameters& render = dependencies.emitters.emplace_back().render;
                render.materialMode = material.materialMode;
                render.colorTextureAssetGuid = material.colorTextureAssetGuid;
                render.materialAssetGuid = material.materialAssetGuid;
                render.effectMaterial = material.effectMaterial;
                render.effectMaterialKey = material.effectMaterialKey;
            };
            if (registryChanged) {
                for (const AssetDescriptor* base : assets.CollectByType(AssetType::VfxEffect)) {
                    const auto* descriptor = dynamic_cast<const VfxAssetDescriptor*>(base);
                    if (descriptor == nullptr) {
                        continue;
                    }
                    // 用意する材質の一覧は VFX を読み込んだ側が descriptor に入れてある。
                    for (const VfxPrewarmMaterial& material : descriptor->prewarm) {
                        addDependency(material);
                    }
                }
            }
            // 材質の解決結果は資産登録の版ごとに作り直すので、登録が変わった時も内蔵 VFX を入れ直す。
            if (source->enginePrewarmMaterials != nullptr) {
                for (const VfxPrewarmMaterial& material : *source->enginePrewarmMaterials) {
                    addDependency(material);
                }
            }
            if (!dependencies.emitters.empty()) {
                if (!impl_->initialized && !impl_->initializationAttempted) {
                    (void)Initialize(context);
                    impl_->initializationAttempted = true;
                }
                if (impl_->initialized) {
                    // 不足資産があっても他の描画は止めず、実際の再生時に既存の検証経路で再試行する。
                    (void)impl_->EnsureStandardTextureResidency(*source, dependencies);
                    // 標準材質の中立貼図やカスタム材質の投影も初回再生から移す。粒子の生成要求は発行しない。
                    for (const auto& dependency : dependencies.emitters) {
                        (void)impl_->materialResolver.Resolve(dependency.render, &assets, source->externalValues);
                    }
                    // 網格出力の模型の簇幾何も先に読み込む（描画の途中ではファイルを読まない）。
                    for (const std::string& model : models) {
                        impl_->PrewarmModel(model, &assets);
                    }
                }
            }
            impl_->prewarmedRegistryId = assets.GetInstanceId();
            impl_->prewarmedRegistryRevision = assets.GetRevision();
            if (source->enginePrewarmMaterials != nullptr) {
                impl_->prewarmedEngineMaterials = source->enginePrewarmMaterials;
            }
        }
    }
    // 登録アセットを持たないツールの直接再生は、従来の初期化経路を維持する。
    if (impl_ && !impl_->initialized && !impl_->initializationAttempted && context.device && context.srvHeap &&
        source && source->input && !source->input->emitters.empty()) {
        (void)Initialize(context);
        impl_->initializationAttempted = true;
    }
    if (impl_ == nullptr)
        return false;
    // 前のフレームの描画で未準備だった網格出力の模型（予熱の一覧に無い、編集中の特効など）をここで読み込む。
    if (!impl_->pendingModelLoads.empty() && source != nullptr) {
        for (const std::string& model : impl_->pendingModelLoads)
            impl_->PrewarmModel(model, source->assetRegistry);
        impl_->pendingModelLoads.clear();
    }
    impl_->lastPrepareFailure = "";
    impl_->fluidFlow = fluidFlow != nullptr ? *fluidFlow : FLUID::FluidFlowView{};
    return impl_->PrepareFrame(context, source, materialRegistry);
}

const char* ParticleGpuDrivenPass::GetLastPrepareFailure() const noexcept {
    return impl_ != nullptr ? impl_->lastPrepareFailure : "no pass";
}

bool ParticleGpuDrivenPass::ExecuteForwardTransparent(const GFX::Context& context,
                                                      const ParticleGpuDrivenDrawBindings& bindings) {
    return impl_ != nullptr && impl_->ExecuteForwardTransparent(context, bindings);
}

void ParticleGpuDrivenPass::ReleaseNamespace(uint64_t playbackNamespace) {
    if (impl_ != nullptr)
        impl_->ReleaseNamespace(playbackNamespace);
}

bool ParticleGpuDrivenPass::HasDrawWork(std::optional<VFX::VfxPostProcessMode> mode, bool distortion) const noexcept {
    return impl_ && std::any_of(impl_->drawItems.begin(), impl_->drawItems.end(), [&](const auto& item) {
               const bool distortionItem = item.render.blendMode == ParticleBlendMode::Distortion;
               if (distortion)
                   return distortionItem;
               return !distortionItem && (!mode || item.render.postProcessMode == *mode);
           });
}

bool ParticleGpuDrivenPass::GetDistortionMask(RenderTextureView& outView,
                                              D3D12_CPU_DESCRIPTOR_HANDLE& outSrvCpu) const noexcept {
    if (impl_ == nullptr || !impl_->distortionMask.IsInitialized() || impl_->distortionMask.GetResource() == nullptr)
        return false;
    const RenderTarget2D& mask = impl_->distortionMask;
    outView = {};
    outView.resource = mask.GetResource();
    outView.srv = mask.GetSrvGpu();
    outView.format = mask.GetFormat();
    outView.width = static_cast<uint32_t>(mask.GetWidth());
    outView.height = static_cast<uint32_t>(mask.GetHeight());
    outView.mipCount = 1u;
    outView.state = mask.GetColorState();
    outView.valid = true;
    outSrvCpu = mask.GetSrvCpu();
    return true;
}

const ParticleGpuDrivenPassStats& ParticleGpuDrivenPass::GetStats() const noexcept {
    static const ParticleGpuDrivenPassStats empty{};
    return impl_ != nullptr ? impl_->stats : empty;
}

} // namespace HIKARI::RENDER3D::PARTICLES

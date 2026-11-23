#include "Render3D/Shadow/Internal/HIKARI_ShadowRendererInternal.h"
#include "Gfx/HIKARI_GfxContext.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <unordered_map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "Core/Hashing/HIKARI_FnvHash.h"
#include "Diagnostics/HIKARI_CpuFrameProfiler.h"
#include "Render3D/Core/MeshRenderer/Data/HIKARI_MeshDrawDataBuilder.h"
#include "Render3D/GpuDriven/HIKARI_GpuSceneJointPaletteUpload.h"

namespace HIKARI::SHADOW::INTERNAL {

bool PrepareShadowDeformation(ShadowRendererState& state, const GFX::Context& graphics) {
    ShadowFrameResources& frame = GetActiveShadowFrameResources(state);
    frame.meshJointPaletteAddress = 0u;
    const auto* source = state.gpuDrivenSceneSource;
    if (source == nullptr)
        return false;
    frame.meshJointPaletteAddress =
        RENDER3D::GPUDRIVEN::UploadGpuSceneJointPaletteSnapshot(graphics, source->meshShaderJointPalettes).address;
    return frame.meshJointPaletteAddress != 0u;
}

const RENDER3D::GPUDRIVEN::GpuDrivenPassSource* GetSourceShadowPass(ShadowRendererState& state) {
    if (state.gpuDrivenSceneSource == nullptr) {
        return nullptr;
    }
    const RENDER3D::GPUDRIVEN::GpuDrivenPassSource& pass =
        state.gpuDrivenSceneSource->GetPass(RENDER3D::GPUDRIVEN::GpuDrivenPassKind::Shadow);
    return pass.HasGpuSceneInstances() ? &pass : nullptr;
}

namespace {
bool PublishShadowSceneSources(ShadowRendererState& state, const RENDER3D::GPUDRIVEN::GpuDrivenPassSource& sourcePass) {
    RENDER3D::GPUDRIVEN::GpuDrivenPassSource& shadowPass =
        state.shadowSceneSource.GetPass(RENDER3D::GPUDRIVEN::GpuDrivenPassKind::Shadow);
    shadowPass = sourcePass;
    shadowPass.gpuSceneBaseIndex = 0;

    state.shadowSceneSource.layoutVersion =
        state.gpuDrivenSceneSource != nullptr ? state.gpuDrivenSceneSource->layoutVersion : 0u;
    state.shadowSceneSource.sourceVersion =
        state.gpuDrivenSceneSource != nullptr ? state.gpuDrivenSceneSource->sourceVersion : 0u;
    state.shadowSceneSource.dirtyBaseSourceVersion =
        state.gpuDrivenSceneSource != nullptr ? state.gpuDrivenSceneSource->dirtyBaseSourceVersion : 0u;
    state.shadowSceneSource.sourceInstanceCount = shadowPass.gpuSceneInstanceCount;
    for (auto* partition :
         {&state.shadowSceneSource, &state.staticShadowSceneSource, &state.dynamicShadowSceneSource}) {
        partition->meshShaderJointPalettes = state.gpuDrivenSceneSource->meshShaderJointPalettes;
        partition->waterSurfaceGpuData = state.gpuDrivenSceneSource->waterSurfaceGpuData;
    }

    state.frameHasStaticShadowWork = state.staticShadowSceneSource.sourceInstanceCount != 0u;
    state.frameHasDynamicShadowWork = state.dynamicShadowSceneSource.sourceInstanceCount != 0u;
    state.debugStats.shadowStaticSourceInstanceCount = state.staticShadowSceneSource.sourceInstanceCount;
    state.debugStats.shadowDynamicSourceInstanceCount = state.dynamicShadowSceneSource.sourceInstanceCount;

    state.shadowSourceCache.Capture(*state.gpuDrivenSceneSource);
    return state.shadowSceneSource.sourceInstanceCount != 0;
}

bool TryPatchShadowSceneSources(ShadowRendererState& state,
                                const RENDER3D::GPUDRIVEN::GpuDrivenPassSource& sourcePass) {
    if (!state.shadowSourceCache.CanPatch(state.gpuDrivenSceneSource) || sourcePass.instances == nullptr ||
        sourcePass.gpuSceneBaseIndex != 0u || sourcePass.instances->size() != state.shadowPrimaryLocations.size() ||
        (sourcePass.materialSources != nullptr && sourcePass.materialSources->size() != sourcePass.instances->size()))
        return false;

    const auto materialAt = [&](size_t index) {
        return sourcePass.materialSources != nullptr ? &(*sourcePass.materialSources)[index] : nullptr;
    };
    // 書き換え前に全 dirty range と partition の不変条件を確認する。
    for (const auto& range : sourcePass.dirtyRanges) {
        const size_t end = static_cast<size_t>(range.firstInstance) + range.instanceCount;
        if (end > state.shadowPrimaryLocations.size())
            return false;
        for (size_t i = range.firstInstance; i < end; ++i) {
            const auto& instance = (*sourcePass.instances)[i];
            const auto& location = state.shadowPrimaryLocations[i];
            const bool caster = IsPrimaryShadowCaster(instance);
            if (caster != (location.localIndex != RENDER3D::RUNTIME::kInvalidRenderSurfaceIndex) ||
                (caster && location.staticCaster != IsStaticPrimaryShadowCaster(instance, materialAt(i))))
                return false;
        }
    }

    bool staticChanged = false;
    bool dynamicChanged = false;
    bool layoutChanged = false;
    // 書き換えた面の位置と新しい内容の要約。区画の版はこれで進める（同じ内容なら版は変わらない）。
    uint64_t staticDigest = HASH::kFnv1a64OffsetBasis;
    uint64_t dynamicDigest = HASH::kFnv1a64OffsetBasis;
    for (const auto& range : sourcePass.dirtyRanges) {
        const size_t end = static_cast<size_t>(range.firstInstance) + range.instanceCount;
        for (size_t i = range.firstInstance; i < end; ++i) {
            const auto& location = state.shadowPrimaryLocations[i];
            if (location.localIndex == RENDER3D::RUNTIME::kInvalidRenderSurfaceIndex)
                continue;
            auto& instances =
                location.staticCaster ? state.staticShadowPrimaryInstances : state.dynamicShadowPrimaryInstances;
            auto& materials = location.staticCaster ? state.staticShadowPrimaryMaterialSources
                                                    : state.dynamicShadowPrimaryMaterialSources;
            // 診断（HIKARI_SHADOW_TRACE）：並びが変わった面の、変わった項目と物体を数える。
            static const bool traceLayout = std::getenv("HIKARI_SHADOW_TRACE") != nullptr;
            const RENDER3D::RUNTIME::SurfaceGpuSceneInstance before =
                traceLayout ? instances[location.localIndex] : RENDER3D::RUNTIME::SurfaceGpuSceneInstance{};
            const ShadowPrimaryPatch patch =
                PatchShadowPrimaryInstance((*sourcePass.instances)[i], materialAt(i), location.localIndex,
                                           instances[location.localIndex], materials[location.localIndex]);
            if (traceLayout && patch.layoutChanged) {
                static std::unordered_map<std::string, uint64_t> layoutCounts;
                static uint64_t layoutEvents = 0;
                const auto& after = instances[location.localIndex];
                const uint64_t object = (static_cast<uint64_t>(after.objectIdHigh) << 32) | after.objectIdLow;
                const auto note = [&](const char* field, bool changed) {
                    if (changed)
                        ++layoutCounts[std::string(field) + "@" + std::to_string(object)];
                };
                note("record", before.sourceRecordIndex != after.sourceRecordIndex);
                note("surface", before.sourceSurfaceInstanceIndex != after.sourceSurfaceInstanceIndex);
                note("mesh", before.meshIndex != after.meshIndex || before.primitiveIndex != after.primitiveIndex);
                note("node", before.nodeIndex != after.nodeIndex);
                note("meshRes", before.meshResourceIndex != after.meshResourceIndex ||
                                    before.meshResourceGeneration != after.meshResourceGeneration);
                note("matRes", before.materialResourceIndex != after.materialResourceIndex ||
                                   before.materialResourceGeneration != after.materialResourceGeneration);
                note("cluster", before.clusterGeometryResourceIndex != after.clusterGeometryResourceIndex);
                note("backend", before.geometryBackend != after.geometryBackend);
                if (++layoutEvents % 400u == 0u) {
                    std::vector<std::pair<std::string, uint64_t>> top(layoutCounts.begin(), layoutCounts.end());
                    std::sort(top.begin(), top.end(), [](const auto& l, const auto& r) { return l.second > r.second; });
                    std::fprintf(stderr, "[ShadowSource] layout changes (400):");
                    for (size_t k = 0; k < top.size() && k < 12u; ++k)
                        std::fprintf(stderr, " %s=%llu", top[k].first.c_str(),
                                     static_cast<unsigned long long>(top[k].second));
                    std::fprintf(stderr, "\n");
                    layoutCounts.clear();
                }
            }
            if (patch.before != patch.after) {
                uint64_t& digest = location.staticCaster ? staticDigest : dynamicDigest;
                digest = AppendShadowHashValue(AppendShadowHashValue(digest, location.localIndex), patch.after);
                (location.staticCaster ? staticChanged : dynamicChanged) = true;
            }
            layoutChanged = layoutChanged || patch.layoutChanged;
            ++state.debugStats.shadowSourceUpdatedInstanceCount;
        }
    }
    // 診断（HIKARI_SHADOW_TRACE）：影の元の更新の内訳を、影の描き手ごとに 240 回ごとに出す。
    static const bool trace = std::getenv("HIKARI_SHADOW_TRACE") != nullptr;
    if (trace) {
        struct Tally {
            uint64_t calls = 0, dirty = 0, staticChanged = 0, dynamicChanged = 0;
        };
        static std::unordered_map<const void*, Tally> tallies;
        auto& tally = tallies[&state];
        ++tally.calls;
        for (const auto& range : sourcePass.dirtyRanges)
            tally.dirty += range.instanceCount;
        tally.staticChanged += staticChanged ? 1u : 0u;
        tally.dynamicChanged += dynamicChanged ? 1u : 0u;
        if (tally.calls % 240u == 0u) {
            std::fprintf(
                stderr,
                "[ShadowSource] state=%p patch dirty=%.1f/call staticChanged=%llu dynamicChanged=%llu of 240 static=%zu dynamic=%zu full=%zu reuse=%zu\n",
                static_cast<const void*>(&state), tally.dirty / 240.0,
                static_cast<unsigned long long>(tally.staticChanged),
                static_cast<unsigned long long>(tally.dynamicChanged), state.staticShadowPrimaryInstances.size(),
                state.dynamicShadowPrimaryInstances.size(), state.debugStats.shadowSourceFullSyncCount,
                state.debugStats.shadowSourceReuseCount);
            tally = {};
        }
    }
    static const auto hashTimer = CPU_PROFILE::RegisterDynamicPass("ShadowSource.Hash");
    // 並びが変わらなければ、書き換えた分の要約で版だけ進める（区画の全部の面を毎フレーム二度ハッシュしていた）。
    // 版は「中身が変わったら変わる」印として比べるだけなので、全部を数え直した値と一致しなくてよい。
    const auto updateVersion = [&](RENDER3D::GPUDRIVEN::GpuDrivenSceneSource& partition, bool changed,
                                   uint64_t digest) {
        if (!changed)
            return;
        const CPU_PROFILE::ScopedDynamicCpuTimer hashScope(hashTimer);
        const auto& pass = partition.GetPass(RENDER3D::GPUDRIVEN::GpuDrivenPassKind::Shadow);
        if (layoutChanged) {
            partition.layoutVersion = BuildShadowSourceLayoutHash(pass);
            partition.sourceVersion = BuildShadowSourceContentHash(pass);
        } else {
            partition.sourceVersion = AppendShadowHashValue(partition.sourceVersion, digest);
        }
        partition.dirtyBaseSourceVersion = 0u;
    };
    updateVersion(state.staticShadowSceneSource, staticChanged, staticDigest);
    updateVersion(state.dynamicShadowSceneSource, dynamicChanged, dynamicDigest);
    ++state.debugStats.shadowSourcePatchCount;
    return true;
}
} // namespace

bool BuildShadowGpuDrivenSceneSources(ShadowRendererState& state) {
    CPU_PROFILE::ScopedCpuTimer cpuTimer(CPU_PROFILE::Pass::ShadowSourceSync);

    const RENDER3D::GPUDRIVEN::GpuDrivenPassSource* sourcePass = GetSourceShadowPass(state);
    if (sourcePass == nullptr || !sourcePass->HasGpuSceneInstances()) {
        state.shadowSceneSource.Reset();
        state.staticShadowSceneSource.Reset();
        state.dynamicShadowSceneSource.Reset();
        state.activeShadowSceneSource.Reset();
        state.staticShadowPrimaryInstances.clear();
        state.staticShadowPrimaryMaterialSources.clear();
        state.dynamicShadowPrimaryInstances.clear();
        state.dynamicShadowPrimaryMaterialSources.clear();
        InvalidateShadowSourceCache(state);
        return false;
    }

    if (CanReuseShadowSourceCache(state)) {
        ++state.debugStats.shadowSourceReuseCount;
        return PublishShadowSceneSources(state, *sourcePass);
    }
    if (TryPatchShadowSceneSources(state, *sourcePass))
        return PublishShadowSceneSources(state, *sourcePass);

    ++state.debugStats.shadowSourceFullSyncCount;
    static const auto fullTimer = CPU_PROFILE::RegisterDynamicPass("ShadowSource.Full");
    const CPU_PROFILE::ScopedDynamicCpuTimer fullScope(fullTimer);
    state.shadowPrimaryLocations.assign(sourcePass->instances != nullptr ? sourcePass->instances->size() : 0u, {});
    state.shadowSceneSource.Reset();
    state.staticShadowSceneSource.Reset();
    state.dynamicShadowSceneSource.Reset();
    state.activeShadowSceneSource.Reset();
    state.staticShadowPrimaryInstances.clear();
    state.staticShadowPrimaryMaterialSources.clear();
    state.dynamicShadowPrimaryInstances.clear();
    state.dynamicShadowPrimaryMaterialSources.clear();

    RENDER3D::GPUDRIVEN::GpuDrivenPassSource& staticPass =
        state.staticShadowSceneSource.GetPass(RENDER3D::GPUDRIVEN::GpuDrivenPassKind::Shadow);
    staticPass.Reset();
    staticPass.gpuSceneBaseIndex = 0;
    staticPass.clusterEligible = sourcePass->clusterEligible;

    RENDER3D::GPUDRIVEN::GpuDrivenPassSource& dynamicPass =
        state.dynamicShadowSceneSource.GetPass(RENDER3D::GPUDRIVEN::GpuDrivenPassKind::Shadow);
    dynamicPass.Reset();
    dynamicPass.gpuSceneBaseIndex = 0;
    dynamicPass.clusterEligible = sourcePass->clusterEligible;

    if (sourcePass->instances != nullptr) {
        const std::vector<RENDER3D::RUNTIME::SurfaceGpuSceneMaterialSource>* sourceMaterials =
            sourcePass->materialSources;
        for (size_t sourceIndex = 0; sourceIndex < sourcePass->instances->size(); ++sourceIndex) {
            const RENDER3D::RUNTIME::SurfaceGpuSceneInstance& instance = (*sourcePass->instances)[sourceIndex];
            if (!IsPrimaryShadowCaster(instance)) {
                continue;
            }

            const RENDER3D::RUNTIME::SurfaceGpuSceneMaterialSource* material =
                sourceMaterials != nullptr && sourceIndex < sourceMaterials->size() ? &(*sourceMaterials)[sourceIndex]
                                                                                    : nullptr;
            const bool staticCaster = IsStaticPrimaryShadowCaster(instance, material);
            state.shadowPrimaryLocations[sourceIndex] = {
                static_cast<uint32_t>(staticCaster ? state.staticShadowPrimaryInstances.size()
                                                   : state.dynamicShadowPrimaryInstances.size()),
                staticCaster};
            ++state.debugStats.shadowSourceUpdatedInstanceCount;
            if (staticCaster) {
                AppendShadowPrimaryInstance(instance, material, state.staticShadowPrimaryInstances,
                                            state.staticShadowPrimaryMaterialSources);
            } else {
                AppendShadowPrimaryInstance(instance, material, state.dynamicShadowPrimaryInstances,
                                            state.dynamicShadowPrimaryMaterialSources);
            }
        }
    }

    if (!state.staticShadowPrimaryInstances.empty()) {
        staticPass.instances = &state.staticShadowPrimaryInstances;
        staticPass.materialSources = &state.staticShadowPrimaryMaterialSources;
        staticPass.gpuSceneInstanceCount = static_cast<uint32_t>((std::min)(
            state.staticShadowPrimaryInstances.size(), static_cast<size_t>((std::numeric_limits<uint32_t>::max)())));
    }

    if (!state.dynamicShadowPrimaryInstances.empty()) {
        dynamicPass.instances = &state.dynamicShadowPrimaryInstances;
        dynamicPass.materialSources = &state.dynamicShadowPrimaryMaterialSources;
        dynamicPass.gpuSceneInstanceCount = static_cast<uint32_t>((std::min)(
            state.dynamicShadowPrimaryInstances.size(), static_cast<size_t>((std::numeric_limits<uint32_t>::max)())));
    }

    state.staticShadowSceneSource.sourceInstanceCount = staticPass.gpuSceneInstanceCount;
    state.staticShadowSceneSource.layoutVersion = BuildShadowSourceLayoutHash(staticPass);
    state.staticShadowSceneSource.sourceVersion = BuildShadowSourceContentHash(staticPass);
    state.staticShadowSceneSource.dirtyBaseSourceVersion = 0u;

    state.dynamicShadowSceneSource.sourceInstanceCount = dynamicPass.gpuSceneInstanceCount;
    state.dynamicShadowSceneSource.layoutVersion = BuildShadowSourceLayoutHash(dynamicPass);
    state.dynamicShadowSceneSource.sourceVersion = BuildShadowSourceContentHash(dynamicPass);
    state.dynamicShadowSceneSource.dirtyBaseSourceVersion = 0u;

    return PublishShadowSceneSources(state, *sourcePass);
}

void SyncShadowGpuDrivenBackendAvailability(ShadowRendererState& state) {
    RENDER3D::GPUDRIVEN::GpuDrivenBackendAvailability availability{};
    const RENDER3D::MESHLET::MeshletRenderBackendStats& meshletStats = state.meshletRenderBackend.GetStats();
    availability.meshShaderForwardPipelineReady = meshletStats.shadowPipelineReady;
    state.gpuDrivenLayer.SetBackendAvailability(availability);
}

} // namespace HIKARI::SHADOW::INTERNAL

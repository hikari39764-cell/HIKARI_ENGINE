#pragma once

#include <cstdint>

#include <d3d12.h>

#include "Diagnostics/HIKARI_EffectProfile.h"

namespace HIKARI::GFX::GPU_PROFILE {

// GPU の計時は登録表（Diagnostics/HIKARI_MetricRegistry.h）へ出す。
// frame.gpuMs（コマンド全体）と gpu.<pass 名>.ms|calls|selfMs。結果は読み戻しのため数フレーム遅れて届く。

// 1 フレームで計れる実行回数の上限。同じ pass も実行のたびに 1 組ずつ使う。固定長なのでフレームごとの確保はない。
inline constexpr uint32_t kMaxExecutionsPerFrame = 512u;
// 特効ごとの耗時（EFFECT_PROFILE）のための、タグ付きの区間の 1 フレームの上限。pass の計時とは別の query heap で、
// 性能捕獲が特効の内訳を採る間だけ（初めて有効になった時に）作る。
inline constexpr uint32_t kMaxTaggedSpansPerFrame = 1024u;

enum class Pass : uint32_t {
    ShadowMap = 0,
    GeometryAux,
    ClusterCull,
    DepthPrepass,
    MeshletDrawGeometryAux,
    MeshletDrawDepthPrepass,
    MeshletDrawForward,
    MeshletDrawDepthAware,
    MeshletDrawTransparent,
    MeshletDrawGeometryOutline,
    MeshletDrawVisibilityOverlay,
    MeshletDrawShadow,
    MeshletDrawShadowStatic,
    MeshletDrawShadowDynamic,
    MeshletDrawShadowFallback,
    SsaoMain,
    SsaoBlur,
    ScreenSpaceReflections,
    SubsurfaceScattering,
    RayTracedShadow,
    PathTracedReference,
    TemporalMotionVectors,
    TemporalMasks,
    TemporalStableDepth,
    TemporalTaaResolve,
    TemporalDlaaResolve,
    TemporalDlssResolve,
    ForwardOpaque,
    ModuleSurfaces,
    ModuleSurfaceShadows,
    DepthAware,
    ForwardTransparent,
    DepthOfField,
    MotionBlur,
    ParticleSimulation,
    ParticleDraw,
    FluidSimulation,
    FluidRender,
    VolumetricLighting,
    StylizedGeometryOutline,
    StylizedVisibilityOverlay,
    StylizedScreenFeatures,
    PostSceneResolve,
    PostPreTemporal,
    PostHdr,
    PostBloom,
    PresentationComposition,
    GameViewResolve,
    SceneLayers,
    UiLayers,
    ImGui,
    WaterVisibilityDepth,
    VolumetricClouds,
    SceneCaptures,
    CommandFrame,
    EnvironmentLighting,
    DynamicDiffuseGi,
    CloudSolarVisibility,
    RuntimeRayScenePreparation,
    // 前向き不透明の Meshlet Draw Forward の中を、描く PSO の種類で分けた入れ子の区間。
    MeshletForwardStandard,
    MeshletForwardMaterialProgram,
    MeshletForwardShadingClass,
    // 着色の類の屏幕深度层（前向き不透明の前）。
    MeshletScreenLayers,
    // 着色の類の重ね（前向き不透明の後）。
    MeshletShadingClassOverlay,
    // 着色の類の描線の色（引擎の幾何の描線の後）。
    MeshletShadingClassOutline,
    GameUi,
    // 流体の解算（Fluid Simulation）と描画（Fluid Render）の中を工程で分けた入れ子の区間。解算は子步ごとに計る。
    FluidSolveActivity,
    FluidSolveAdvect,
    FluidSolveForces,
    FluidSolvePressure,
    FluidRenderLight,
    FluidRenderCameraVolume,
    FluidRenderMarch,
    Count
};

const char* ToString(Pass pass);
// pass の所属モジュール（Render3D、Vfx、Post など）。pass の表の同じ行で宣言している。
const char* ModuleOf(Pass pass);
void SetEnabled(bool enabled, const char* unavailableReason = "");
bool IsEnabled();

void BeginFrame(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12GraphicsCommandList* cmd, uint64_t frameIndex,
                uint64_t completedFence, uint64_t retireFence);
void EndFrame(ID3D12GraphicsCommandList* cmd);
void Shutdown();
void ResetStatistics();

bool BeginPass(ID3D12GraphicsCommandList* cmd, Pass pass);
void EndPass(ID3D12GraphicsCommandList* cmd, Pass pass);

// タグ付きの区間：EFFECT_PROFILE が有効な間だけ時間印を打ち、結果は pass の計時と同じ読み戻しの輪で EFFECT_PROFILE へ渡す。
// tag は kind が表す行の番号（EFFECT_PROFILE の FindOrAddInstance / BeginFluidDomain の戻り値）。区間の中で別の区間は
// 開けない（開こうとすると偽を返す）。ScopedGpuTimerGroup の中では、pass と同じく計らない。無効な間は読み 1 回で抜ける。
bool BeginTaggedSpanImpl(ID3D12GraphicsCommandList* cmd, EFFECT_PROFILE::GpuKind kind, uint32_t tag);
void EndTaggedSpan(ID3D12GraphicsCommandList* cmd);
inline bool BeginTaggedSpan(ID3D12GraphicsCommandList* cmd, EFFECT_PROFILE::GpuKind kind, uint32_t tag) {
    return EFFECT_PROFILE::IsEnabled() && tag != EFFECT_PROFILE::kNoTag && BeginTaggedSpanImpl(cmd, kind, tag);
}

class ScopedTaggedSpan {
public:
    ScopedTaggedSpan(ID3D12GraphicsCommandList* cmd, EFFECT_PROFILE::GpuKind kind, uint32_t tag) : cmd_(cmd) {
        active_ = BeginTaggedSpan(cmd, kind, tag);
    }
    ~ScopedTaggedSpan() {
        if (active_)
            EndTaggedSpan(cmd_);
    }
    ScopedTaggedSpan(const ScopedTaggedSpan&) = delete;
    ScopedTaggedSpan& operator=(const ScopedTaggedSpan&) = delete;

private:
    ID3D12GraphicsCommandList* cmd_ = nullptr;
    bool active_ = false;
};

// pass を計測した最後の読み戻し済みフレームの番号（BeginFrame の frameIndex。まだ無ければ 0）と、そのフレームの合計 [ms]。
// 見積もりを実測で合わせる側（流体の解算の予算）が、同じフレームの見積もりと組にして読む。
struct PassReading {
    uint64_t frameIndex = 0u;
    double ms = 0.0;
};
PassReading LastPassReading(Pass pass);

class ScopedGpuTimer {
public:
    ScopedGpuTimer(ID3D12GraphicsCommandList* cmd, Pass pass);
    ~ScopedGpuTimer();

    ScopedGpuTimer(const ScopedGpuTimer&) = delete;
    ScopedGpuTimer& operator=(const ScopedGpuTimer&) = delete;

private:
    ID3D12GraphicsCommandList* cmd_ = nullptr;
    Pass pass_ = Pass::Count;
    bool active_ = false;
};

class ScopedGpuTimerGroup final {
public:
    ScopedGpuTimerGroup(ID3D12GraphicsCommandList* cmd, Pass pass);
    ~ScopedGpuTimerGroup();
    ScopedGpuTimerGroup(const ScopedGpuTimerGroup&) = delete;
    ScopedGpuTimerGroup& operator=(const ScopedGpuTimerGroup&) = delete;

private:
    ScopedGpuTimer timer_;
};

} // namespace HIKARI::GFX::GPU_PROFILE

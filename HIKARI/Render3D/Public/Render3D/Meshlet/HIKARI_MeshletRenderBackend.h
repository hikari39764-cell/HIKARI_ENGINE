#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>

#include <d3d12.h>
#include <wrl/client.h>

#include "Gfx/HIKARI_GpuFrameProfiler.h"
#include "Render3D/Meshlet/HIKARI_MeshletVisibility.h"
#include "Render3D/GpuDriven/Backend/HIKARI_GeometryBackendContext.h"
#include "Render3D/GpuDriven/HIKARI_GpuDrivenCommandBucket.h"
#include "Render3D/Settings/HIKARI_RenderQualitySettings.h"

namespace HIKARI::RENDER3D::MESHLET {

constexpr size_t kForwardOpaquePipelineVariantCount = static_cast<size_t>(ForwardShadingCostMode::Count);
// 前向きで標準 PBR とは別の PSO で描く材質の類：材質 program（式・風格化）と模块の着色の類。AS が面の flag で可視範囲を
// 類ごとに振り分ける。
constexpr size_t kProgramClass = 0u;
constexpr size_t kModuleClass = 1u;
constexpr size_t kShadedClassCount = 2u;

enum class MeshletPipelineKind : uint32_t {
    ForwardOpaque,
    ForwardDepthAware,
    ForwardTransparent,
    Shadow,
    GeometryAux,
    GeometryAuxFeatureMask,
    GeometryOutline,
    VisibilityOverlay,
    DepthPrepass,
    WaterVisibility,
    // 着色の類の屏幕深度层：前向き不透明の可視範囲のうち模块の類の面だけを、類を編んだ層の PS で描く（深度を使わず
    // MAX で混ぜる）。類が層を書くと登記し、類の PSO が出来た時だけある。
    ScreenLayers,
    // 着色の類の重ね：前向き不透明の後、模块の類の面のうち隠れた画素（深度が奥）だけを類の重ねの PS で前乗算の
    // 不透明度で描く（深度は書かない）。類が重ねを描くと登記し、類の PSO が出来た時だけある。
    ShadingClassOverlay,
    // 着色の類の描線の色：引擎の幾何の描線の後、描線を持つ模块の類の面の殻を類の描線の PS でもう一度描く（同じ殻なので
    // 深度は等しく、色だけが塗り替わる）。類が描線の色を決めると登記し、類の PSO が出来た時だけある。
    ShadingClassOutline,
};

namespace MeshletPipelineMask {
constexpr uint32_t ForwardOpaque = 1u << 0;
constexpr uint32_t ForwardDepthAware = 1u << 1;
constexpr uint32_t ForwardTransparent = 1u << 2;
constexpr uint32_t Shadow = 1u << 3;
constexpr uint32_t GeometryAux = 1u << 4;
constexpr uint32_t DepthPrepass = 1u << 5;
constexpr uint32_t GeometryOutline = 1u << 6;
constexpr uint32_t VisibilityOverlay = 1u << 7;
// Auxiliary producer only.  It is requested with the main renderer
// but deliberately excluded from global readiness so missing water
// shaders/PSOs preserve the core mesh-shader route and opaque-depth
// fallback.
constexpr uint32_t WaterVisibility = 1u << 8;
constexpr uint32_t GeometryAuxFeatureMask = 1u << 9;
// 模块の着色の類が出来てから作る任意の段（全体の就绪に入れない）。
constexpr uint32_t ScreenLayers = 1u << 10;
constexpr uint32_t ShadingClassOverlay = 1u << 11;
constexpr uint32_t ShadingClassOutline = 1u << 12;
constexpr uint32_t MainRenderer = ForwardOpaque | ForwardDepthAware | ForwardTransparent | GeometryAux |
                                  GeometryAuxFeatureMask | GeometryOutline | VisibilityOverlay | DepthPrepass |
                                  WaterVisibility | ScreenLayers | ShadingClassOverlay | ShadingClassOutline;
constexpr uint32_t ShadowRenderer = Shadow;
constexpr uint32_t All = MainRenderer | ShadowRenderer;
} // namespace MeshletPipelineMask

struct MeshletRenderBackendStats {
    MeshletVisibilityStats visibility{};
    bool initialized = false;
    bool shaderModel65Supported = false;
    bool meshShaderSupported = false;
    bool meshShaderPipelineStatsSupported = false;
    bool shaderCompileReady = false;
    bool dispatchArgumentBufferReady = false;
    bool dispatchCommandSignatureReady = false;
    bool forwardPipelineReady = false;
    bool depthAwarePipelineReady = false;
    bool transparentPipelineReady = false;
    bool shadowPipelineReady = false;
    bool geometryAuxPipelineReady = false;
    bool geometryFeatureMaskPipelineReady = false;
    bool geometryOutlinePipelineReady = false;
    bool visibilityOverlayPipelineReady = false;
    bool depthPrepassPipelineReady = false;
    bool waterVisibilityPipelineReady = false;
    bool pipelineReady = false;
    uint32_t meshShaderTier = 0;
    size_t pipelineCreateRequestCount = 0;
    size_t pipelineCreateReadyCount = 0;
    size_t preparedForwardVariantCount = 0;
    size_t failedForwardVariantCount = 0;
    size_t requestedDispatchCount = 0;
    size_t submittedDispatchCount = 0;
    size_t skippedDispatchCount = 0;
    size_t submitCallCount = 0;
    size_t skippedBucketCount = 0;
    size_t forwardSubmittedDispatchCount = 0;
    size_t geometryAuxSubmittedDispatchCount = 0;
    size_t geometryOutlineSubmittedDispatchCount = 0;
    size_t visibilityOverlaySubmittedDispatchCount = 0;
    size_t depthPrepassSubmittedDispatchCount = 0;
    size_t shadowSubmittedDispatchCount = 0;
    size_t screenLayersSubmittedDispatchCount = 0;
    size_t shadingClassOverlaySubmittedDispatchCount = 0;
    size_t shadingClassOutlineSubmittedDispatchCount = 0;
    size_t backFaceSubmitCallCount = 0;
    size_t doubleSidedSubmitCallCount = 0;
};

struct MeshletRenderExecutionContext {
    ID3D12GraphicsCommandList* commandList = nullptr;
    GPUDRIVEN::GpuDrivenPassKind pass = GPUDRIVEN::GpuDrivenPassKind::ForwardOpaque;
    const GPUDRIVEN::GpuVisibilityResult* visibility = nullptr;
    const GPUDRIVEN::GpuDrivenDrawCommandRange* drawCommandRange = nullptr;
    MeshletPipelineKind pipelineKind = MeshletPipelineKind::ForwardOpaque;
    GFX::GPU_PROFILE::Pass profilePass = GFX::GPU_PROFILE::Pass::Count;
    bool reflectionCapture = false;
    bool subsurfaceCapture = false;
    // GeometryAux が当該フレームの不透明面の深度を全部書いた（MeshPassResources::opaqueDepthComplete）。
    bool opaqueDepthComplete = false;
    ForwardShadingCostMode forwardCostMode = ForwardShadingCostMode::Full;
    // Forward は標準 PBR の面と、材質 program・模块の着色の類の面を類ごとの別 PSO で描く。類の面がある光の分割
    // （RUNTIME::FORWARD_LIGHTING_PARTITION）。0 の類と、面の無い分割は dispatch を省く。
    uint32_t materialProgramLighting = 0u;
    uint32_t moduleShadingLighting = 0u;
    // debug view 中の Forward は全経路 PSO で描き、分割前と同じ表示を保つ。
    bool forwardDebugView = false;
};

class MeshletRenderBackend final {
public:
    using PipelineBucketArray =
        std::array<Microsoft::WRL::ComPtr<ID3D12PipelineState>, GPUDRIVEN::kGpuDrivenCommandBucketCount>;
    using ForwardPipelineVariantArray = std::array<PipelineBucketArray, kForwardOpaquePipelineVariantCount>;

    bool Initialize(ID3D12Device* device, ID3D12RootSignature* rootSignature);
    bool Initialize(ID3D12Device* device, ID3D12RootSignature* rootSignature, uint32_t pipelineMask);
    // SSR capture PSO が使えるか。PSO は Initialize が別スレッドで作り、完成前と失敗時は false。
    bool PrepareReflectionCapture(bool captureSubsurface = false);
    // 診断 variant は最初の要求時にだけ準備する。失敗は Reset まで再試行しない。
    bool PrepareForwardVariant(ForwardShadingCostMode mode);
    // debug view 用の全経路 Forward PSO。最初の要求時にだけ作る。
    bool PrepareForwardDebugPipelines();
    // 屏幕深度层を描ける（模块の着色の類が層を書き、その PSO が出来ている）。
    bool HasScreenLayerPipelines() const;
    // 着色の類の重ねを描ける（模块の着色の類が重ねを描き、その PSO が出来ている）。
    bool HasShadingClassOverlayPipelines() const;
    // 着色の類の描線の色を描ける（模块の着色の類が描線の色を決め、その PSO が出来ている）。
    bool HasShadingClassOutlinePipelines() const;
    void Reset();
    // 終了の前に：模块の着色の類の編訳をやめさせて待つ（編訳器と着色器の残しを静的な破棄より先に手放す）。
    void FinishBackgroundWork() noexcept;
    void ResetFrame();
    void ResetVisibility() {
        visibility_.Reset();
        stats_.visibility = {};
    }
    bool Execute(const MeshletRenderExecutionContext& ctx);
    MeshletVisibilityBinding BeginVisibility(const GFX::Context& graphics, const DEPTH::DepthPyramidView* depth,
                                             MeshletVisibilityPhase phase,
                                             const DEPTH::DepthPyramidView* history = nullptr) {
        auto binding = visibility_.Begin(graphics, depth, phase, history);
        stats_.visibility = visibility_.GetStats();
        return binding;
    }
    void EndVisibility(const GFX::Context& graphics) {
        visibility_.End(graphics);
        stats_.visibility = visibility_.GetStats();
    }

    const MeshletRenderBackendStats& GetStats() const;
    // Query only: 未作成の診断 variant は nullptr。通常描画への fallback は Execute が決める。
    ID3D12PipelineState* GetPipelineState(MeshletPipelineKind kind, GPUDRIVEN::GpuDrivenCommandBucket bucket,
                                          ForwardShadingCostMode costMode = ForwardShadingCostMode::Full) const;

private:
    // Forward は標準 PBR と材質 program の両方の PSO が揃って初めて描ける。
    void ApplyMaterialProgramReadiness();
    // AS・MS・PS から bucket ごとの Forward PSO を作る。どれかが失敗すれば out を変えない。
    bool CreateForwardBucketPipelines(const char* amplificationId, const char* pixelId, const wchar_t* debugName,
                                      PipelineBucketArray& out);
    bool AreReflectionPipelinesReady(bool captureSubsurface) const;

    // 深度を読む Forward で、別 PSO の類の面を光照贴图・探針・頂点の環境光で分けた PSO。
    struct ShadedLightingPipelines {
        PipelineBucketArray probe{};
        PipelineBucketArray lightmap{};
        PipelineBucketArray vertexGi{};
        bool IsReady(size_t bucket) const noexcept { return probe[bucket] && lightmap[bucket] && vertexGi[bucket]; }
    };
    // 深度を読む Forward を光照贴图の有無で分けた PSO。AS が面の flag で可視範囲を振り分け、光照贴图の面の PS は探針を
    // 読む命令を持たない（読まない分岐でも命令があるだけで register を占め、光照贴图だけの教室で前向きが 4 割遅かった）。
    // 探針の面の PS は分けない PS と同じ。環境の拡散光を頂点ごとに読む面（vertexGi）は mesh shader が頂点ごとに読み、
    // PS は探針の命令を持たない。全組が揃った bucket だけ分けて描く。
    struct LightingSplitPipelines {
        PipelineBucketArray standardProbe{};
        PipelineBucketArray standardLightmap{};
        PipelineBucketArray standardMass{};
        std::array<ShadedLightingPipelines, kShadedClassCount> shaded{};
        bool IsReady(size_t bucket) const noexcept {
            if (!standardProbe[bucket] || !standardLightmap[bucket] || !standardMass[bucket])
                return false;
            for (const ShadedLightingPipelines& shadedClass : shaded) {
                if (!shadedClass.IsReady(bucket))
                    return false;
            }
            return true;
        }
    };

    // Forward capture の PSO。captureSubsurface と深度の扱い（書く／読むだけ）ごとに標準 PBR の面と材質 program の面を
    // 別 PSO で描く（通常の Forward と同じ分割。4 番目 = 次表面散乱の拡散光、持たない時は UNKNOWN）。
    static constexpr size_t kCaptureVariantCount = 4u;
    static size_t CaptureVariantIndex(bool captureSubsurface, bool readDepth) noexcept {
        return (captureSubsurface ? 1u : 0u) + (readDepth ? 2u : 0u);
    }
    struct ReflectionCapturePipelines {
        std::array<PipelineBucketArray, kCaptureVariantCount> standard{};
        std::array<std::array<PipelineBucketArray, kCaptureVariantCount>, kShadedClassCount> shaded{};
        // 深度を読む capture の光照贴图での分割（[次表面散乱の拡散光を持つか]）。
        std::array<LightingSplitPipelines, 2> lightingRead{};
    };

    // GeometryAux が当該フレームの不透明面の深度を全部書いた後の Forward（Full）の PSO。深度を書かず LESS_EQUAL で読むだけに
    // して、discard を持つ PS でも隠れた面を着色の前に捨てる（深度を書くと提前深度が効かず、隠れた面まで GI を引いていた）。
    // 別スレッドで作り、揃うまでは深度を書く通常の PSO で描く（結果は同じで、隠れた面を省けないだけ）。
    struct ReadDepthForwardPipelines {
        PipelineBucketArray standard{};
        std::array<PipelineBucketArray, kShadedClassCount> shaded{};
        LightingSplitPipelines lighting{};
    };
    void CollectReadDepthPipelines();

    // 模块の着色の類（登記表の類の HLSL）を実行時に編んで作った PSO と、その編訳の状態（cpp の中で定義）。類が
    // 登記されるか変わると別スレッドで編み、出来るまでと失敗した時は、類の面を材質 program の PS で作った回退の
    // PSO（shaded[kModuleClass]）で描く。
    struct ModuleClassState;
    // 毎フレーム：編み終えた PSO を受け取り、登記表の類が変わっていれば編み直しを始める。
    void UpdateModuleClassPipelines();

    MeshletVisibility visibility_{};
    Microsoft::WRL::ComPtr<ID3D12Device> device_{};
    Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSignature_{};
    ReflectionCapturePipelines reflectionPipelines_{};
    std::future<ReflectionCapturePipelines> reflectionCaptureTask_{};
    ReadDepthForwardPipelines readDepthPipelines_{};
    std::future<ReadDepthForwardPipelines> readDepthTask_{};
    std::shared_ptr<ModuleClassState> moduleClass_{};
    // [0] は標準 PBR の面だけを描く通常 PSO。診断 variant は一般面すべてを描く。
    ForwardPipelineVariantArray forwardPipelineStates_{};
    // 深度を書く通常の Forward の別 PSO の類（[kProgramClass]、[kModuleClass]）。
    std::array<PipelineBucketArray, kShadedClassCount> shadedForwardPipelineStates_{};
    std::array<bool, kForwardOpaquePipelineVariantCount> forwardVariantAttempted_{};
    PipelineBucketArray depthAwarePipelineStates_{};
    PipelineBucketArray transparentPipelineStates_{};
    PipelineBucketArray shadowPipelineStates_{};
    PipelineBucketArray geometryAuxPipelineStates_{};
    // GeometryAux を被覆で分けた PSO：捨てない面（捨てる命令の無い PS、先に描く）と捨てうる面（後で描く）。両方揃った
    // bucket だけ分けて描く。
    PipelineBucketArray geometryAuxOpaquePipelineStates_{};
    PipelineBucketArray geometryAuxClipPipelineStates_{};
    PipelineBucketArray geometryFeatureMaskPipelineStates_{};
    PipelineBucketArray geometryOutlinePipelineStates_{};
    PipelineBucketArray visibilityOverlayPipelineStates_{};
    PipelineBucketArray depthPrepassPipelineStates_{};
    PipelineBucketArray waterVisibilityPipelineStates_{};
    PipelineBucketArray forwardDebugPipelineStates_{};
    bool forwardDebugAttempted_ = false;
    uint32_t pipelineMask_ = MeshletPipelineMask::All;
    MeshletRenderBackendStats stats_{};
};

} // namespace HIKARI::RENDER3D::MESHLET

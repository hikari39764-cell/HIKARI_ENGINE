#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

#include <d3d12.h>
#include <wrl/client.h>

#include "Gfx/HIKARI_DynamicUploadBuffer.h"
#include "Gfx/HIKARI_GfxContext.h"
#include "RenderCore/Resources/Descriptors/HIKARI_RenderResourceDescriptorPool.h"
#include "Render3D/Vfx/Fluid/HIKARI_FluidResidency.h"
#include "Render3D/Vfx/HIKARI_FluidShapeVolume.h"
#include "Render3D/Vfx/HIKARI_FluidVolumePass.h"

// 体積流体の解算の GPU 側：根と各 pass の PSO、域ごとの体積、1 子步と V 循環の記録。CPU の段取り（どの域を何子步
// 解くか、定数と源の表）は HIKARI_FluidVolumePass.cpp。
namespace HIKARI::RENDER3D::FLUID::INTERNAL {

// Render3D_FluidSimulation.hlsl の入口と同じ並び。
enum class FluidEntry : uint32_t {
    Clear,
    AdvectForward,
    AdvectCorrect,
    Curl,
    ForceField,
    ApplyForces,
    Divergence,
    Smooth,
    ResidualRestrict,
    Prolong,
    CoarsestSolve,
    Project,
    Occupancy,
    Diagnostics,
    Slice,
    Activity,
    Glow,
    InjectionClear,
    Count
};

class FluidSolverPipeline final {
public:
    bool Ensure(ID3D12Device* device);
    void Retire(const GFX::Context& context);
    ID3D12RootSignature* Root() const noexcept { return root_.Get(); }
    ID3D12PipelineState* Get(FluidEntry entry) const noexcept { return pipelines_[static_cast<size_t>(entry)].Get(); }

private:
    Microsoft::WRL::ComPtr<ID3D12RootSignature> root_{};
    std::array<Microsoft::WRL::ComPtr<ID3D12PipelineState>, static_cast<size_t>(FluidEntry::Count)> pipelines_{};
    ID3D12Device* device_ = nullptr;
    bool failed_ = false;
};

struct FluidVolume {
    Microsoft::WRL::ComPtr<ID3D12Resource> resource{};
    RenderResourceView srv{};
    RenderResourceView uav{};
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    uint32_t size[3]{};
};

// 光照体積を最後に書いた時の入力。同じなら書き直さない（密度・太陽の域の局所での向き・消光・格の大きさで決まる）。
struct FluidLightKey {
    uint64_t densityVersion = UINT64_MAX;
    float sun[3]{};
    float extinction = 0.0f;
    float cellSize = 0.0f;

    bool operator==(const FluidLightKey&) const noexcept = default;
};

// 1 つの域の体積。速度と密度は 3 枚ずつを子步ごとに役を回して使い（MacCormack の前進・修正・力の一時置き）、
// 圧力と右辺は多重网格の段ごとに 1 枚。統計の buffer は砖块ごとの最大密度、診断（散度・密度の総量）、疎な解算の活動状態、
// 最後に押すものの表の行ごとの汇の吸い込み量（float、kMaximumFluidInteractionsPerDomain 個）。
struct FluidDomainResources {
    FluidGridLayout layout{};
    std::array<FluidVolume, 3> velocity{};
    std::array<FluidVolume, 3> density{};
    // 燃料（RG16F：x 燃料、y この子步の燃える速さ [1/s]）。子步の頭は fuel[0]（燃焼の無い域は 1 格の置き場）。
    std::array<FluidVolume, 2> fuel{};
    std::vector<FluidVolume> pressure{};
    std::vector<FluidVolume> rhs{};
    // 描画の光照体積（格子の半分の分辨率、RGBA16F：x 太陽への光学的な厚さ、y 空への光学的な厚さ、z 近くの遮り）。
    // 入力（lightKey）が変わった時だけ描く視図が書き直す。
    FluidVolume light{};
    FluidLightKey lightKey{};
    Microsoft::WRL::ComPtr<ID3D12Resource> stats{};
    D3D12_RESOURCE_STATES statsState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, GFX::kFrameResourceCount> readback{};
    // 速度・密度・燃料の体積を予約資源で作り、烟のある辺りの分块だけに記憶を貸すか（HIKARI_FluidResidency.h）と、その住まい。
    // bytes は密な部分（圧力・光照体積・統計・注入）と住んでいる分块の合計。
    FluidResidency residency{};
    // 圧力の体積に今入っている解の窓（窓の中の格を体積の原点から詰めて置く）。窓が変わった子步は段 0 を 0 から解き直す。
    FluidPressureWindow pressureWindow{};
    uint64_t denseBytes = 0u;
    uint32_t bricks = 0u;
    uint32_t statsBytes = 0u;
    uint64_t bytes = 0u;
    // 粒子からの注入（Render3D_ParticleSimulation.hlsl の FluidInjection）：格子の半分の分辨率の格ごとに固定小数点の
    // int 7 つと、砖块ごとの印。使う域だけ作る（EnsureFluidInjection）。
    Microsoft::WRL::ComPtr<ID3D12Resource> injection{};
    uint32_t injectionCells[3]{};
    uint32_t InjectionWords() const noexcept {
        return 7u * injectionCells[0] * injectionCells[1] * injectionCells[2] + bricks;
    }
    // 形が模型の源（FluidSourceShape::Model）が読む距離の体積。持ち主は FluidVolumePass で、解くフレームごとに指し直す
    // （模型の源が無い域は、どこも外の 1 格の体積）。
    FluidVolume* shapeVolume = nullptr;

    uint32_t BrickCount() const noexcept { return bricks; }
    uint32_t DiagnosticsOffset() const noexcept { return bricks * 4u; }
    uint32_t ActivityOffset() const noexcept { return bricks * 12u; }
    uint32_t SinkOffset() const noexcept { return bricks * 16u; }
    // 砖块ごとの発光（Σ 起亮の色の分 × 格の色 rgb と Σ 発光量、Σ 熱い端の分 × 格の色 rgb、Σ 発光量 × 格子座標）、48 byte ずつ。
    uint32_t GlowOffset() const noexcept { return SinkOffset() + kMaximumFluidInteractionsPerDomain * 4u; }
};

// 世界（または親）の向き v を、回転 rotation の局所の向きへ移す。
inline MATH::Vec3 RotateToFluidLocal(const MATH::Quat& rotation, const MATH::Vec3& v) noexcept {
    return MATH::RotateVector({-rotation.x, -rotation.y, -rotation.z, rotation.w}, v);
}

// Render3D_FluidSimulation.hlsl の FluidDomainCB と同じ並び（域の定数 b0）。
struct alignas(16) FluidDomainConstantsGpu {
    uint32_t size[4];
    float cell[4];
    float motion[4];
    float dissipation[4];
    float up[4];
    float inertia[4];
    uint32_t interactions[4];
    // 燃焼：x 点火温度、y 燃える速さ、z 燃焼 1 あたりの燃料、w 燃焼 1 あたりの熱 / x 燃焼 1 あたりの煤、y 燃焼 1 あたりの
    // 膨張、z 1 なら燃焼する域。
    float combustion0[4];
    float combustion1[4];
    // 粒子からの注入の緩衝の半分の分辨率の格の数（無ければ 0）。受け取る子步は interactions[3] の 4。
    uint32_t injection[4];
    // 相対風：xyz 平流に足す一様な流れ（域の局所 [m/s]、-relativeWind × 域の速さ）。w 砖块を烟があるとみなす最大密度
    // （FluidOccupiedDensity）。
    float frameWind[4];
    // 圧力を解く窓（FluidPressureWindow）：xyz 原点（格）、w 窓の閉じた面の印 / xyz 格の数（解かない時は 0）。
    uint32_t pressureOrigin[4];
    uint32_t pressureSize[4];
};
static_assert(sizeof(FluidDomainConstantsGpu) == 208u);
// 砖块を「烟がある」とみなす最大密度：砖块を横切る光学的な厚さが 0.002 になる密度。固定の 1e-3 だと大きな域の薄い霞
// （160 m・192 格の烟壳で 1e-3 でも 100 m の視線では光学的な厚さ 0.6）が不活動として消え、描画でも飛ばされて砖块の
// 四角い縁が見えた。解算の活動・描画の飛ばし・占有の回読が同じ値を使う。
inline float FluidOccupiedDensity(float extinction, float cellSize) noexcept {
    return 0.002f / (std::max)(extinction * static_cast<float>(kFluidBrickCells) * cellSize, 1.0e-6f);
}
// 子步 stepIndex の域の定数：格子、子步の時間、閉じた面・涡度・浮力・重さ、消散、上向き、挂点の慣性（域の局所）、押すものの
// 数と統計の位置、flags（1 汇の吸い込み量を 0 に、2 吸い込みを数える、4 粒子からの注入を受け取る）、燃焼、注入の緩衝の形、
// 圧力を解く窓。
FluidDomainConstantsGpu PackFluidDomainConstants(const FluidDomainSettings& authored,
                                                 const FluidDomainResources& resources, uint32_t sourceCount,
                                                 double step, uint64_t stepIndex, const MATH::Vec3& up,
                                                 const MATH::Vec3& inertia, const MATH::Vec3& frameWind,
                                                 const FluidPressureWindow& window, uint32_t interactionCount,
                                                 uint32_t flags) noexcept;
// HIKARI_FluidGrid.hlsli の HikariFluidSource と同じ並び（源の表 t6 の 1 行）。
struct FluidSourceGpu {
    float rows[19][4];
};
static_assert(sizeof(FluidSourceGpu) == 304u);

// 回転と倍率の逆で、域の局所の点を源の局所へ、源の局所の向きを域の局所へ移す行と、形・注入・力場を詰める。source の
// 変換はこの子步の終わりの位置、sweep はこの子步の間に源が動いた量（世界 [m]）で、子步はその線分を掃いた形へ注入する。
FluidSourceGpu PackFluidSource(const FluidSourceSubmission& source, const MATH::Vec3& domainPosition,
                               const MATH::Quat& domainRotation, float cellSize, float burstDensity,
                               const MATH::Vec3& sweep);
// 源が届く範囲の半径（世界 [m]、源の位置から。形・縁・形状引导の帯・力場と風の半径）。域全体に届く源は無限大。
float FluidSourceReach(const FluidSourceSubmission& source, float cellSize) noexcept;
// そのうち烟を注入する形が届く範囲（形と縁だけ。Domain の形は無限大）。疎な域の住まいが使う。
float FluidSourceEmitReach(const FluidSourceSubmission& source, float cellSize) noexcept;

// HIKARI_FluidGrid.hlsli の HikariFluidInteraction と同じ並び（押すものの表 t7 の 1 行）。
struct FluidInteractionGpu {
    float rows[7][4];
};
static_assert(sizeof(FluidInteractionGpu) == 112u);

// 押すもの 1 つを域の局所空間へ移して詰める。domainVelocity は域の動く速さ（障碍物と注入の速度を域に対する速度にする）。
// 注入は worldPosition をこの子步の終わりにして渡し、emitToStart（そこから子步の始めの位置へ、域の局所）の線分を掃き、
// strength に strengthScale を掛ける（この子步が入れる割合）。注入でないものは emitToStart を読まない。
FluidInteractionGpu PackFluidInteraction(const FluidInteraction& interaction, const MATH::Vec3& domainPosition,
                                         const MATH::Quat& domainRotation, const MATH::Vec3& domainVelocity,
                                         const MATH::Vec3& emitToStart, float strengthScale);

// sparse なら速度・密度・燃料（燃焼する域）を予約資源で作る（住まいは空、UpdateFluidResidency が分块を貸す）。
bool CreateFluidDomainResources(ID3D12Device* device, const FluidGridLayout& layout, FluidDomainResources& resources,
                                bool sparse);
// 粒子からの注入の緩衝を作る（もう有れば何もしない）。created は作ったか（作った時は ClearInjection で 0 にする）。
bool EnsureFluidInjection(ID3D12Device* device, FluidDomainResources& resources, bool& created);
// mipLevels が 2 以上なら段を持つ体積（srv は全部の段、uav は段 0）。
bool CreateFluidVolumeTexture(ID3D12Device* device, DXGI_FORMAT format, uint32_t width, uint32_t height, uint32_t depth,
                              FluidVolume& volume, uint32_t mipLevels = 1u);
// 流体の緩衝（DEFAULT は UAV 可）。VIDEO_MEMORY の Vfx として数える。
bool CreateFluidBuffer(ID3D12Device* device, D3D12_HEAP_TYPE heapType, uint32_t bytes, D3D12_RESOURCE_STATES state,
                       Microsoft::WRL::ComPtr<ID3D12Resource>& buffer);
bool CreateFluidSliceTexture(ID3D12Device* device, DXGI_FORMAT format, uint32_t width, uint32_t height,
                             FluidVolume& volume);
// 模型の輪郭の距離の体積を R8_SNORM の 3D 貼図にして送り、読める状態にする（context の命令列に複製を積む。
// upload はこのフレームの上传の緩衝）。
bool CreateFluidShapeVolumeTexture(const GFX::Context& context, DX::DynamicUploadBuffer& upload,
                                   const FluidShapeVolume& shape, FluidVolume& volume);
void RetireVolume(const GFX::Context& context, FluidVolume& volume);
void RetireFluidDomainResources(const GFX::Context& context, FluidDomainResources& resources);

// 記録の窓口：根と PSO を設定し、入出力の状態を移し、dispatch の後に UAV の境界を張る。統計の buffer（占有・診断・疎な
// 解算の活動状態）はいつも束ねる。
struct FluidPassBindings {
    std::array<FluidVolume*, 4> inputs{};
    std::array<FluidVolume*, 3> outputs{};
    D3D12_GPU_VIRTUAL_ADDRESS sources = 0u;
    D3D12_GPU_VIRTUAL_ADDRESS interactions = 0u;
    FluidVolume* slice = nullptr;
};

class FluidRecorder final {
public:
    FluidRecorder(ID3D12GraphicsCommandList* commands, const FluidSolverPipeline& pipeline,
                  FluidDomainResources& domain, D3D12_GPU_VIRTUAL_ADDRESS constants) noexcept;

    void Dispatch(FluidEntry entry, const FluidPassBindings& bindings, const uint32_t (&passSize)[3],
                  const uint32_t (&passParams)[4], const uint32_t (&groups)[3]);
    void Clear(FluidVolume& volume);
    // 1 子步。velocityIndex / densityIndex は今の速度・密度の体積で、終わると新しい方へ進む。sources と interactions は
    // 源と押すものの表（数は域の定数）。頭で占有を数え直して砖块の活動状態を決め、動いていない砖块は解かない。圧力は
    // window の中だけ解く（域の定数の窓と同じもの）。
    void Substep(uint32_t& velocityIndex, uint32_t& densityIndex, D3D12_GPU_VIRTUAL_ADDRESS sources,
                 D3D12_GPU_VIRTUAL_ADDRESS interactions, uint32_t vCycles, const FluidPressureWindow& window);
    void Occupancy(uint32_t densityIndex);
    void Diagnostics(uint32_t velocityIndex, uint32_t densityIndex);
    // 発光を砖块ごとに数える（火の光源の回読）。起亮温度と熱い端の温度は描画の色帯と同じ値。
    void Glow(uint32_t velocityIndex, uint32_t densityIndex, float emissionTemperature, float hotTemperature);
    void Slice(uint32_t velocityIndex, uint32_t densityIndex, FluidVolume& output, FluidDebugField field, uint32_t axis,
               uint32_t index, bool visualize);
    void CopyStats(ID3D12Resource* readback);
    // 粒子からの注入の緩衝を 0 に戻す（作った時と、子步が受け取った後）。
    void ClearInjection();

private:
    void Transition(FluidVolume& volume, D3D12_RESOURCE_STATES state);
    void VCycle(const FluidPressureWindow& window);
    uint32_t Groups(uint32_t threads, uint32_t groupSize) const noexcept {
        return (threads + groupSize - 1u) / groupSize;
    }

    ID3D12GraphicsCommandList* commands_ = nullptr;
    const FluidSolverPipeline& pipeline_;
    FluidDomainResources& domain_;
    D3D12_GPU_VIRTUAL_ADDRESS constants_ = 0u;
};

} // namespace HIKARI::RENDER3D::FLUID::INTERNAL

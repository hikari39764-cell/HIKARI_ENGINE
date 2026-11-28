#pragma once

#include <cstddef>
#include <cstdint>

#include "Core/Math/HIKARI_Math3D.h"
#include "Render3D/Runtime/HIKARI_RenderSurfaceContract.h"
#include "Render3D/Runtime/HIKARI_SurfaceDrawPlan.h"
#include "Vfx/Common/HIKARI_FxTypes.h"

namespace HIKARI {
class Material;
}

namespace HIKARI::RENDER3D::RUNTIME {

enum class SurfaceGpuSceneInstanceFlags : uint32_t {
    None = 0,
    StaticGeometry = 1u << 0,
    CastShadow = 1u << 1,
    ReceiveShadow = 1u << 2,
    AlphaMasked = 1u << 3,
    Transparent = 1u << 4,
    MaterialOverride = 1u << 5,
    DoubleSided = 1u << 6,
    MaterialFx = 1u << 7,
    ClusterMainline = 1u << 8,
    WaterSurface = 1u << 9,
    DepthAware = 1u << 10,
    PassForwardOpaque = 1u << 11,
    PassDepthPrepass = 1u << 12,
    PassForwardDepthAware = 1u << 13,
    PassForwardTransparent = 1u << 14,
    PassShadow = 1u << 15,
    Skinned = 1u << 16,
    // 形態目標の重みが効いている面（変形の上傳区に重みの塊がある）。頂点が cook 時の包絡の外へ動く。
    MorphTargets = 1u << 17,
    CameraCenteredOcean = 1u << 18,
    FoliageWind = 1u << 19,
    // 材質 program（式・風格化）を持つ材質。Forward は標準 PBR の面と別 PSO で描く。
    MaterialProgram = 1u << 20,
    // 描画上の静的物体（ワールド変換が変わらない）。StaticGeometry（形が変わらない）と両方立てば、時域の物体運動を
    // 描かずカメラの運動ベクトルで足りる。
    StaticTransform = 1u << 21,
    // 実例に光照贴图がある（拡散の間接光は全面が光照贴图）。Forward は探針の命令を持たない PSO で描く。
    Lightmapped = 1u << 22,
    // 環境の拡散光を頂点ごとに読む材質（角色卡通）。Forward は mesh shader が頂点ごとに読む PSO で描く（光照贴图の
    // 面を除く）。
    VertexGi = 1u << 23,
    // 模块の着色の類の材質。Forward は MODULE の分割の PSO で描く（MaterialProgram も立つ）。
    ModuleShading = 1u << 24,
};

// 前向き不透明の光の分割（AS の HIKARI_SURFACE_LIGHTING）。標準 PBR とは別の PSO で描く材質の類（材質 program・模块の
// 着色の類）は、面がある分割だけを dispatch する（空の分割でも AS は可視範囲を全部見る）。
namespace FORWARD_LIGHTING_PARTITION {
inline constexpr uint32_t Probe = 1u << 0u;
inline constexpr uint32_t Lightmap = 1u << 1u;
inline constexpr uint32_t VertexGi = 1u << 2u;
} // namespace FORWARD_LIGHTING_PARTITION

// 実例の flag から面の光の分割（AS と同じ判定：光照贴图、頂点の環境光、探針の順）。
constexpr uint32_t ResolveForwardLightingPartition(uint32_t instanceFlags) noexcept {
    if ((instanceFlags & static_cast<uint32_t>(SurfaceGpuSceneInstanceFlags::Lightmapped)) != 0u)
        return FORWARD_LIGHTING_PARTITION::Lightmap;
    if ((instanceFlags & static_cast<uint32_t>(SurfaceGpuSceneInstanceFlags::VertexGi)) != 0u)
        return FORWARD_LIGHTING_PARTITION::VertexGi;
    return FORWARD_LIGHTING_PARTITION::Probe;
}

enum class SurfaceGpuSceneResourceFlags : uint32_t {
    None = 0,
    Mesh = 1u << 0,
    Material = 1u << 1,
    ClusterGeometry = 1u << 2,
    ClusterGeometryShaderVisible = 1u << 3,
    ClusterGeometrySurfaceRange = 1u << 4,
    ClusterGeometryLodRanges = 1u << 5,
};

struct SurfaceGpuSceneInstance {
    MATH::Mat4 world{};
    MATH::Mat4 normalMatrix{};
    MATH::Mat4 clusterWorld{};
    MATH::Mat4 clusterNormalMatrix{};
    MATH::Vec4 boundsCenterRadius{};

    uint32_t sourceRecordIndex = kInvalidRenderSurfaceIndex;
    uint32_t sourceSurfaceInstanceIndex = kInvalidRenderSurfaceIndex;
    uint32_t objectIdLow = 0;
    uint32_t objectIdHigh = 0;

    uint32_t meshIndex = kInvalidRenderSurfaceIndex;
    uint32_t primitiveIndex = kInvalidRenderSurfaceIndex;
    uint32_t sourceMaterialIndex = 0;
    uint32_t nodeIndex = kInvalidRenderSurfaceIndex;

    uint32_t flags = 0;
    uint32_t materialDataIndex = kInvalidRenderSurfaceIndex;
    uint32_t clusterRangeIndex = kInvalidRenderSurfaceIndex;
    uint32_t clusterRangeCount = 0;

    uint32_t meshResourceIndex = 0;
    uint32_t meshResourceGeneration = 0;
    uint32_t materialResourceIndex = 0;
    uint32_t materialResourceGeneration = 0;

    uint32_t clusterGeometryResourceIndex = 0;
    uint32_t clusterGeometryMetadataSrvDescriptorIndex = kInvalidRenderSurfaceIndex;
    uint32_t resourceFlags = 0;
    uint32_t geometryBackend = 0;

    uint32_t fxFlags = 0;
    uint32_t clusterGeometrySrvDescriptorIndex = kInvalidRenderSurfaceIndex;
    uint32_t clusterSurfaceIndex = kInvalidRenderSurfaceIndex;
    uint32_t clusterIndexCount = 0;

    uint32_t clusterLodRangeIndex = kInvalidRenderSurfaceIndex;
    uint32_t clusterLodRangeCount = 0;
    uint32_t clusterSelectedLodIndex = 0;
    uint32_t clusterLodFlags = 0;

    uint32_t jointPaletteOffsetBytes = 0;
    uint32_t jointPaletteMatrixCount = 0;
    uint32_t deformationFlags = 0;
    uint32_t lightmapTextureDescriptorIndex = 0xffffffffu;

    uint32_t materialProgramFlags = 0u;
    uint32_t postGroupMask = 0u;
    // Renderer-owned sparse feature payload。index 0 は全 feature buffer で
    // 必須の neutral sentinel とする。沙地/水面などが共有する engine 層の
    // 索引であり、surface 専用の状態は buffer 側が持つ。
    uint32_t surfaceFeatureDataIndex = 0u;
    uint32_t stylizedFeaturePadding1 = 0u;

    MATH::Vec4 lightmapUvScaleBias{1.0f, 1.0f, 0.0f, 0.0f};
    MATH::Vec4 fxUser[VFX::kMaterialFxUserCount]{};
    MATH::Vec4 shellSettings{}; // maxLayers, world thickness, LOD start/full pixels
};

static_assert(sizeof(SurfaceGpuSceneInstance) == 576u);
static_assert(offsetof(SurfaceGpuSceneInstance, surfaceFeatureDataIndex) == 408u);
static_assert(offsetof(SurfaceGpuSceneInstance, lightmapUvScaleBias) == 416u);
static_assert(offsetof(SurfaceGpuSceneInstance, fxUser) == 432u);
struct SurfaceGpuSceneMaterialSource {
    const ModelAsset* model = nullptr;
    const Material* materialOverride = nullptr;

    uint64_t objectLifetimeGeneration = 0u;
    uint64_t objectVersion = 0u;

    uint32_t localGpuSceneInstanceIndex = kInvalidRenderSurfaceIndex;
    uint32_t sourceRecordIndex = kInvalidRenderSurfaceIndex;
    uint32_t sourceSurfaceInstanceIndex = kInvalidRenderSurfaceIndex;
    uint32_t materialIndex = 0;
    uint64_t materialKey = 0;
    MaterialResourceHandle materialResource{};
    uint64_t materialRevision = 0;

    MATH::Mat4 world{};
    MATH::Mat4 normalMatrix{};
    bool receiveShadow = true;
    uint32_t materialProgramFlags = 0u;
    uint32_t postGroupMask = 0u;

    uint32_t fxFlags = 0;
    MATH::Vec4 fxUser[VFX::kMaterialFxUserCount]{};
};

struct SurfaceGpuSceneBuildStats {
    uint32_t commandCount = 0;
    uint32_t instanceCount = 0;
    uint32_t skippedInvalidCommandCount = 0;
    uint32_t skippedInvalidRecordCount = 0;
    uint32_t maxCommandInstanceCount = 0;
    uint32_t resourceBackedInstanceCount = 0;
    uint32_t missingResourceHandleInstanceCount = 0;
    uint32_t clusterResourceInstanceCount = 0;
    uint32_t clusterShaderVisibleInstanceCount = 0;
    uint32_t clusterSurfaceRangeInstanceCount = 0;
    uint32_t clusterMissingSurfaceRangeInstanceCount = 0;
};

} // namespace HIKARI::RENDER3D::RUNTIME

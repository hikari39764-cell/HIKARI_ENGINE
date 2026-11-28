#ifndef HIKARI_MATERIAL_PROGRAM_DATA_INCLUDED
#define HIKARI_MATERIAL_PROGRAM_DATA_INCLUDED

static const uint HIKARI_STANDARD_PBR_MATERIAL_PROGRAM = 0u;
static const uint HIKARI_MATERIAL_PROGRAM_PARAMETER_SLOTS = 186u;
static const uint HIKARI_MATERIAL_PROGRAM_RESOURCE_SLOTS = 32u;
static const uint HIKARI_MATERIAL_PROGRAM_PARAMETER_CAPACITY = 761856u;
static const uint HIKARI_MATERIAL_PROGRAM_RESOURCE_CAPACITY = 131072u;

// 材質の実例の印（C++ の GPU_MATERIAL_PROGRAM_FLAGS）。着色の類に依らず同じ意味。
static const uint HIKARI_PROGRAM_FLAG_ALPHA_MASK = 1u << 1u;
static const uint HIKARI_PROGRAM_FLAG_ALPHA_BLEND = 1u << 2u;
static const uint HIKARI_PROGRAM_FLAG_DOUBLE_SIDED = 1u << 3u;
static const uint HIKARI_PROGRAM_FLAG_USES_BLOCK = 1u << 15u;
// 着色の類が網格着色器の錨点（頭の中心など）を使う。錨点は引数の塊の槽 HIKARI_SHADING_ANCHOR_SLOT の xyz（模型の束縛
// 姿勢の空間）で、網格着色器が頂点の関節で蒙皮して画素へ渡す。
static const uint HIKARI_PROGRAM_FLAG_SHADING_ANCHOR = 1u << 16u;
static const uint HIKARI_PROGRAM_FLAG_AFTERIMAGE = 1u << 20u;
static const uint HIKARI_PROGRAM_FLAG_FEATURE_GEOMETRY_OUTLINE = 1u << 23u;
static const uint HIKARI_PROGRAM_FLAG_FEATURE_SCREEN_OUTLINE = 1u << 24u;
static const uint HIKARI_PROGRAM_FLAG_FEATURE_VISIBILITY_OVERLAY = 1u << 25u;
static const uint HIKARI_PROGRAM_FLAG_FEATURE_FACE_HAIR_SHADOW = 1u << 26u;
static const uint HIKARI_PROGRAM_FLAG_EDITOR_SELECTION_OUTLINE = 1u << 27u;
static const uint HIKARI_PROGRAM_FLAG_PREMULTIPLIED_ALPHA_INPUT = 1u << 31u;

// 前向の光の応答の類（C++ の GPU_MATERIAL_SHADING_CLASS）。
static const uint HIKARI_SHADING_CLASS_STANDARD = 0u;
static const uint HIKARI_SHADING_CLASS_STYLIZED = 1u;
static const uint HIKARI_SHADING_CLASS_MODULE = 2u;
static const uint HIKARI_SHADING_ANCHOR_SLOT = 36u;

// Stylized 類の shadingFeatures（C++ の STYLIZED_SHADING_FEATURES）。
static const uint HIKARI_STYLIZED_CORNEA_HIGHLIGHT = 1u << 4u;
static const uint HIKARI_STYLIZED_RAMP_DIFFUSE = 1u << 7u;
static const uint HIKARI_STYLIZED_MULTI_RAMP = 1u << 8u;
static const uint HIKARI_STYLIZED_SPECULAR_BAND = 1u << 9u;
static const uint HIKARI_STYLIZED_FRESNEL_RIM = 1u << 10u;
static const uint HIKARI_STYLIZED_MATCAP = 1u << 11u;
static const uint HIKARI_STYLIZED_ANISOTROPIC_HAIR = 1u << 12u;
static const uint HIKARI_STYLIZED_FACE_SDF = 1u << 13u;
static const uint HIKARI_STYLIZED_EYE_LIGHTING = 1u << 14u;
static const uint HIKARI_STYLIZED_SKIN = 1u << 17u;
static const uint HIKARI_STYLIZED_CLOTH = 1u << 21u;
static const uint HIKARI_STYLIZED_HYBRID = 1u << 22u;
static const uint HIKARI_STYLIZED_HAIR_CONTROL_MAP = 1u << 28u;
static const uint HIKARI_STYLIZED_EYE_CONTROL_MAP = 1u << 29u;
static const uint HIKARI_STYLIZED_HAIR_SHADOW = 1u << 30u;

static const uint HIKARI_PROGRAM_RESOURCE_RAMP0 = 0u;
static const uint HIKARI_PROGRAM_RESOURCE_RAMP1 = 1u;
static const uint HIKARI_PROGRAM_RESOURCE_MATCAP = 2u;
static const uint HIKARI_PROGRAM_RESOURCE_FACE_SDF = 3u;
static const uint HIKARI_PROGRAM_RESOURCE_MASK = 4u;
static const uint HIKARI_PROGRAM_RESOURCE_HAIR = 5u;
static const uint HIKARI_PROGRAM_RESOURCE_EYE = 6u;
static const uint HIKARI_PROGRAM_RESOURCE_DETAIL = 7u;
static const uint HIKARI_PROGRAM_RESOURCE_HAIR_SHADOW = 7u;
// Additional Ramp stack slots are appended so the established special
// resource indices above remain stable inside one engine build.
static const uint HIKARI_PROGRAM_RESOURCE_RAMP2 = 8u;
static const uint HIKARI_PROGRAM_RESOURCE_RAMP3 = 9u;

#include "Include/Render3D/HIKARI_MeshPassResources.hlsli"
#if defined(HIKARI_BINDLESS_MESH_PASS)
HIKARI_MESH_PASS_RESOURCE(StructuredBuffer<float4>, HikariMeshPassMaterialProgramParameters, materialProgramParameters)
HIKARI_MESH_PASS_RESOURCE(StructuredBuffer<uint>, HikariMeshPassMaterialProgramResources, materialProgramResources)
#define gMaterialProgramParameters HikariMeshPassMaterialProgramParameters()
#define gMaterialProgramResources HikariMeshPassMaterialProgramResources()
#else
StructuredBuffer<float4> gMaterialProgramParameters : register(t0, space6);
StructuredBuffer<uint> gMaterialProgramResources : register(t1, space6);
#endif

// Fixed field order shared by every material-program evaluator.
struct HikariMaterialSurfaceData
{
    float3 baseColor;
    float opacity;
    float3 normalWS;
    float3 geometricNormalWS;
    float metallic;
    float3 viewWS;
    float roughness;
    float3 specularColor;
    float specularFactor;
    float3 emissive;
    float occlusion;
};

// Fixed lobe order lets Hybrid blend direct diffuse/specular/indirect
// independently without changing the material PSO.
struct HikariMaterialLightingResponse
{
    float3 directDiffuse;
    float3 directSpecular;
    float3 indirect;
    float3 additive;
};

bool HikariMaterialUsesStandardPbrLighting(HikariMeshMaterialData materialData)
{
    // 類は C++ が決める（program 0 と、光の応答を変えない program は標準）。標準 PBR の遮蔽・高光・反射を共有する。
    return materialData.shadingClass == HIKARI_SHADING_CLASS_STANDARD;
}

// Stylized 類の位。他の類の材質は 0（類の位は類ごとに意味が違うので、類を確かめずに読まない）。
uint HikariStylizedFeatures(HikariMeshMaterialData materialData)
{
    return materialData.shadingClass == HIKARI_SHADING_CLASS_STYLIZED ? materialData.shadingFeatures : 0u;
}

float4 HikariResolveMaterialSourceColor(HikariMeshMaterialData materialData, float4 sourceColor)
{
    // 通常の色テクスチャと式の BaseColor に同じ入力表現を適用する。
    // Opacity は独立した被覆率。上書きされる前の入力 Alpha で RGB を戻す。
    if ((materialData.instanceFlags & HIKARI_PROGRAM_FLAG_PREMULTIPLIED_ALPHA_INPUT) != 0u)
        sourceColor.rgb = sourceColor.a > 1.0e-5f ? sourceColor.rgb / sourceColor.a : 0.0f.xxx;
    return sourceColor;
}

bool HikariMaterialProgramUsesBlock(HikariMeshMaterialData materialData)
{
    return materialData.materialProgramIndex !=
            HIKARI_STANDARD_PBR_MATERIAL_PROGRAM &&
        (materialData.instanceFlags & HIKARI_PROGRAM_FLAG_USES_BLOCK) != 0u;
}

float4 HikariLoadMaterialProgramParameter(
    HikariMeshMaterialData materialData,
    uint slot,
    float4 fallbackValue)
{
    // Program0 must return before any program-block index is formed or read.
    if (materialData.materialProgramIndex == HIKARI_STANDARD_PBR_MATERIAL_PROGRAM)
    {
        return fallbackValue;
    }
    if (!HikariMaterialProgramUsesBlock(materialData) ||
        slot >= materialData.parameterBlockCount ||
        slot >= HIKARI_MATERIAL_PROGRAM_PARAMETER_SLOTS ||
        materialData.parameterBlockOffset >= HIKARI_MATERIAL_PROGRAM_PARAMETER_CAPACITY)
    {
        return fallbackValue;
    }
    const uint absoluteIndex = materialData.parameterBlockOffset + slot;
    if (absoluteIndex >= HIKARI_MATERIAL_PROGRAM_PARAMETER_CAPACITY)
    {
        return fallbackValue;
    }
    return gMaterialProgramParameters[absoluteIndex];
}

uint HikariLoadMaterialProgramResource(
    HikariMeshMaterialData materialData,
    uint slot)
{
    if (materialData.materialProgramIndex == HIKARI_STANDARD_PBR_MATERIAL_PROGRAM)
    {
        return HIKARI_INVALID_TEXTURE_DESCRIPTOR_INDEX;
    }
    if (!HikariMaterialProgramUsesBlock(materialData) ||
        slot >= HIKARI_MATERIAL_PROGRAM_RESOURCE_SLOTS ||
        materialData.resourceTableOffset >= HIKARI_MATERIAL_PROGRAM_RESOURCE_CAPACITY)
    {
        return HIKARI_INVALID_TEXTURE_DESCRIPTOR_INDEX;
    }
    const uint absoluteIndex = materialData.resourceTableOffset + slot;
    if (absoluteIndex >= HIKARI_MATERIAL_PROGRAM_RESOURCE_CAPACITY)
    {
        return HIKARI_INVALID_TEXTURE_DESCRIPTOR_INDEX;
    }
    const uint descriptorIndex = gMaterialProgramResources[absoluteIndex];
    return descriptorIndex < HIKARI_MATERIAL_TEXTURE_POOL_COUNT
        ? descriptorIndex
        : HIKARI_INVALID_TEXTURE_DESCRIPTOR_INDEX;
}

// 網格着色器の錨点（材質が使わなければ原点）。網目の群で一度だけ読む。
float3 HikariLoadShadingAnchor(HikariMeshMaterialData materialData)
{
    if ((materialData.instanceFlags & HIKARI_PROGRAM_FLAG_SHADING_ANCHOR) == 0u)
        return 0.0f.xxx;
    return HikariLoadMaterialProgramParameter(materialData, HIKARI_SHADING_ANCHOR_SLOT, 0.0f.xxxx).xyz;
}

#if defined(HIKARI_MATERIAL_TEXTURE_POOL_SAMPLING)
float4 HikariSampleMaterialProgramTexture(
    HikariMeshMaterialData materialData,
    uint resourceSlot,
    SamplerState samplerState,
    float2 uv,
    float4 fallbackValue)
{
    return HikariSampleMaterialTexture(
        HikariLoadMaterialProgramResource(materialData, resourceSlot),
        samplerState,
        uv,
        fallbackValue);
}
#endif

#endif

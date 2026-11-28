#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "Core/Math/HIKARI_Math3D.h"

namespace HIKARI::RENDER3D::MATERIAL {

constexpr uint32_t kInvalidGpuMaterialIndex = 0xffffffffu;
constexpr uint32_t kInvalidTextureDescriptorIndex = 0xffffffffu;
constexpr uint32_t kDefaultGpuMaterialCapacity = 4096u;
// 応答ノードの固定パラメータ（0〜37、30〜37 は角色卡通）。式のプログラムはこの後ろから。
constexpr uint32_t kGpuMaterialProgramResponseSlotCount = 38u;
constexpr uint32_t kGpuMaterialProgramParameterSlotCount = 186u;
constexpr uint32_t kGpuMaterialProgramResourceSlotCount = 32u;
constexpr uint32_t kGpuMaterialProgramParameterCapacity =
    kDefaultGpuMaterialCapacity * kGpuMaterialProgramParameterSlotCount;
constexpr uint32_t kGpuMaterialProgramResourceCapacity =
    kDefaultGpuMaterialCapacity * kGpuMaterialProgramResourceSlotCount;

using GpuMaterialProgramParameterBlock = std::array<MATH::Vec4, kGpuMaterialProgramParameterSlotCount>;
using GpuMaterialProgramResourceBlock = std::array<uint32_t, kGpuMaterialProgramResourceSlotCount>;

// 材質の実例の印。着色の類に依らず同じ意味（描画状態・画面空間の役割・描画機能の要求・実行時の印）。
// 空いている位は空けたまま：位置は類を分ける前の印の字と同じにして、HLSL の定数を変えない。
namespace GPU_MATERIAL_PROGRAM_FLAGS {
inline constexpr uint32_t AlphaMask = 1u << 1u;
inline constexpr uint32_t AlphaBlend = 1u << 2u;
inline constexpr uint32_t DoubleSided = 1u << 3u;
inline constexpr uint32_t UsesProgramBlock = 1u << 15u;
// 着色の類が網格着色器の錨点（頭の中心など）を使う。錨点は引数の塊の槽 36 の xyz（模型の
// 束縛姿勢の空間）で、網格着色器が頂点の関節で蒙皮して画素へ渡す（HIKARI/ShadingClass.hlsli の HikariShadingAnchor）。
inline constexpr uint32_t ShadingAnchor = 1u << 16u;
// 環境の拡散光を頂点ごとに読む（前向きは光の分割の VertexGi の PSO が描く）。C++ だけが読む。
inline constexpr uint32_t VertexAmbient = 1u << 17u;
// 画面空間の役割（後処理の顔に落ちる髪の影が読む）。
inline constexpr uint32_t RoleFace = 1u << 18u;
inline constexpr uint32_t RoleHair = 1u << 19u;
// Runtime-only frozen silhouette; emissive RGB/A carry tint and fade.
inline constexpr uint32_t Afterimage = 1u << 20u;
inline constexpr uint32_t RenderFeatureGeometryOutline = 1u << 23u;
inline constexpr uint32_t RenderFeatureScreenOutline = 1u << 24u;
inline constexpr uint32_t RenderFeatureVisibilityOverlay = 1u << 25u;
inline constexpr uint32_t RenderFeatureFaceHairShadow = 1u << 26u;
// Editor-only transient preview flag. Never serialized by Material assets.
inline constexpr uint32_t EditorSelectionOutline = 1u << 27u;
inline constexpr uint32_t PremultipliedAlphaInput = 1u << 31u;
} // namespace GPU_MATERIAL_PROGRAM_FLAGS

// 前向の光の応答の類（材質ごとに一つ）。PS は類で応答を選ぶ。shadingFeatures の位の意味は類ごとに決まる。
namespace GPU_MATERIAL_SHADING_CLASS {
// 標準 PBR（RenderStyle の Cel を含む）。program 0 と、光の応答を変えない program（式・描線だけ）。
inline constexpr uint32_t Standard = 0u;
// 引擎の風格化の応答（Ramp・SDF・目・髪など）。
inline constexpr uint32_t Stylized = 1u;
// 模块の着色の類（HIKARI/ShadingClass.hlsli で書いた応答。前向きは MODULE の分割の PSO が描く）。今は角色卡通で、
// 引擎が烹饪した替身（Render3D_CharacterToonShadingClass.hlsl）を使う。
inline constexpr uint32_t Module = 2u;
} // namespace GPU_MATERIAL_SHADING_CLASS

// Stylized 類の shadingFeatures。位置は類を分ける前の印の字と同じ（HLSL の HIKARI_STYLIZED_* と揃える）。
namespace STYLIZED_SHADING_FEATURES {
inline constexpr uint32_t CorneaHighlight = 1u << 4u;
inline constexpr uint32_t RampDiffuse = 1u << 7u;
inline constexpr uint32_t MultiRampDiffuse = 1u << 8u;
inline constexpr uint32_t SpecularBand = 1u << 9u;
inline constexpr uint32_t FresnelRim = 1u << 10u;
inline constexpr uint32_t MatCap = 1u << 11u;
inline constexpr uint32_t AnisotropicHair = 1u << 12u;
inline constexpr uint32_t FaceSdf = 1u << 13u;
inline constexpr uint32_t EyeLighting = 1u << 14u;
inline constexpr uint32_t Skin = 1u << 17u;
inline constexpr uint32_t Cloth = 1u << 21u;
inline constexpr uint32_t Hybrid = 1u << 22u;
inline constexpr uint32_t HairControlMap = 1u << 28u;
inline constexpr uint32_t EyeControlMap = 1u << 29u;
inline constexpr uint32_t HairShadow = 1u << 30u;
// 光の応答を変える位（どれかが立てば Stylized 類）。制御図は応答の入力なので含めない。
inline constexpr uint32_t Response = CorneaHighlight | RampDiffuse | MultiRampDiffuse | SpecularBand | FresnelRim |
                                     MatCap | AnisotropicHair | FaceSdf | EyeLighting | Skin | Cloth | Hybrid |
                                     HairShadow;
} // namespace STYLIZED_SHADING_FEATURES

// 角色卡通の類（GPU_MATERIAL_SHADING_CLASS::Module）の shadingFeatures。類の原文の TOON_FEATURE_* と揃える。
namespace CHARACTER_TOON_SHADING_FEATURES {
// 材質の FresnelRim 節点（槽 6・7 と遮罩の b の縁の光）。
inline constexpr uint32_t FresnelRim = 1u << 0u;
} // namespace CHARACTER_TOON_SHADING_FEATURES

// 材質 program が GPU の材質データへ書く印の組。
struct GpuMaterialProgramFlags {
    uint32_t instance = 0u; // GPU_MATERIAL_PROGRAM_FLAGS
    uint32_t shadingClass = GPU_MATERIAL_SHADING_CLASS::Standard;
    uint32_t shadingFeatures = 0u; // 類ごとの位（Stylized は STYLIZED_SHADING_FEATURES）

    friend bool operator==(const GpuMaterialProgramFlags& lhs, const GpuMaterialProgramFlags& rhs) = default;
};

struct GpuMaterialProgramBinding {
    uint32_t materialProgramIndex = 0u;
    uint32_t parameterBlockOffset = 0u;
    uint32_t resourceTableOffset = 0u;
    uint32_t parameterBlockCount = 0u;
    GpuMaterialProgramFlags flags{};

    friend bool operator==(const GpuMaterialProgramBinding& lhs, const GpuMaterialProgramBinding& rhs) = default;
};

static_assert(sizeof(GpuMaterialProgramBinding) == 7u * sizeof(uint32_t));

struct GpuMaterialUploadRange {
    uint32_t firstSlot = 0u;
    uint32_t slotCount = 0u;
};

// StructuredBuffer layout shared by every material-consuming render pass.
struct GpuMaterialData {
    MATH::Vec4 baseColor{};
    MATH::Vec4 emissiveFactor{};
    MATH::Vec4 pbrParams{};      // x: metallic, y: roughness, z: occlusion, w: alpha cutoff
    MATH::Vec4 specularParams{}; // xyz: specular color factor, w: specular factor
    uint32_t materialFlags = 0;
    uint32_t hasBaseColorTexture = 0;
    uint32_t hasNormalTexture = 0;
    uint32_t hasEmissiveTexture = 0;
    uint32_t hasMetallicRoughnessTexture = 0;
    uint32_t hasOcclusionTexture = 0;
    uint32_t hasSpecularTexture = 0;
    uint32_t hasSpecularColorTexture = 0;
    float normalScale = 1.0f;
    uint32_t materialProgramIndex = 0u;
    uint32_t parameterBlockOffset = 0u;
    uint32_t resourceTableOffset = 0u;
    int32_t baseColorTextureHandle = -1;
    int32_t normalTextureHandle = -1;
    int32_t emissiveTextureHandle = -1;
    int32_t metallicRoughnessTextureHandle = -1;
    int32_t occlusionTextureHandle = -1;
    int32_t specularTextureHandle = -1;
    int32_t specularColorTextureHandle = -1;
    uint32_t baseColorTextureDescriptorIndex = kInvalidTextureDescriptorIndex;
    uint32_t normalTextureDescriptorIndex = kInvalidTextureDescriptorIndex;
    uint32_t emissiveTextureDescriptorIndex = kInvalidTextureDescriptorIndex;
    uint32_t metallicRoughnessTextureDescriptorIndex = kInvalidTextureDescriptorIndex;
    uint32_t occlusionTextureDescriptorIndex = kInvalidTextureDescriptorIndex;
    uint32_t specularTextureDescriptorIndex = kInvalidTextureDescriptorIndex;
    uint32_t specularColorTextureDescriptorIndex = kInvalidTextureDescriptorIndex;
    uint32_t parameterBlockCount = 0u;
    uint32_t instanceFlags = 0u;
    MATH::Vec4 baseColorUvTransform{1.0f, 1.0f, 0.0f, 0.0f};
    MATH::Vec4 normalUvTransform{1.0f, 1.0f, 0.0f, 0.0f};
    MATH::Vec4 emissiveUvTransform{1.0f, 1.0f, 0.0f, 0.0f};
    MATH::Vec4 metallicRoughnessUvTransform{1.0f, 1.0f, 0.0f, 0.0f};
    MATH::Vec4 occlusionUvTransform{1.0f, 1.0f, 0.0f, 0.0f};
    MATH::Vec4 specularUvTransform{1.0f, 1.0f, 0.0f, 0.0f};
    MATH::Vec4 specularColorUvTransform{1.0f, 1.0f, 0.0f, 0.0f};
    MATH::Vec4 uvRotation0{0, 0, 0, 0}; // x: baseColor, y: normal, z: emissive, w: metallicRoughness
    MATH::Vec4 uvRotation1{0, 0, 0, 0}; // x: occlusion, y: specular, z: specularColor
    uint32_t uvSet0[4]{};               // x: baseColor, y: normal, z: emissive, w: metallicRoughness
    uint32_t uvSet1[4]{};               // x: occlusion, y: specular, z: specularColor
    // 筆触の殻（Painterly Shell）。描画パスは MATERIAL_FEATURES::PainterlyShell が立つ材質だけで読む。
    uint32_t strokeMaskTextureDescriptorIndex = kInvalidTextureDescriptorIndex;
    uint32_t strokeNormalTextureDescriptorIndex = kInvalidTextureDescriptorIndex;
    // 前向の光の応答の類と、その類の位（GPU_MATERIAL_SHADING_CLASS / GpuMaterialProgramFlags）。
    uint32_t shadingClass = GPU_MATERIAL_SHADING_CLASS::Standard;
    uint32_t shadingFeatures = 0u;
    MATH::Vec4 shellStroke0{1.0f, 0.0f, 0.0f, 0.0f}; // x: 繰り返し, y: 回転, z: 色差, w: 筆触法線の強さ
    MATH::Vec4 shellStroke1{1.5f, 0.0f, 0.0f, 0.0f}; // x: 輪郭の冪, y: 被覆率, z: 層数, w: 厚み
    // 表面の層：x クリアコート, y クリアコートの粗さ, z 透過, w 屈折率。
    MATH::Vec4 surfaceLayers{0.0f, 0.1f, 0.0f, 1.5f};
    MATH::Vec4 subsurface{0.0f, 0.02f, 0.0f, 0.0f}; // x 次表面散乱の強さ, y 散乱半径 [m]
};

static_assert(sizeof(GpuMaterialData) == 432u);
static_assert(offsetof(GpuMaterialData, surfaceLayers) == 400u);
static_assert(offsetof(GpuMaterialData, subsurface) == 416u);
static_assert(offsetof(GpuMaterialData, strokeMaskTextureDescriptorIndex) == 352u);
static_assert(offsetof(GpuMaterialData, shellStroke0) == 368u);
static_assert(offsetof(GpuMaterialData, materialProgramIndex) == 100u);
static_assert(offsetof(GpuMaterialData, parameterBlockOffset) == 104u);
static_assert(offsetof(GpuMaterialData, resourceTableOffset) == 108u);
static_assert(offsetof(GpuMaterialData, parameterBlockCount) == 168u);
static_assert(offsetof(GpuMaterialData, instanceFlags) == 172u);
static_assert(offsetof(GpuMaterialData, shadingClass) == 360u);
static_assert(offsetof(GpuMaterialData, shadingFeatures) == 364u);

} // namespace HIKARI::RENDER3D::MATERIAL

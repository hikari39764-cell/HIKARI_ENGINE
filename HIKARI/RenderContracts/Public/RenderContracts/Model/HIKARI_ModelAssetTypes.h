#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "Core/Math/HIKARI_Math3D.h"
#include "Core/Math/HIKARI_Transform3D.h"

namespace HIKARI {

enum class VertexLayoutKind {
    StaticPNTT,
    SkinnedPNTTJW,
};

enum class AlphaMode {
    Opaque,
    Mask,
    Blend,
};

struct Bounds {
    MATH::Vec3 min{0.0f, 0.0f, 0.0f};
    MATH::Vec3 max{0.0f, 0.0f, 0.0f};

    bool operator==(const Bounds&) const = default;
};

struct TextureAsset3D {
    std::string name;
    std::string sourcePath;
    std::string resolvedPath;
};

// 模型の中に入った画像（GLB/VRM の bufferView、data URI）。textures と同じ番号で並び、取り込みの間だけ持つ。
// 取り込み器が HTEX へ焼いて texture.sourcePath を向け直す。HMODEL へは書かない。
struct EmbeddedTextureSource {
    std::vector<uint8_t> bytes;
    std::string mimeType;
};

struct TextureSlot {
    int textureIndex = -1;
    int texCoord = 0;
    MATH::Vec2 uvScale{1.0f, 1.0f};
    MATH::Vec2 uvOffset{0.0f, 0.0f};
    float uvRotation = 0.0f;
    float scale = 1.0f;
    float strength = 1.0f;
};

struct MaterialSlotId {
    uint64_t value = 0u;

    bool IsValid() const noexcept { return value != 0u; }

    friend bool operator==(const MaterialSlotId&, const MaterialSlotId&) = default;
};

// 取り込みの拡張（モジュール）が材質に付けた漫反射の応答。node は材質節点の安定名（例 CharacterToon）、parameters は
// その節点の引数（ID と値）。空なら標準 PBR のまま。実行時は取り込んだ係数の標準 PBR の図にこの節点を足した材質で描く
// （貼り図は模型から継承し、両面は材質の doubleSided のまま）。
struct MaterialResponse {
    std::string node{};
    std::vector<std::pair<std::string, MATH::Vec4>> parameters{};

    bool Empty() const noexcept { return node.empty(); }
};

struct MaterialAsset {
    std::string name;
    MaterialSlotId slotId{};
    MATH::Vec4 baseColorFactor{1, 1, 1, 1};
    float metallicFactor = 0.0f;
    float roughnessFactor = 1.0f;
    float specularFactor = 1.0f;
    MATH::Vec3 specularColorFactor{1.0f, 1.0f, 1.0f};
    MATH::Vec3 emissiveFactor{0, 0, 0};
    float emissiveStrength = 1.0f;
    TextureSlot baseColorTexture;
    TextureSlot normalTexture;
    TextureSlot metallicRoughnessTexture;
    TextureSlot occlusionTexture;
    TextureSlot emissiveTexture;
    TextureSlot specularTexture;
    TextureSlot specularColorTexture;
    AlphaMode alphaMode = AlphaMode::Opaque;
    float alphaCutoff = 0.5f;
    bool doubleSided = false;
    std::string shaderProfileId = "PBR";
    std::string defaultMaterialFxProfileId;
    uint32_t featureBits = 0;
    MaterialResponse response{};
};

struct MaterialImportSourceSlots {
    TextureSlot metalnessTexture{};
    TextureSlot roughnessTexture{};
    TextureSlot glossinessTexture{};
    TextureSlot heightTexture{};
};

struct Vertex3D {
    MATH::Vec3 position{};
    MATH::Vec3 normal{};
    MATH::Vec4 tangent{};
    MATH::Vec2 uv0{};
    MATH::Vec2 uv1{};
    MATH::Vec4 color0{1, 1, 1, 1};
};

struct SkinnedVertex3D {
    MATH::Vec3 position{};
    MATH::Vec3 normal{};
    MATH::Vec4 tangent{};
    MATH::Vec2 uv0{};
    MATH::Vec2 uv1{};
    MATH::Vec4 color0{1, 1, 1, 1};
    uint16_t joints[4]{};
    float weights[4]{};
};

struct LightmapUvLayoutMetadata {
    uint32_t referenceWidth = 0u;
    uint32_t referenceHeight = 0u;
    uint32_t chartPadding = 0u;

    bool HasGeneratedLayout() const noexcept {
        return referenceWidth > 0u && referenceHeight > 0u && chartPadding > 0u;
    }
};

// 形態目標（glTF の morph target）1 つ分の基本形からの差分。動く頂点だけを番号の昇順で疎に持ち、3 つの列は同じ長さ。
// 法線の差分は glTF の定義どおり正規化前の法線に足す量（目標に NORMAL が無ければ 0）。
struct MorphTargetDeltas {
    std::vector<uint32_t> vertexIndices;
    std::vector<MATH::Vec3> positionDeltas;
    std::vector<MATH::Vec3> normalDeltas;
};

struct MeshPrimitive {
    std::string name;
    VertexLayoutKind layout = VertexLayoutKind::StaticPNTT;
    std::vector<Vertex3D> staticVertices;
    std::vector<SkinnedVertex3D> skinnedVertices;
    std::vector<uint32_t> indices;
    uint32_t materialIndex = 0;
    Bounds bounds{};
    // 空でなければ網格の morphTargetNames と同じ数・同じ順。頂点番号は上の頂点列を指すので、頂点を並べ替える・増やす
    // 処理（光照贴图 UV の展開、簇几何の細分と LOD）は形態目標を持つ図元を通さない。
    std::vector<MorphTargetDeltas> morphTargets;
    bool hasLightmapUv = false;
    LightmapUvLayoutMetadata lightmapUvLayout{};
};

// 表情が他の表情の組（瞬き・視線・口）をどう抑えるか（VRM 1.0 の overrideBlink / overrideLookAt / overrideMouth）。
enum class ExpressionOverrideMode : uint8_t {
    None,
    Block,
    Blend,
};

struct ExpressionMorphBind {
    uint32_t meshIndex = 0u;
    uint32_t targetIndex = 0u;
    float weight = 1.0f;
};

// 表情（VRM 1.0 の expression）。名前は VRM の preset 名（happy、blink、aa…）か作者の custom 名で、形態目標の組で表す。
struct ModelExpression {
    std::string name;
    bool isBinary = false;
    ExpressionOverrideMode overrideBlink = ExpressionOverrideMode::None;
    ExpressionOverrideMode overrideLookAt = ExpressionOverrideMode::None;
    ExpressionOverrideMode overrideMouth = ExpressionOverrideMode::None;
    std::vector<ExpressionMorphBind> morphTargetBinds;
};

struct ModelImportDiagnostics {
    std::string sourceFormat;
    uint32_t objectCount = 0;
    uint32_t groupCount = 0;
    uint32_t triangulatedPolygonCount = 0;
    uint32_t missingNormalGeneratedCount = 0;
    uint32_t missingTangentGeneratedCount = 0;
    uint32_t unresolvedTextureCount = 0;
    uint32_t clusteredStaticPrimitiveCount = 0;
    uint32_t fallbackPrimitiveCount = 0;
    uint32_t skippedMorphPrimitiveCount = 0;
    uint32_t unsupportedPrimitiveModeCount = 0;
    uint32_t unsupportedFeatureCount = 0;
    uint32_t lightmapUvAuthoredValidCount = 0;
    uint32_t lightmapUvMissingCount = 0;
    uint32_t lightmapUvInvalidCount = 0;
    uint32_t lightmapUvGeneratedCount = 0;
    uint32_t lightmapUvGenerationFailedCount = 0;
    std::vector<std::string> unsupportedExtensions{};
    std::vector<std::string> messages{};
};

struct MeshAsset {
    std::string name;
    std::vector<MeshPrimitive> primitives;
    Bounds bounds{};
    // 形態目標は網格単位で番号が揃う（glTF の mesh.weights と extras.targetNames）。重みは描画の初期値。
    std::vector<std::string> morphTargetNames;
    std::vector<float> morphDefaultWeights;
};

struct ModelNode {
    std::string name;
    int parent = -1;
    std::vector<int> children;
    Transform3D localTransform;
    bool hasLocalMatrix = false;
    MATH::Mat4 localMatrix;
    MATH::Mat4 globalBindMatrix;
    int meshIndex = -1;
    int skinIndex = -1;
};

} // namespace HIKARI

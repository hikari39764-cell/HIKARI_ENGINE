#pragma once

#include <span>
#include <string_view>

#include "Assets/Vfx/HIKARI_VfxAssetData.h"

// 描画形状ごとの約定（どの欄を読むか・UV の走り・向き・大きさ）。HLSL の HIKARI_ParticleGeometry.hlsli と
// HIKARI_ParticlePrimitive.hlsli から読み取った事実を一か所に置き、能力一覧がここを読む。形状の挙動を変えたらここも直す。
namespace HIKARI::VFX {

struct VfxRenderShapeContract {
    VfxRenderShapeType type = VfxRenderShapeType::Sprite;
    // modules.renderShape の欄のうち、この形状が読むもの（コンマ区切り）。全形状に共通の UV 欄は含めない。
    std::string_view fields{};
    // 層の scale（modules.scale.value と emitterTransform）が大きさにどう効くか。
    std::string_view size{};
    // 形状 UV の U / V が何に沿って 0 から 1 へ走るか（uvMode・タイル・回転を掛ける前）。
    std::string_view uvU{};
    std::string_view uvV{};
    // 形状が向く面・軸と、地面に置く方法。
    std::string_view orientation{};
    std::string_view notes{};
};

// 全形状が読む UV の欄（modules.renderShape）。ParticleApplyUvContract の順で、軸交換、WorldLength の U、タイル、回転。
inline constexpr std::string_view kVfxRenderShapeUvFields =
    "uvMode,uvTileLength,uvTilingU,uvTilingV,uvRotationDegrees,uvSwapAxes";
inline constexpr std::string_view kVfxRenderShapeUvOrder =
    "uvSwapAxes swaps U and V first; WorldLength then scales U to metres / uvTileLength; uvTilingU/V multiply; "
    "uvRotationDegrees finally rotates around (0.5, 0.5).";

inline constexpr VfxRenderShapeContract kVfxRenderShapeContracts[]{
    {VfxRenderShapeType::Sprite, "billboardMode,billboardAxis",
     "scale.x = width and scale.y = height in metres; scale.z is unused.",
     "0 at the left edge to 1 at the right edge (along the right axis).",
     "0 at the top edge to 1 at the bottom edge (against the up axis).",
     "A flat quad in the right/up plane. Camera-facing billboard modes keep it facing the camera; with billboardMode "
     "Fixed it uses the layer rotation (right = local +X, up = local +Y, the front faces local -Z).",
     "renderCommon.flipbookColumns/Rows/FrameCount/FramesPerSecond animate the texture frame by frame."},
    {VfxRenderShapeType::Ribbon,
     "billboardMode,billboardAxis,ribbonSegmentCount,ribbonWidth,taperStart,taperEnd,bendAmount,twistDegrees",
     "scale.x = length in metres along local +X, centred on the origin; width = ribbonWidth x scale.y in metres; "
     "scale.z is unused.",
     "0 at the -X end of the strip to 1 at the +X end (along its length).",
     "0 on one long edge to 1 on the other (across the width).",
     "A strip along local +X. With billboardMode Fixed it lies in the local XY plane (width along local Y); with "
     "CylindricalBillboard and billboardAxis LocalX the length stays on the layer's X axis and the width turns toward "
     "the camera, so beams stay readable from the side.",
     "taperStart/taperEnd multiply the width at the -X and +X ends; bendAmount bends the centre line sideways in "
     "proportion to the length; twistDegrees rotates the cross-section over the length; ribbonSegmentCount is 2..64."},
    {VfxRenderShapeType::Ring,
     "billboardMode,ringInnerRadius,ringOuterRadius,ringSegmentCount,ringStartAngleDegrees,ringEndAngleDegrees,"
     "taperStart,taperEnd",
     "Both radii are multiplied by scale.x (along local X) and scale.y (along local Y), so with outer radius 1 a scale "
     "of [r, r, 1] gives a circle of radius r metres; scale.z is unused.",
     "0 at ringStartAngleDegrees to 1 at ringEndAngleDegrees (along the arc).",
     "0 on the inner edge to 1 on the outer edge (across the band).",
     "The ring lies in the local XY plane when billboardMode is Fixed: angle 0 points along local +X and angles "
     "increase counter-clockwise toward local +Y. Camera-facing modes turn it toward the camera instead. To lay it on "
     "the ground use billboardMode Fixed and rotate the layer 90 degrees about X (the built-in ground rings use "
     "emitterTransform.rotationEulerDegrees [-90, 0, 0] and raise it about 0.03 m to avoid z-fighting).",
     "taperStart/taperEnd multiply the band width at the start and end of the arc; ringInnerRadius must not exceed "
     "ringOuterRadius; a full circle is end - start = 360; ringSegmentCount is 3..64. Both radii can be animated with "
     "parameter tracks."},
    {VfxRenderShapeType::MeshBox, "taperStart,taperEnd,bendAmount,twistDegrees",
     "A cube of edge 1 centred on the origin, scaled by scale.x, scale.y and scale.z in metres.",
     "0..1 across each face along its horizontal tangent.", "0 at the top of each face to 1 at its bottom.",
     "Follows the layer rotation (billboardMode is ignored).",
     "taperStart is the width multiplier at the -Y end and taperEnd at the +Y end; bend and twist act along local "
     "Y."},
    {VfxRenderShapeType::MeshSphere, "ringSegmentCount",
     "A sphere of diameter 1 scaled by scale.x, scale.y and scale.z in metres.", "0..1 around the Y axis (longitude).",
     "0 at the +Y pole to 1 at the -Y pole.",
     "Poles on local +Y and -Y; follows the layer rotation (billboardMode is ignored).",
     "ringSegmentCount sets the subdivision (clamped to 8..16 on the GPU)."},
    {VfxRenderShapeType::MeshCylinder,
     "ringSegmentCount,cylinderTopRadius,cylinderBottomRadius,taperStart,taperEnd,bendAmount,twistDegrees",
     "Height 1 along Y (from -0.5 to +0.5) scaled by scale.y; the radii are in unit space (0.5 = diameter 1) scaled by "
     "scale.x and scale.z.",
     "0..1 around the Y axis.", "0 at the top (+Y) to 1 at the bottom (-Y).",
     "Axis along local +Y, an open tube without caps; follows the layer rotation (billboardMode is ignored). To "
     "point it along a direction, rotate the layer so +Y points there.",
     "cylinderTopRadius is the +Y end and cylinderBottomRadius the -Y end; taperStart applies at the -Y end and "
     "taperEnd at the +Y end; ringSegmentCount is clamped to 8..32."},
    {VfxRenderShapeType::MeshCone, "ringSegmentCount,coneBaseRadius,taperStart,taperEnd,bendAmount,twistDegrees",
     "Height 1 along Y scaled by scale.y; coneBaseRadius is in unit space (0.5 = diameter 1) scaled by scale.x and "
     "scale.z.",
     "0..1 around the Y axis.", "0 at the apex (+Y) to 1 at the base (-Y).",
     "Base at local -Y, apex at local +Y, open at the base; follows the layer rotation (billboardMode is ignored).",
     "ringSegmentCount is clamped to 8..32."},
    {VfxRenderShapeType::MeshHemisphere, "ringSegmentCount",
     "The upper (+Y) half of a sphere of diameter 1, scaled by scale.x, scale.y and scale.z in metres.",
     "0..1 around the Y axis.", "0 at the top pole to 1 at the open base rim.",
     "Dome toward local +Y, open at the bottom; follows the layer rotation (billboardMode is ignored).",
     "ringSegmentCount sets the subdivision (clamped to 8..16 on the GPU)."},
    {VfxRenderShapeType::CrossPlane, "taperStart,taperEnd,bendAmount,twistDegrees",
     "Two quads of edge 1: one in the local XY plane (width scale.x, height scale.y) and one in the local ZY plane "
     "(width scale.z, height scale.y), in metres.",
     "0..1 from left to right on each quad.", "0 at the top to 1 at the bottom of each quad.",
     "Two crossing upright planes along local Y (grass, flames, light shafts); follows the layer rotation "
     "(billboardMode is ignored).",
     "taperStart/taperEnd narrow the planes at the -Y and +Y ends."},
    {VfxRenderShapeType::MeshTorus, "ringSegmentCount,torusMajorRadius,torusMinorRadius",
     "Radii are in unit space (like a diameter-1 shape) scaled by scale.x, scale.y and scale.z in metres.",
     "0..1 around the main circle.", "0..1 around the tube cross-section.",
     "Lies in the local XZ plane with its axis along local +Y; follows the layer rotation (billboardMode is ignored).",
     "torusMajorRadius is the distance from the axis to the tube centre and torusMinorRadius the tube radius; "
     "ringSegmentCount drives the subdivision (halved and clamped to 8..16 on the GPU)."},
    {VfxRenderShapeType::MeshCapsule, "ringSegmentCount,capsuleRadius",
     "Total height 1 along Y scaled by scale.y; capsuleRadius (clamped to 0.01..0.5 on the GPU) is in unit space "
     "scaled by scale.x and scale.z.",
     "0..1 around the Y axis.", "0 at the bottom (-Y) to 1 at the top (+Y).",
     "A cylinder closed by hemispheres, axis along local +Y; follows the layer rotation (billboardMode is ignored).",
     "ringSegmentCount drives the subdivision (halved and clamped to 8..12 on the GPU)."},
};
inline std::span<const VfxRenderShapeContract> GetVfxRenderShapeContracts() noexcept {
    return kVfxRenderShapeContracts;
}

// 網格出力（meshOutput）の約定。renderShape.type ではなく meshOutput.enabled で選ばれ、描画形状は Model になる。
// HLSL の HIKARI_ParticleModelGeometry.hlsli（ParticleModelAS / ParticleModelMS）から読み取った事実。
struct VfxModelOutputContract {
    // 層のどの欄で選ぶか（emitters[] からの相対、コンマ区切り）。
    std::string_view fields{};
    std::string_view size{};
    std::string_view uv{};
    std::string_view orientation{};
    std::string_view notes{};
};

inline constexpr VfxModelOutputContract kVfxModelOutputContract{
    "meshOutput.enabled,meshOutput.meshAssetGuid",
    "The model is drawn at its imported size in metres, multiplied per axis by the layer or particle scale "
    "(scale.x, scale.y, scale.z); the anchor offsets the pivot in model units before scaling.",
    "U and V are the model's first UV set; the renderShape UV fields (uvTilingU/V, uvRotationDegrees, uvSwapAxes) are "
    "applied on top, and WorldLength treats the model's U range 0..1 as scale.x metres.",
    "Model axes follow the layer or particle rotation (billboardMode and the renderShape type are ignored); the model's "
    "local origin is the pivot.",
    "Works on Shape and Particles layers. Layer colour and opacity curves, the effect stack, Alpha/Additive/Distortion "
    "blending, depth modes, flipbooks and adjustment/group compositions all apply exactly as for procedural shapes. "
    "Only the most detailed LOD is drawn, at most 1024 clusters per model; Trail history is not allowed (Afterimage "
    "draws the model at each pose). The model is a dependency of the effect, so packaged games include it."};

} // namespace HIKARI::VFX

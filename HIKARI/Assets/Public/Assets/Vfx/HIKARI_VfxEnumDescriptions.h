#pragma once

#include <iterator>
#include <string_view>

#include "Assets/Vfx/HIKARI_VfxEnumNames.h"

// HIKARI_VfxEnumNames.h の各表と同じ並びの英語一文の説明。個数は static_assert で表と揃える。
// 能力一覧（DescribeVfxCapabilities）が名前と説明をここから読む。説明を足す場所はここだけ。
namespace HIKARI::VFX {

inline constexpr std::string_view kVfxLayerKindDescriptions[]{
    "A single procedural shape (sprite, ribbon, ring or mesh primitive) driven by the layer's own position, rotation, "
    "scale and colour curves; no particle simulation.",
    "A GPU particle emitter: spawn rate or bursts, an emission shape, forces and per-particle lifetime curves.",
    "A container without geometry: its transform, tint and matte apply to the child layers whose parentEmitterId "
    "names it.",
    "Applies its effect stack to the layers below it in the same group (grading, distortion, stylising); it draws no "
    "geometry itself and supports only the effects marked adjustment-capable.",
    "A volumetric fluid domain: a GPU 3D grid that simulates smoke, fire and mist; FluidSource layers placed under it "
    "feed it.",
    "A source, sink or force that feeds the Fluid domain above it (under the same group chain).",
};
static_assert(std::size(kVfxLayerKindDescriptions) == std::size(kVfxLayerKindNames));

inline constexpr std::string_view kVfxShapeTypeDescriptions[]{
    "Every particle spawns at the emitter origin and flies along +Y.",
    "Spawns inside a sphere of the given radius and flies outward from the centre.",
    "Spawns inside a cone around +Y whose full opening angle is coneAngleDegrees and flies away from the apex.",
    "Spawns at a random point of the box given by boxHalfExtents and flies along +Y.",
    "Spawns inside a vertical cylinder (radius, cylinderHeight centred on the origin, axis +Y) and flies along +Y.",
    "Spawns on a disc or ring in the local XZ plane (radius, circleInnerRadius, circleEmitOnEdge, arc circleArcDegrees "
    "starting at +X) and flies along +Y.",
    "Spawns along a segment of edgeLength on the local X axis, centred on the origin, and flies along +Y.",
};
static_assert(std::size(kVfxShapeTypeDescriptions) == std::size(kVfxShapeTypeNames));

inline constexpr std::string_view kVfxShapeUvModeDescriptions[]{
    "UV runs 0..1 over the shape parameters, whatever its size (the original behaviour).",
    "U is measured in world length: it repeats every uvTileLength metres of the shape's arc, perimeter or height.",
};
static_assert(std::size(kVfxShapeUvModeDescriptions) == std::size(kVfxShapeUvModeNames));

inline constexpr std::string_view kVfxBlendModeDescriptions[]{
    "Normal alpha blending: the layer colour covers what is behind it by its opacity.",
    "Adds the layer colour to what is behind it (fire, light, energy); opacity scales the amount and dark areas vanish.",
    "Draws no colour: writes a screen-distortion mask (colour R = strength, G = blur; refraction follows the base "
    "texture's RG when its B is 0.5 or more, else the opacity edge); it joins no group or matte composition and only "
    "shows when the screen has global post-processing.",
};
static_assert(std::size(kVfxBlendModeDescriptions) == std::size(kVfxBlendModeNames));

inline constexpr std::string_view kVfxMaterialModeDescriptions[]{
    "Built-in unlit particle material using the layer texture, colour and effect stack (the default).",
    "Built-in lit particle material: the layer is shaded by scene lights; effects still apply.",
    "Uses the material asset in materialAssetGuid (unlit); effect stacks are not allowed together with it.",
    "Uses the material asset in materialAssetGuid with scene lighting; effect stacks are not allowed together with it.",
};
static_assert(std::size(kVfxMaterialModeDescriptions) == std::size(kVfxMaterialModeNames));

inline constexpr std::string_view kVfxParticleDepthModeDescriptions[]{
    "Hard depth test: scene geometry in front hides the layer.",
    "Fades the layer out where it nears scene geometry, within softIntersectionDistance metres (soft particles).",
    "Pulls depth toward the camera by depthBias so a layer lying on a surface (ground rings, decals) does not "
    "z-fight.",
    "Drawn in a later queue than ordinary layers with its own depth state, as a foreground accent.",
};
static_assert(std::size(kVfxParticleDepthModeDescriptions) == std::size(kVfxParticleDepthModeNames));

inline constexpr std::string_view kVfxParticleCapacityModeDescriptions[]{
    "The compiler derives the live particle pool from spawn rate and lifetime; maximumParticles stays a safety cap.",
    "Reserves maximumParticles slots.",
};
static_assert(std::size(kVfxParticleCapacityModeDescriptions) == std::size(kVfxParticleCapacityModeNames));

inline constexpr std::string_view kVfxParticleEventKindDescriptions[]{
    "Spawns child particles where a particle of eventSourceLayerId bounces off the collision plane or scene depth, if "
    "it hits at minimumImpactSpeed or faster.",
    "Spawns child particles where a particle of eventSourceLayerId reaches the end of its lifetime.",
};
static_assert(std::size(kVfxParticleEventKindDescriptions) == std::size(kVfxParticleEventKindNames));

inline constexpr std::string_view kVfxBillboardModeDescriptions[]{
    "Faces the camera plane and rolls with the particle rotation Z (the default for sprites).",
    "Stays upright along world Y and turns around it to face the camera (trees, flames on the ground).",
    "Faces the camera with its up axis along the particle's screen-space velocity (sparks, streaks).",
    "No camera facing: the quad, ring or ribbon uses the layer's own orientation (right = local X, up = local Y); "
    "required to lay a ring or sprite on the ground.",
    "Look At Line: the axis in billboardAxis stays in the shape's orientation and only the width turns toward the camera "
    "(beams and ribbons stay readable from the side).",
    "Faces the camera position instead of the camera plane, so screen edges do not skew it; up follows world Y.",
};
static_assert(std::size(kVfxBillboardModeDescriptions) == std::size(kVfxBillboardModeNames));

inline constexpr std::string_view kVfxBillboardAxisDescriptions[]{
    "Locks the layer's local X axis (the default length axis of ribbons).",
    "Locks the layer's local Y axis.",
    "Locks the layer's local Z axis.",
};
static_assert(std::size(kVfxBillboardAxisDescriptions) == std::size(kVfxBillboardAxisNames));

inline constexpr std::string_view kVfxCurveInterpolationDescriptions[]{
    "Straight lines between keys.",
    "Cubic Hermite between keys using inTangent and outTangent (tangents are value change per normalised curve time).",
    "Holds each key's value until the next key.",
};
static_assert(std::size(kVfxCurveInterpolationDescriptions) == std::size(kVfxCurveInterpolationNames));

inline constexpr std::string_view kVfxDistributionModeDescriptions[]{
    "Always the minimum value (maximum is kept equal by convention).",
    "A random value between minimum and maximum, drawn once per particle; entries with the same randomGroup share "
    "the draw.",
};
static_assert(std::size(kVfxDistributionModeDescriptions) == std::size(kVfxDistributionModeNames));

inline constexpr std::string_view kVfxAnimatedValueModeDescriptions[]{
    "A constant value (the fixed distribution).",
    "Position-velocity-acceleration over the lifetime: initial, velocity and acceleration distributions.",
    "Eases from start to end (optionally through middle) over the lifetime with the chosen easing function.",
    "Follows the x, y, z curves over the normalised lifetime (particles: up to 8 keys; other layers: up to 256).",
};
static_assert(std::size(kVfxAnimatedValueModeDescriptions) == std::size(kVfxAnimatedValueModeNames));

inline constexpr std::string_view kVfxAnimatedColorModeDescriptions[]{
    "A constant colour; the fixed distribution must be Constant.",
    "A random colour between minimum and maximum per particle; the fixed distribution must be RandomRange.",
    "Eases from start to end colour (optionally through middle) over the lifetime.",
    "Follows the r, g, b, a curves over the normalised lifetime.",
    "A multi-stop colour ramp over the lifetime (up to 8 stops with time 0..1).",
};
static_assert(std::size(kVfxAnimatedColorModeDescriptions) == std::size(kVfxAnimatedColorModeNames));

inline constexpr std::string_view kVfxEasingFunctionDescriptions[]{
    "Constant speed.",
    "Starts slow and speeds up (quadratic).",
    "Starts fast and slows down (quadratic).",
    "Slow at both ends, fast in the middle.",
};
static_assert(std::size(kVfxEasingFunctionDescriptions) == std::size(kVfxEasingFunctionNames));

inline constexpr std::string_view kVfxAttachmentModeDescriptions[]{
    "Placed in world space where the effect is played.",
    "Placed relative to the owner object the effect is played on (see follow for what is tracked).",
    "Placed relative to a named socket of the owner (socketName), such as a weapon or hand bone.",
};
static_assert(std::size(kVfxAttachmentModeDescriptions) == std::size(kVfxAttachmentModeNames));

inline constexpr std::string_view kVfxFollowModeDescriptions[]{
    "Takes the attachment pose once at play time and does not track.",
    "Tracks the attachment's position only.",
    "Tracks the attachment's rotation only.",
    "Tracks the attachment's full transform (position, rotation, scale).",
};
static_assert(std::size(kVfxFollowModeDescriptions) == std::size(kVfxFollowModeNames));

inline constexpr std::string_view kVfxSpecialOutputTypeDescriptions[]{
    "Retired 2026-11-24: nothing rendered it, so it is dropped when the effect is compiled and validation warns "
    "(Vfx.RetiredSpecialOutput). Replacement plan: history.mode Trail for weapon trails, Distortion-blend layers for "
    "refraction.",
    "Retired 2026-11-24: nothing rendered it, so it is dropped when the effect is compiled and validation warns "
    "(Vfx.RetiredSpecialOutput). Replacement plan: unified screen effects (planned) and Distortion-blend rings.",
    "Leaves fading silhouettes of the skinned owner behind it (sampleCount, lifetimeSeconds, fresnel, dissolve, "
    "shellOffset, colour, intensity); needs an attached skinned owner.",
    "Makes the effect emit a runtime point light that lights nearby geometry (colour, luminousFlux in lumens, range in "
    "metres, flicker, shadows); a fluid domain can follow its own fire glow.",
};
static_assert(std::size(kVfxSpecialOutputTypeDescriptions) == std::size(kVfxSpecialOutputTypeNames));

inline constexpr std::string_view kVfxHistoryModeDescriptions[]{
    "No history.",
    "Re-draws the layer shape at its recent poses as fading copies (Shape layers only).",
    "Draws a ribbon along the recent path of the layer (a weapon or projectile trail; Shape layers only).",
};
static_assert(std::size(kVfxHistoryModeDescriptions) == std::size(kVfxHistoryModeNames));

inline constexpr std::string_view kVfxConnectTargetModeDescriptions[]{
    "The layer is placed by its own transform.",
    "Stretches the layer between its origin and the origin of another layer of the same effect (targetLayerId).",
    "Stretches the layer between its origin and a point in effect-local coordinates (localPosition).",
};
static_assert(std::size(kVfxConnectTargetModeDescriptions) == std::size(kVfxConnectTargetModeNames));

inline constexpr std::string_view kVfxPostProcessModeDescriptions[]{
    "Composites into the scene-linear HDR scene colour like any other layer; exposure and tone mapping stay with the "
    "final output (the default).",
    "A separate composite route intended to preserve the authored colour; it cannot be used with mesh output "
    "(Vfx.PreserveColorMeshOutput), and track-matte or LayerUv compositions need every content layer on the same mode.",
};
static_assert(std::size(kVfxPostProcessModeDescriptions) == std::size(kVfxPostProcessModeNames));

// kMaterialEffectSpaceNames（RenderContracts）と同じ並び。
inline constexpr std::string_view kMaterialEffectSpaceDescriptions[]{
    "Acts on the layer's texture coordinates (works on every effect).",
    "Deforms the 3D geometry of the layers below an adjustment layer; only Polar, Twirl, Wave and TurbulentDisplace "
    "support it, and only Radial, Horizontal and Vertical masks are available.",
};
static_assert(std::size(kMaterialEffectSpaceDescriptions) == std::size(kMaterialEffectSpaceNames));

// GetMaterialEffectTextureTargets() と同じ並び。
inline constexpr std::string_view kMaterialEffectTextureTargetDescriptions[]{
    "The layer's shared UV: acts on the base texture and the mask together (the default).",
    "Acts on the base colour texture only.",
    "Acts on the mask texture only.",
    "Acts on the noise texture only.",
    "Acts on the detail noise texture only.",
    "Acts on the flow-map texture only.",
};

inline constexpr std::string_view kVfxValueTypeDescriptions[]{
    "true or false.",
    "A 64-bit integer.",
    "A float.",
    "[x, y].",
    "[x, y, z].",
    "[x, y, z, w].",
    "[r, g, b, a], linear; the editor shows a colour picker.",
};
static_assert(std::size(kVfxValueTypeDescriptions) == std::size(kVfxValueTypeNames));

} // namespace HIKARI::VFX

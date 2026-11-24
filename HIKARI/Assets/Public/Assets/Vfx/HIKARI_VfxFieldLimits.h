#pragma once

#include <cmath>
#include <cstdint>
#include <span>
#include <string_view>

#include "Assets/Vfx/HIKARI_VfxAssetData.h"
#include "Render3D/Vfx/HIKARI_ParticleRenderInput.h"

// 源 JSON の数値欄の取り得る範囲の唯一の宣言。ValidateVfxAsset・IsValidVfxHistory と能力一覧の format.fields が同じ値を読む。
// path は源 JSON の正規化パス（配列は []、{a,b} は a と b の両方、[n] は配列の n 番目の成分）。
namespace HIKARI::VFX {

struct VfxFieldLimit {
    std::string_view path{};
    double minimum = 0.0;
    double maximum = 0.0;
    bool hasMinimum = false;
    bool hasMaximum = false;
    // 端の値を含まない（0 より大きい、など）。
    bool excludesMinimum = false;
    bool excludesMaximum = false;
    bool integer = false;
    std::string_view unit{};

    // 非有限値は許さない。端の扱いは宣言のとおり。
    bool Allows(double value) const noexcept {
        if (!std::isfinite(value))
            return false;
        if (hasMinimum && (excludesMinimum ? value <= minimum : value < minimum))
            return false;
        if (hasMaximum && (excludesMaximum ? value >= maximum : value > maximum))
            return false;
        return true;
    }
};

constexpr VfxFieldLimit VfxRange(std::string_view path, double minimum, double maximum, std::string_view unit = {}) {
    return {path, minimum, maximum, true, true, false, false, false, unit};
}
constexpr VfxFieldLimit VfxAtLeast(std::string_view path, double minimum, std::string_view unit = {}) {
    return {path, minimum, 0.0, true, false, false, false, false, unit};
}
constexpr VfxFieldLimit VfxPositive(std::string_view path, std::string_view unit = {}) {
    return {path, 0.0, 0.0, true, false, true, false, false, unit};
}
constexpr VfxFieldLimit VfxIntRange(std::string_view path, double minimum, double maximum) {
    return {path, minimum, maximum, true, true, false, false, true, {}};
}
constexpr VfxFieldLimit VfxIntAtLeast(std::string_view path, double minimum) {
    return {path, minimum, 0.0, true, false, false, false, true, {}};
}

namespace LIMITS {
// 資産・層の時間。
inline constexpr VfxFieldLimit kDuration{"durationSeconds", 0.0, 3600.0, true, true, true, false, false, "s"};
inline constexpr VfxFieldLimit kStartDelay = VfxRange("emitters[].startDelay", 0.0, 3600.0, "s");
inline constexpr VfxFieldLimit kActiveDuration = VfxRange("emitters[].activeDuration", 0.0, 3600.0, "s");
inline constexpr VfxFieldLimit kLifetime{
    "emitters[].modules.basic.lifetime.{minimum,maximum}", 0.0, 3600.0, true, true, true, false, false, "s"};
// 生成。
inline constexpr VfxFieldLimit kSpawnRate = VfxRange("emitters[].modules.spawn.ratePerSecond", 0.0, 1000000.0, "1/s");
inline constexpr VfxFieldLimit kMaximumParticles = VfxIntRange("emitters[].modules.spawn.maximumParticles", 1.0,
                                                               double(RENDER3D::PARTICLES::kGpuParticlePoolCapacity));
inline constexpr VfxFieldLimit kBurstTime = VfxRange("emitters[].modules.spawn.burstTimeline[].time", 0.0, 3600.0, "s");
inline constexpr VfxFieldLimit kBurstCount = VfxIntAtLeast("emitters[].modules.spawn.burstTimeline[].count", 1.0);
inline constexpr VfxFieldLimit kParticlesPerEvent =
    VfxIntRange("emitters[].modules.spawn.particlesPerEvent", 1.0, double(kVfxParticlesPerEventMax));
inline constexpr VfxFieldLimit kInheritVelocity = VfxRange("emitters[].modules.spawn.inheritVelocity", 0.0, 2.0);
inline constexpr VfxFieldLimit kMinimumImpactSpeed =
    VfxRange("emitters[].modules.spawn.minimumImpactSpeed", 0.0, 100.0, "m/s");
// 発生形状。
inline constexpr VfxFieldLimit kShapeRadius = VfxAtLeast("emitters[].modules.shape.radius.{minimum,maximum}", 0.0, "m");
inline constexpr VfxFieldLimit kConeAngle =
    VfxRange("emitters[].modules.shape.coneAngleDegrees", 0.0, 180.0, "degrees");
inline constexpr VfxFieldLimit kBoxHalfExtents = VfxAtLeast("emitters[].modules.shape.boxHalfExtents", 0.0, "m");
inline constexpr VfxFieldLimit kCylinderHeight = VfxAtLeast("emitters[].modules.shape.cylinderHeight", 0.0, "m");
inline constexpr VfxFieldLimit kCircleInnerRadius = VfxAtLeast("emitters[].modules.shape.circleInnerRadius", 0.0, "m");
inline constexpr VfxFieldLimit kCircleArc{
    "emitters[].modules.shape.circleArcDegrees", 0.0, 360.0, true, true, true, false, false, "degrees"};
inline constexpr VfxFieldLimit kEdgeLength = VfxAtLeast("emitters[].modules.shape.edgeLength", 0.0, "m");
// 力。
inline constexpr VfxFieldLimit kDrag = VfxRange("emitters[].modules.forces.drag", 0.0, 1000.0, "1/s");
inline constexpr VfxFieldLimit kCollisionThickness =
    VfxRange("emitters[].modules.forces.collisionThickness", 0.01, 10.0, "m");
inline constexpr VfxFieldLimit kRestitution = VfxRange("emitters[].modules.forces.restitution", 0.0, 1.0);
inline constexpr VfxFieldLimit kFriction = VfxRange("emitters[].modules.forces.friction", 0.0, 1.0);
inline constexpr VfxFieldLimit kFluidFollow =
    VfxRange("emitters[].modules.forces.fluidFollow", 0.0, RENDER3D::PARTICLES::kMaxParticleFluidFollow, "1/s");
inline constexpr VfxFieldLimit kFluidSmoke =
    VfxRange("emitters[].modules.forces.fluidSmoke", 0.0, RENDER3D::PARTICLES::kMaxParticleFluidSmoke, "density/s");
inline constexpr VfxFieldLimit kFluidTemperature =
    VfxRange("emitters[].modules.forces.fluidTemperature", -RENDER3D::PARTICLES::kMaxParticleFluidTemperature,
             RENDER3D::PARTICLES::kMaxParticleFluidTemperature);
inline constexpr VfxFieldLimit kFluidCoupling =
    VfxRange("emitters[].modules.forces.fluidCoupling", 0.0, RENDER3D::PARTICLES::kMaxParticleFluidCoupling, "1/s");
inline constexpr VfxFieldLimit kFluidRadius =
    VfxRange("emitters[].modules.forces.fluidRadius", RENDER3D::PARTICLES::kMinParticleFluidRadius,
             RENDER3D::PARTICLES::kMaxParticleFluidRadius, "m");
// 描画（共通）。深度の二つは対応する depthMode の時だけ検査する。
inline constexpr VfxFieldLimit kSoftIntersectionDistance =
    VfxRange("emitters[].modules.renderCommon.softIntersectionDistance", 0.001, 10.0, "m");
inline constexpr VfxFieldLimit kDepthBias = VfxRange("emitters[].modules.renderCommon.depthBias", 0.0, 0.02);
inline constexpr VfxFieldLimit kFlipbookColumns =
    VfxIntRange("emitters[].modules.renderCommon.flipbookColumns", 1.0, 64.0);
inline constexpr VfxFieldLimit kFlipbookRows = VfxIntRange("emitters[].modules.renderCommon.flipbookRows", 1.0, 64.0);
inline constexpr VfxFieldLimit kFlipbookFrameCount =
    VfxIntAtLeast("emitters[].modules.renderCommon.flipbookFrameCount", 1.0);
inline constexpr VfxFieldLimit kFlipbookFramesPerSecond =
    VfxRange("emitters[].modules.renderCommon.flipbookFramesPerSecond", 0.0, 240.0, "frames/s");
// 描画形状。
inline constexpr VfxFieldLimit kRibbonSegments =
    VfxIntRange("emitters[].modules.renderShape.ribbonSegmentCount", 2.0, 64.0);
inline constexpr VfxFieldLimit kRingSegments =
    VfxIntRange("emitters[].modules.renderShape.ringSegmentCount", 3.0, 64.0);
inline constexpr VfxFieldLimit kRibbonWidth = VfxAtLeast("emitters[].modules.renderShape.ribbonWidth", 0.0, "m");
inline constexpr VfxFieldLimit kRingInnerRadius =
    VfxAtLeast("emitters[].modules.renderShape.ringInnerRadius", 0.0, "m");
inline constexpr VfxFieldLimit kUvTileLength =
    VfxRange("emitters[].modules.renderShape.uvTileLength", -64.0, 64.0, "m");
inline constexpr VfxFieldLimit kUvTiling{
    "emitters[].modules.renderShape.{uvTilingU,uvTilingV}", 0.0, 64.0, true, true, true, false, false, {}};
// 接続ターゲット。
inline constexpr VfxFieldLimit kConnectPivot = VfxRange("emitters[].connectTarget.pivot", 0.0, 1.0);
inline constexpr VfxFieldLimit kConnectLengthScale = VfxAtLeast("emitters[].connectTarget.lengthScale", 0.0);
inline constexpr VfxFieldLimit kConnectOffset =
    VfxAtLeast("emitters[].connectTarget.{startOffset,endOffset}", 0.0, "m");
// 履歴（残像・拖尾）。サンプル数の上限は mode ごとに kMaxVfxHistorySamples / kMaxVfxAfterimageSamples。
inline constexpr VfxFieldLimit kHistoryDuration = VfxRange("emitters[].history.duration", 0.01, 2.0, "s");
inline constexpr VfxFieldLimit kHistorySamples =
    VfxIntRange("emitters[].history.samples", 2.0, double(kMaxVfxHistorySamples));
inline constexpr VfxFieldLimit kHistoryBreakDistance{
    "emitters[].history.breakDistance", 0.0, 10000.0, true, true, true, false, false, "m"};
inline constexpr VfxFieldLimit kHistoryTailWidth = VfxRange("emitters[].history.tailWidth", 0.0, 4.0);
inline constexpr VfxFieldLimit kHistoryFadePower = VfxRange("emitters[].history.fadePower", 0.05, 8.0);
inline constexpr VfxFieldLimit kHistoryTailColorAlpha = VfxRange("emitters[].history.tailColor[3]", 0.0, 1.0);
inline constexpr VfxFieldLimit kHistorySpeedFadeStart = VfxAtLeast("emitters[].history.speedFadeStart", 0.0, "m/s");
inline constexpr VfxFieldLimit kHistorySpeedFadeEnd =
    VfxRange("emitters[].history.speedFadeEnd", 0.0, kMaxVfxHistoryFadeSpeed, "m/s");
// 特殊出力。
inline constexpr VfxFieldLimit kAfterimageSampleCount =
    VfxIntRange("emitters[].specialOutputs[].skinnedAfterimage.sampleCount", kVfxAfterimageSampleCountMin,
                kVfxAfterimageSampleCountMax);
inline constexpr VfxFieldLimit kAfterimageLifetime =
    VfxRange("emitters[].specialOutputs[].skinnedAfterimage.lifetimeSeconds", kVfxAfterimageLifetimeMin,
             kVfxAfterimageLifetimeMax, "s");
inline constexpr VfxFieldLimit kAfterimageOpacity = VfxRange("emitters[].specialOutputs[].skinnedAfterimage.opacity",
                                                             kVfxAfterimageOpacityMin, kVfxAfterimageOpacityMax);
inline constexpr VfxFieldLimit kAfterimageFresnel = VfxRange("emitters[].specialOutputs[].skinnedAfterimage.fresnel",
                                                             kVfxAfterimageFresnelMin, kVfxAfterimageFresnelMax);
inline constexpr VfxFieldLimit kAfterimageDissolve = VfxRange("emitters[].specialOutputs[].skinnedAfterimage.dissolve",
                                                              kVfxAfterimageDissolveMin, kVfxAfterimageDissolveMax);
inline constexpr VfxFieldLimit kAfterimageShellOffset =
    VfxRange("emitters[].specialOutputs[].skinnedAfterimage.shellOffset", kVfxAfterimageShellOffsetMin,
             kVfxAfterimageShellOffsetMax, "m");
inline constexpr VfxFieldLimit kAfterimageIntensity = VfxRange(
    "emitters[].specialOutputs[].skinnedAfterimage.intensity", kVfxAfterimageIntensityMin, kVfxAfterimageIntensityMax);
inline constexpr VfxFieldLimit kLightFlux = VfxAtLeast("emitters[].specialOutputs[].light.luminousFlux", 0.0, "lm");
inline constexpr VfxFieldLimit kLightRange = VfxPositive("emitters[].specialOutputs[].light.range", "m");
inline constexpr VfxFieldLimit kLightSourceRadius =
    VfxAtLeast("emitters[].specialOutputs[].light.sourceRadius", 0.0, "m");
inline constexpr VfxFieldLimit kLightGlowShare =
    VfxRange("emitters[].specialOutputs[].light.glowShare", kVfxLightGlowShareMin, kVfxLightGlowShareMax);
// 材質効果の層ごとの欄。
inline constexpr VfxFieldLimit kEffectMix = VfxRange("emitters[].effects[].mix", 0.0, 1.0);
inline constexpr VfxFieldLimit kEffectMaskEdge =
    VfxRange("emitters[].effects[].maskParameters[2]", 0.0, kMaterialEffectMaskParameterMax);
inline constexpr VfxFieldLimit kEffectMaskSoftness =
    VfxRange("emitters[].effects[].maskParameters[3]", 0.0, kMaterialEffectMaskParameterMax);
inline constexpr VfxFieldLimit kEffectColorStopTime = VfxRange("emitters[].effects[].colorStops[].time", 0.0, 1.0);
// 曲線とグラデーションの時刻は 0..1（粒子の寿命・層の時間の正規化）。
inline constexpr VfxFieldLimit kCurveKeyTime = VfxRange("*.keys[].time", 0.0, 1.0);
inline constexpr VfxFieldLimit kGradientStopTime =
    VfxRange("emitters[].modules.color.value.gradient.stops[].time", 0.0, 1.0);
} // namespace LIMITS

// 能力一覧が出す表。順序は表示順。
inline constexpr VfxFieldLimit kVfxFieldLimits[]{
    LIMITS::kDuration,
    LIMITS::kStartDelay,
    LIMITS::kActiveDuration,
    LIMITS::kLifetime,
    LIMITS::kSpawnRate,
    LIMITS::kMaximumParticles,
    LIMITS::kBurstTime,
    LIMITS::kBurstCount,
    LIMITS::kParticlesPerEvent,
    LIMITS::kInheritVelocity,
    LIMITS::kMinimumImpactSpeed,
    LIMITS::kShapeRadius,
    LIMITS::kConeAngle,
    LIMITS::kBoxHalfExtents,
    LIMITS::kCylinderHeight,
    LIMITS::kCircleInnerRadius,
    LIMITS::kCircleArc,
    LIMITS::kEdgeLength,
    LIMITS::kDrag,
    LIMITS::kCollisionThickness,
    LIMITS::kRestitution,
    LIMITS::kFriction,
    LIMITS::kFluidFollow,
    LIMITS::kFluidSmoke,
    LIMITS::kFluidTemperature,
    LIMITS::kFluidCoupling,
    LIMITS::kFluidRadius,
    LIMITS::kSoftIntersectionDistance,
    LIMITS::kDepthBias,
    LIMITS::kFlipbookColumns,
    LIMITS::kFlipbookRows,
    LIMITS::kFlipbookFrameCount,
    LIMITS::kFlipbookFramesPerSecond,
    LIMITS::kRibbonSegments,
    LIMITS::kRingSegments,
    LIMITS::kRibbonWidth,
    LIMITS::kRingInnerRadius,
    LIMITS::kUvTileLength,
    LIMITS::kUvTiling,
    LIMITS::kConnectPivot,
    LIMITS::kConnectLengthScale,
    LIMITS::kConnectOffset,
    LIMITS::kHistoryDuration,
    LIMITS::kHistorySamples,
    LIMITS::kHistoryBreakDistance,
    LIMITS::kHistoryTailWidth,
    LIMITS::kHistoryFadePower,
    LIMITS::kHistoryTailColorAlpha,
    LIMITS::kHistorySpeedFadeStart,
    LIMITS::kHistorySpeedFadeEnd,
    LIMITS::kAfterimageSampleCount,
    LIMITS::kAfterimageLifetime,
    LIMITS::kAfterimageOpacity,
    LIMITS::kAfterimageFresnel,
    LIMITS::kAfterimageDissolve,
    LIMITS::kAfterimageShellOffset,
    LIMITS::kAfterimageIntensity,
    LIMITS::kLightFlux,
    LIMITS::kLightRange,
    LIMITS::kLightSourceRadius,
    LIMITS::kLightGlowShare,
    LIMITS::kEffectMix,
    LIMITS::kEffectMaskEdge,
    LIMITS::kEffectMaskSoftness,
    LIMITS::kEffectColorStopTime,
    LIMITS::kCurveKeyTime,
    LIMITS::kGradientStopTime,
};
inline std::span<const VfxFieldLimit> GetVfxFieldLimits() noexcept { return kVfxFieldLimits; }

} // namespace HIKARI::VFX

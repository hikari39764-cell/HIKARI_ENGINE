#include "Assets/HIKARI_AssetDatabase.h"
#include "Assets/Importers/Policy/HIKARI_TextureImportPolicy.h"
#include "Assets/Vfx/HIKARI_VfxBudgets.h"
#include "Core/Math/HIKARI_MathValidation.h"
#include "Assets/Vfx/HIKARI_VfxLayerAnimation.h"
#include "Assets/Vfx/HIKARI_VfxValidation.h"
#include "Assets/Vfx/HIKARI_VfxEnumNames.h"
#include "Assets/Vfx/HIKARI_VfxFieldLimits.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <unordered_map>
#include <unordered_set>

#include "Assets/Vfx/HIKARI_VfxPropertySchema.h"
#include "Assets/Vfx/HIKARI_VfxBuiltinTextureCatalog.h"
#include "Assets/Vfx/HIKARI_VfxProgram.h"
#include "Render3D/Vfx/HIKARI_ParticleRenderInput.h"

namespace HIKARI::VFX {
namespace {
using MATH::IsFinite;

bool IsOrdered(float minimum, float maximum) noexcept { return minimum <= maximum; }

bool IsOrdered(const MATH::Vec3& minimum, const MATH::Vec3& maximum) noexcept {
    return minimum.x <= maximum.x && minimum.y <= maximum.y && minimum.z <= maximum.z;
}

bool IsOrdered(const MATH::Vec4& minimum, const MATH::Vec4& maximum) noexcept {
    return minimum.x <= maximum.x && minimum.y <= maximum.y && minimum.z <= maximum.z && minimum.w <= maximum.w;
}

void AddError(std::vector<VfxDiagnostic>& diagnostics, std::string code, std::string message,
              std::string subjectId = {}) {
    diagnostics.push_back({VfxDiagnosticSeverity::Error, std::move(code), std::move(message), std::move(subjectId)});
}

bool RegisterId(std::string_view id, std::string_view kind, std::unordered_set<std::string>& ids,
                std::vector<VfxDiagnostic>& diagnostics) {
    if (id.empty()) {
        AddError(diagnostics, "Vfx.MissingStableId", std::string(kind) + " requires a stable ID");
        return false;
    }
    if (!ids.emplace(id).second) {
        AddError(diagnostics, "Vfx.DuplicateStableId", "stable ID is already used: " + std::string(id),
                 std::string(id));
        return false;
    }
    return true;
}

template <class T>
bool IsDistributionValid(const VfxDistributionData<T>& distribution) noexcept {
    if (!IsFinite(distribution.minimum) || !IsFinite(distribution.maximum)) {
        return false;
    }
    if (distribution.mode == VfxDistributionMode::Constant) {
        return true;
    }
    return distribution.mode == VfxDistributionMode::RandomRange &&
           IsOrdered(distribution.minimum, distribution.maximum);
}

template <class T>
void ValidateDistribution(const VfxDistributionData<T>& distribution, std::string_view subjectId,
                          std::vector<VfxDiagnostic>& diagnostics) {
    if (!IsDistributionValid(distribution)) {
        AddError(diagnostics, "Vfx.InvalidDistribution",
                 "distribution values must be finite and random minimum "
                 "must not exceed maximum",
                 std::string(subjectId));
    }
}

void ValidateCurve(const VfxCurveData& curve, std::string_view ownerId, std::unordered_set<std::string>& ids,
                   std::vector<VfxDiagnostic>& diagnostics,
                   size_t maxKeys = RENDER3D::PARTICLES::kMaxParticleCurveKeys) {
    ValidateDistribution(curve.randomOffset, ownerId, diagnostics);
    if (curve.keys.empty()) {
        AddError(diagnostics, "Vfx.EmptyCurve", "curve requires at least one key", std::string(ownerId));
        return;
    }
    if (curve.keys.size() > maxKeys) {
        AddError(diagnostics, "Vfx.CurveKeyLimit", "curve exceeds its animation key budget", std::string(ownerId));
    }
    std::unordered_set<float> times{};
    for (const VfxCurveKeyData& key : curve.keys) {
        (void)RegisterId(key.id, "curve key", ids, diagnostics);
        if (!LIMITS::kCurveKeyTime.Allows(key.time) || !IsFinite(key.value) || !IsFinite(key.inTangent) ||
            !IsFinite(key.outTangent)) {
            AddError(diagnostics, "Vfx.InvalidCurveKey",
                     "curve key values must be finite and time must be "
                     "within [0, 1]",
                     key.id);
        }
        if (!times.emplace(key.time).second) {
            AddError(diagnostics, "Vfx.DuplicateCurveTime", "curve keys may not share the same time", key.id);
        }
    }
}

void ValidateVec3Curve(const VfxVec3CurveData& curve, std::string_view ownerId, std::unordered_set<std::string>& ids,
                       std::vector<VfxDiagnostic>& diagnostics,
                       size_t maxKeys = RENDER3D::PARTICLES::kMaxParticleCurveKeys) {
    ValidateCurve(curve.x, ownerId, ids, diagnostics, maxKeys);
    ValidateCurve(curve.y, ownerId, ids, diagnostics, maxKeys);
    ValidateCurve(curve.z, ownerId, ids, diagnostics, maxKeys);
}

void ValidateColorCurve(const VfxColorCurveData& curve, std::string_view ownerId, std::unordered_set<std::string>& ids,
                        std::vector<VfxDiagnostic>& diagnostics,
                        size_t maxKeys = RENDER3D::PARTICLES::kMaxParticleCurveKeys) {
    ValidateCurve(curve.r, ownerId, ids, diagnostics, maxKeys);
    ValidateCurve(curve.g, ownerId, ids, diagnostics, maxKeys);
    ValidateCurve(curve.b, ownerId, ids, diagnostics, maxKeys);
    ValidateCurve(curve.a, ownerId, ids, diagnostics, maxKeys);
}

void ValidateGradient(const VfxColorGradientData& gradient, std::string_view ownerId,
                      std::unordered_set<std::string>& ids, std::vector<VfxDiagnostic>& diagnostics) {
    if (gradient.stops.empty()) {
        AddError(diagnostics, "Vfx.EmptyGradient", "color gradient requires at least one stop", std::string(ownerId));
        return;
    }
    if (gradient.stops.size() > RENDER3D::PARTICLES::kMaxParticleColorStops) {
        AddError(diagnostics, "Vfx.ColorStopLimit", "color gradient exceeds the native GPU limit of 8 stops",
                 std::string(ownerId));
    }
    std::unordered_set<float> times{};
    for (const VfxColorStopData& stop : gradient.stops) {
        (void)RegisterId(stop.id, "color stop", ids, diagnostics);
        if (!LIMITS::kGradientStopTime.Allows(stop.time) || !IsFinite(stop.color)) {
            AddError(diagnostics, "Vfx.InvalidColorStop",
                     "gradient values must be finite and time must be "
                     "within [0, 1]",
                     stop.id);
        }
        if (!times.emplace(stop.time).second) {
            AddError(diagnostics, "Vfx.DuplicateColorTime", "color stops may not share the same time", stop.id);
        }
    }
}

void ValidateAnimatedVec3(const VfxAnimatedVec3Data& value, std::string_view ownerId,
                          std::unordered_set<std::string>& ids, std::vector<VfxDiagnostic>& diagnostics,
                          size_t maxKeys = RENDER3D::PARTICLES::kMaxParticleCurveKeys) {
    switch (value.mode) {
    case VfxAnimatedValueMode::Fixed: ValidateDistribution(value.fixed, ownerId, diagnostics); break;
    case VfxAnimatedValueMode::Pva:
        ValidateDistribution(value.pva.initial, ownerId, diagnostics);
        ValidateDistribution(value.pva.velocity, ownerId, diagnostics);
        ValidateDistribution(value.pva.acceleration, ownerId, diagnostics);
        break;
    case VfxAnimatedValueMode::Easing:
        ValidateDistribution(value.easing.start, ownerId, diagnostics);
        if (value.easing.useMiddle) {
            ValidateDistribution(value.easing.middle, ownerId, diagnostics);
        }
        ValidateDistribution(value.easing.end, ownerId, diagnostics);
        break;
    case VfxAnimatedValueMode::Curve: ValidateVec3Curve(value.curve, ownerId, ids, diagnostics, maxKeys); break;
    }
}

void ValidateAnimatedColor(const VfxAnimatedColorData& value, std::string_view ownerId,
                           std::unordered_set<std::string>& ids, std::vector<VfxDiagnostic>& diagnostics,
                           size_t maxKeys = RENDER3D::PARTICLES::kMaxParticleCurveKeys) {
    switch (value.mode) {
    case VfxAnimatedColorMode::Fixed:
    case VfxAnimatedColorMode::RandomRange:
        ValidateDistribution(value.fixed, ownerId, diagnostics);
        if (value.mode == VfxAnimatedColorMode::Fixed && value.fixed.mode != VfxDistributionMode::Constant) {
            AddError(diagnostics, "Vfx.ColorModeMismatch", "fixed color requires a constant distribution",
                     std::string(ownerId));
        }
        if (value.mode == VfxAnimatedColorMode::RandomRange && value.fixed.mode != VfxDistributionMode::RandomRange) {
            AddError(diagnostics, "Vfx.ColorModeMismatch", "random color requires a random-range distribution",
                     std::string(ownerId));
        }
        break;
    case VfxAnimatedColorMode::Easing:
        ValidateDistribution(value.easing.start, ownerId, diagnostics);
        if (value.easing.useMiddle) {
            ValidateDistribution(value.easing.middle, ownerId, diagnostics);
        }
        ValidateDistribution(value.easing.end, ownerId, diagnostics);
        break;
    case VfxAnimatedColorMode::Curve: ValidateColorCurve(value.curve, ownerId, ids, diagnostics, maxKeys); break;
    case VfxAnimatedColorMode::Gradient: ValidateGradient(value.gradient, ownerId, ids, diagnostics); break;
    }
}

void RegisterModuleIds(const VfxEmitterData& emitter, std::unordered_set<std::string>& ids,
                       std::vector<VfxDiagnostic>& diagnostics) {
    const std::array<std::pair<std::string_view, std::string_view>, 12u> modules{
        std::pair{std::string_view(emitter.basic.id), "basic module"},
        std::pair{std::string_view(emitter.emitterTransform.id), "emitter transform module"},
        std::pair{std::string_view(emitter.attachment.id), "attachment module"},
        std::pair{std::string_view(emitter.spawn.id), "spawn module"},
        std::pair{std::string_view(emitter.shape.id), "shape module"},
        std::pair{std::string_view(emitter.position.id), "position module"},
        std::pair{std::string_view(emitter.rotation.id), "rotation module"},
        std::pair{std::string_view(emitter.scale.id), "scale module"},
        std::pair{std::string_view(emitter.forces.id), "forces module"},
        std::pair{std::string_view(emitter.color.id), "color module"},
        std::pair{std::string_view(emitter.renderCommon.id), "render common module"},
        std::pair{std::string_view(emitter.renderShape.id), "render shape module"},
    };
    for (const auto& [id, kind] : modules) {
        (void)RegisterId(id, kind, ids, diagnostics);
    }
}
void ValidateLayerKindAndEffects(const VfxEmitterData& emitter, std::unordered_set<std::string>& ids,
                                 std::vector<VfxDiagnostic>& diagnostics) {
    if (emitter.position.orientAlongPath && emitter.kind != VfxLayerKind::Shape && emitter.kind != VfxLayerKind::Group)
        AddError(diagnostics, "Vfx.PathOrientation", "Path orientation is supported by Shape and Group", emitter.id);
    if (emitter.effects.size() > kMaximumVfxEffectsPerLayer)
        AddError(diagnostics, "Vfx.TooManyEffects", "Layer exceeds the effect safety limit", emitter.id);
    for (const auto& effect : emitter.effects) {
        RegisterId(effect.id, "effect", ids, diagnostics);
        if (const auto error = ValidateMaterialEffect(effect); !error.empty())
            AddError(diagnostics, "Vfx.InvalidEffect", std::string(error), effect.id);
        if (emitter.kind == VfxLayerKind::Adjustment && !IsAdjustmentMaterialEffect(effect.kind))
            AddError(diagnostics, "Vfx.EffectDomain", "Effect is not supported by this layer type", effect.id);
        if (effect.kind == MaterialEffectKind::FlowMap) {
            if (effect.enabled && !emitter.renderCommon.flowMapTextureAssetGuid.IsValid())
                AddError(diagnostics, "Vfx.MissingFlowMap", "Assign an RG flow map in the layer texture slots",
                         effect.id);
            const auto overlaps = std::count_if(emitter.effects.begin(), emitter.effects.end(), [&](const auto& other) {
                return other.enabled && other.kind == MaterialEffectKind::FlowMap &&
                       (effect.textureTarget == MaterialEffectTextureTarget::Shared ||
                        other.textureTarget == MaterialEffectTextureTarget::Shared ||
                        other.textureTarget == effect.textureTarget);
            });
            if (effect.enabled && overlaps > 1)
                AddError(diagnostics, "Vfx.DuplicateFlowMap", "Use one Flow Map per texture target", effect.id);
        }
    }
    if (!emitter.effects.empty() && IsCustomVfxMaterial(emitter.renderCommon.materialMode))
        AddError(diagnostics, "Vfx.EffectMaterialConflict",
                 "Effect stacks use the layer texture; custom materials own their shader graph", emitter.id);
    if (!IsValidVfxHistory(emitter.history) ||
        (emitter.history.mode != VfxHistoryMode::None && emitter.kind != VfxLayerKind::Shape))
        AddError(diagnostics, "Vfx.InvalidHistory", "History requires a shape layer and bounded duration/sample count",
                 emitter.id);
    if (!TEXT::IsNamedEnum(kVfxLayerKindNames, emitter.kind)) {
        AddError(diagnostics, "Vfx.InvalidLayerKind", "unknown layer kind", emitter.id);
    }
}

void ValidateActivation(const VfxAssetData& asset, const VfxEmitterData& emitter,
                        std::vector<VfxDiagnostic>& diagnostics) {
    const VfxTransformData& transform = emitter.emitterTransform.transform;
    if (!IsFinite(transform.position) || !IsFinite(transform.rotationEulerDegrees) || !IsFinite(transform.scale) ||
        transform.scale.x == 0.0f || transform.scale.y == 0.0f || transform.scale.z == 0.0f) {
        AddError(diagnostics, "Vfx.InvalidEmitterTransform", "emitter transform must be finite with non-zero scale",
                 emitter.emitterTransform.id);
    }

    if (!LIMITS::kStartDelay.Allows(emitter.startDelay) || !LIMITS::kActiveDuration.Allows(emitter.activeDuration)) {
        AddError(diagnostics, "Vfx.InvalidEmitterActivation",
                 "emitter startDelay and activeDuration must be within "
                 "[0, 3600] seconds (startDelay, activeDuration)",
                 emitter.id);
    }
    if (IsFinite(emitter.startDelay) && IsFinite(emitter.activeDuration) &&
        (static_cast<double>(emitter.startDelay) > static_cast<double>(asset.durationSeconds) ||
         (emitter.activeDuration > 0.0f &&
          static_cast<double>(emitter.startDelay) + static_cast<double>(emitter.activeDuration) >
              static_cast<double>(asset.durationSeconds)))) {
        AddError(diagnostics, "Vfx.EmitterActivationOutsideAsset",
                 "emitter activation window must fit within asset duration", emitter.id);
    }
}

void ValidateAttachment(const VfxEmitterData& emitter, std::vector<VfxDiagnostic>& diagnostics) {
    if (!TEXT::IsNamedEnum(kVfxAttachmentModeNames, emitter.attachment.mode)) {
        AddError(diagnostics, "Vfx.InvalidAttachmentMode", "emitter attachment mode is invalid", emitter.attachment.id);
    }
    if (!TEXT::IsNamedEnum(kVfxFollowModeNames, emitter.attachment.follow)) {
        AddError(diagnostics, "Vfx.InvalidFollowMode", "emitter follow mode is invalid", emitter.attachment.id);
    }
    if (emitter.attachment.mode == VfxAttachmentMode::OwnerSocket && emitter.attachment.socketName.empty()) {
        AddError(diagnostics, "Vfx.MissingAttachmentSocket", "OwnerSocket attachment requires a socket name",
                 emitter.attachment.id);
    }
    if (emitter.attachment.socketName.size() > 256u || !IsFinite(emitter.attachment.offset.position) ||
        !IsFinite(emitter.attachment.offset.rotationEulerDegrees) || !IsFinite(emitter.attachment.offset.scale) ||
        emitter.attachment.offset.scale.x == 0.0f || emitter.attachment.offset.scale.y == 0.0f ||
        emitter.attachment.offset.scale.z == 0.0f) {
        AddError(diagnostics, "Vfx.InvalidAttachmentOffset", "attachment socket and local offset are invalid",
                 emitter.attachment.id);
    }
}

void ValidateSpawn(const VfxAssetData& asset, const VfxEmitterData& emitter, std::unordered_set<std::string>& ids,
                   std::vector<VfxDiagnostic>& diagnostics) {
    ValidateDistribution(emitter.basic.lifetime, emitter.basic.id, diagnostics);
    if (emitter.basic.lifetime.minimum <= 0.0f || !LIMITS::kLifetime.Allows(emitter.basic.lifetime.maximum)) {
        AddError(diagnostics, "Vfx.InvalidLifetime",
                 "particle lifetime must be within (0, 3600] (modules.basic.lifetime)", emitter.basic.id);
    }

    if (!LIMITS::kSpawnRate.Allows(emitter.spawn.ratePerSecond) ||
        !TEXT::IsNamedEnum(kVfxParticleCapacityModeNames, emitter.spawn.capacityMode) ||
        !LIMITS::kMaximumParticles.Allows(emitter.spawn.maximumParticles)) {
        AddError(diagnostics, "Vfx.InvalidSpawnModule",
                 "spawn rate (modules.spawn.ratePerSecond 0..1000000), burst count, or particle capacity "
                 "(modules.spawn.maximumParticles 1..65536) is invalid",
                 emitter.spawn.id);
    }
    if (emitter.spawn.burstTimeline.size() > kMaximumVfxProgramBurstKeys) {
        AddError(diagnostics, "Vfx.BurstTimelineLimit", "burst timeline exceeds the native VFX key budget",
                 emitter.spawn.id);
    }
    std::unordered_set<std::string> burstIds{};
    std::unordered_set<float> burstTimes{};
    for (const VfxBurstKeyData& key : emitter.spawn.burstTimeline) {
        (void)RegisterId(key.id, "burst key", ids, diagnostics);
        if (!burstIds.emplace(key.id).second) {
            AddError(diagnostics, "Vfx.DuplicateBurstKeyId", "burst key stable ID is duplicated", key.id);
        }
        if (!LIMITS::kBurstTime.Allows(key.time) || !LIMITS::kBurstCount.Allows(key.count)) {
            AddError(diagnostics, "Vfx.InvalidBurstKey", "burst key time/count is invalid", key.id);
        }
        const double effectiveActiveDuration =
            emitter.activeDuration > 0.0f
                ? static_cast<double>(emitter.activeDuration)
                : (std::max)(0.0, static_cast<double>(asset.durationSeconds) - static_cast<double>(emitter.startDelay));
        if (IsFinite(key.time) && key.time >= 0.0f && static_cast<double>(key.time) > effectiveActiveDuration) {
            AddError(diagnostics, "Vfx.BurstOutsideActivation", "burst key time exceeds the emitter active window",
                     key.id);
        }
        if (!burstTimes.emplace(key.time).second) {
            AddError(diagnostics, "Vfx.DuplicateBurstTime", "burst keys may not share the same time", key.id);
        }
        if (key.count > emitter.spawn.maximumParticles) {
            AddError(diagnostics, "Vfx.BurstCapacityExceeded", "burst count exceeds the emitter particle capacity",
                     key.id);
        }
    }
}

void ValidateMotionModules(const VfxEmitterData& emitter, std::unordered_set<std::string>& ids,
                           std::vector<VfxDiagnostic>& diagnostics) {
    ValidateDistribution(emitter.shape.radius, emitter.shape.id, diagnostics);
    const VfxShapeModuleData& shape = emitter.shape;
    if (shape.radius.minimum < 0.0f || shape.radius.maximum < 0.0f ||
        !LIMITS::kConeAngle.Allows(shape.coneAngleDegrees) || !IsFinite(shape.boxHalfExtents) ||
        !LIMITS::kBoxHalfExtents.Allows(shape.boxHalfExtents.x) ||
        !LIMITS::kBoxHalfExtents.Allows(shape.boxHalfExtents.y) ||
        !LIMITS::kBoxHalfExtents.Allows(shape.boxHalfExtents.z) ||
        !LIMITS::kCylinderHeight.Allows(shape.cylinderHeight) ||
        !LIMITS::kCircleInnerRadius.Allows(shape.circleInnerRadius) ||
        !LIMITS::kCircleArc.Allows(shape.circleArcDegrees) || !LIMITS::kEdgeLength.Allows(shape.edgeLength) ||
        (shape.type == VfxShapeType::Circle && shape.circleInnerRadius > shape.radius.minimum)) {
        AddError(
            diagnostics, "Vfx.InvalidShapeModule",
            "shape radius, cone angle (0..180), box half extents, cylinder height, circle inner radius, circle arc "
            "(0..360, exclusive of 0) or edge length is invalid (modules.shape)",
            shape.id);
    }

    ValidateDistribution(emitter.position.radialSpeed, emitter.position.id, diagnostics);
    ValidateAnimatedVec3(emitter.position.value, emitter.position.id, ids, diagnostics,
                         emitter.kind == VfxLayerKind::Particles ? RENDER3D::PARTICLES::kMaxParticleCurveKeys
                                                                 : kMaxVfxLayerCurveKeys);
    ValidateAnimatedVec3(emitter.rotation.eulerDegrees, emitter.rotation.id, ids, diagnostics,
                         emitter.kind == VfxLayerKind::Particles ? RENDER3D::PARTICLES::kMaxParticleCurveKeys
                                                                 : kMaxVfxLayerCurveKeys);
    ValidateAnimatedVec3(emitter.scale.value, emitter.scale.id, ids, diagnostics,
                         emitter.kind == VfxLayerKind::Particles ? RENDER3D::PARTICLES::kMaxParticleCurveKeys
                                                                 : kMaxVfxLayerCurveKeys);
    if (!RENDER3D::PARTICLES::IsValidParticleForceField(emitter.forces.field) || !IsFinite(emitter.forces.gravity) ||
        !LIMITS::kDrag.Allows(emitter.forces.drag) || !IsFinite(emitter.forces.collisionPlaneHeight) ||
        !LIMITS::kCollisionThickness.Allows(emitter.forces.collisionThickness) ||
        !LIMITS::kRestitution.Allows(emitter.forces.restitution) ||
        !LIMITS::kFriction.Allows(emitter.forces.friction) ||
        !LIMITS::kFluidFollow.Allows(emitter.forces.fluidFollow)) {
        AddError(diagnostics, "Vfx.InvalidForcesModule",
                 "particle gravity, drag (0..1000), collisionThickness (0.01..10), restitution/friction (0..1), "
                 "fluidFollow (0..30) or the force field is invalid (modules.forces)",
                 emitter.forces.id);
    }
    if (!LIMITS::kFluidSmoke.Allows(emitter.forces.fluidSmoke) ||
        !LIMITS::kFluidTemperature.Allows(emitter.forces.fluidTemperature) ||
        !LIMITS::kFluidCoupling.Allows(emitter.forces.fluidCoupling) ||
        !LIMITS::kFluidRadius.Allows(emitter.forces.fluidRadius)) {
        AddError(diagnostics, "Vfx.InvalidFluidInjection",
                 "particle fluid injection values are out of range (modules.forces fluidSmoke 0..1000, "
                 "fluidTemperature -64..64, fluidCoupling 0..60, fluidRadius 0.01..4)",
                 emitter.forces.id);
    }
    ValidateAnimatedColor(emitter.color.value, emitter.color.id, ids, diagnostics,
                          emitter.kind == VfxLayerKind::Particles ? RENDER3D::PARTICLES::kMaxParticleCurveKeys
                                                                  : kMaxVfxLayerCurveKeys);
}

void ValidateRenderMaterial(const VfxEmitterData& emitter, std::vector<VfxDiagnostic>& diagnostics) {
    if (!TEXT::IsNamedEnum(kVfxPostProcessModeNames, emitter.renderCommon.postProcessMode))
        AddError(diagnostics, "Vfx.InvalidPostProcessMode", "Unknown post-process mode", emitter.renderCommon.id);
    if (emitter.meshOutput.enabled && emitter.renderCommon.postProcessMode != VfxPostProcessMode::Scene)
        AddError(diagnostics, "Vfx.PreserveColorMeshOutput",
                 "PreserveColor requires procedural shape or particle output", emitter.renderCommon.id);
    if (!TEXT::IsNamedEnum(kVfxMaterialModeNames, emitter.renderCommon.materialMode)) {
        AddError(diagnostics, "Vfx.InvalidMaterialMode", "render material mode is invalid", emitter.renderCommon.id);
    }
    const bool validDepthMode = TEXT::IsNamedEnum(kVfxParticleDepthModeNames, emitter.renderCommon.depthMode);
    const bool validSoftIntersection =
        IsFinite(emitter.renderCommon.softIntersectionDistance) &&
        (emitter.renderCommon.depthMode != VfxParticleDepthMode::SoftIntersection ||
         LIMITS::kSoftIntersectionDistance.Allows(emitter.renderCommon.softIntersectionDistance));
    const bool validContactBias = IsFinite(emitter.renderCommon.depthBias) &&
                                  (emitter.renderCommon.depthMode != VfxParticleDepthMode::ContactSurface ||
                                   LIMITS::kDepthBias.Allows(emitter.renderCommon.depthBias));
    if (!validDepthMode || !validSoftIntersection || !validContactBias) {
        AddError(diagnostics, "Vfx.InvalidParticlePresentation",
                 "particle depth parameters are invalid (modules.renderCommon depthMode, softIntersectionDistance "
                 "0.001..10 with SoftIntersection, depthBias 0..0.02 with ContactSurface)",
                 emitter.renderCommon.id);
    }
    if (emitter.renderCommon.colorTextureAssetGuid.IsValid() &&
        !IsVfxBuiltinTextureAssetId(emitter.renderCommon.colorTextureAssetGuid.value) &&
        !IsValidAssetGuid(emitter.renderCommon.colorTextureAssetGuid.value)) {
        AddError(diagnostics, "Vfx.InvalidColorTextureGuid", "render color texture GUID is invalid",
                 emitter.renderCommon.id);
    }
    if (emitter.renderCommon.materialAssetGuid.IsValid() &&
        !IsValidAssetGuid(emitter.renderCommon.materialAssetGuid.value)) {
        AddError(diagnostics, "Vfx.InvalidMaterialGuid", "render material GUID is invalid", emitter.renderCommon.id);
    }
}

void ValidateParameterTracks(const VfxEmitterData& emitter, std::unordered_set<std::string>& ids,
                             std::vector<VfxDiagnostic>& diagnostics) {
    if (!emitter.animationTiming.IsValid())
        AddError(diagnostics, "Vfx.InvalidAnimationTiming", "Invalid animation time mapping", emitter.id);
    const auto animatable = GetVfxAnimatableParameters(emitter);
    std::unordered_set<std::string> targets;
    if (emitter.parameterTracks.size() > kMaxVfxParameterTracks)
        AddError(diagnostics, "Vfx.TrackLimit", "Too many layer parameter tracks", emitter.id);
    for (const auto& track : emitter.parameterTracks) {
        RegisterId(track.id, "parameter track", ids, diagnostics);
        ValidateCurve(track.curve, track.id, ids, diagnostics, kMaxVfxLayerCurveKeys);
        const auto parameter = std::find_if(animatable.begin(), animatable.end(), [&](const auto& p) {
            return p.targetId == track.targetId && p.propertyId == track.propertyId;
        });
        if (parameter == animatable.end() || !targets.emplace(track.targetId + "/" + track.propertyId).second ||
            track.curve.randomOffset.minimum != 0 || track.curve.randomOffset.maximum != 0) {
            AddError(diagnostics, "Vfx.InvalidParameterTrack", "Unknown, duplicate or randomized layer parameter",
                     track.id);
            continue;
        }
        for (const auto& key : track.curve.keys)
            if (key.value < parameter->minimum || key.value > parameter->maximum)
                AddError(diagnostics, "Vfx.ParameterRange", "Animated value is outside the parameter range", key.id);
    }
}

void ValidateRenderShape(const VfxEmitterData& emitter, std::vector<VfxDiagnostic>& diagnostics) {
    const uint64_t flipbookCellCount = static_cast<uint64_t>(emitter.renderCommon.flipbookColumns) *
                                       static_cast<uint64_t>(emitter.renderCommon.flipbookRows);
    if (!LIMITS::kFlipbookColumns.Allows(emitter.renderCommon.flipbookColumns) ||
        !LIMITS::kFlipbookRows.Allows(emitter.renderCommon.flipbookRows) ||
        !LIMITS::kFlipbookFrameCount.Allows(emitter.renderCommon.flipbookFrameCount) ||
        emitter.renderCommon.flipbookFrameCount > flipbookCellCount ||
        !LIMITS::kFlipbookFramesPerSecond.Allows(emitter.renderCommon.flipbookFramesPerSecond)) {
        AddError(diagnostics, "Vfx.InvalidFlipbook",
                 "flipbook layout or playback rate is invalid (modules.renderCommon flipbookColumns/Rows 1..64, "
                 "flipbookFrameCount 1..columns*rows, flipbookFramesPerSecond 0..240)",
                 emitter.renderCommon.id);
    }
    if (!TEXT::IsNamedEnum(kVfxBillboardModeNames, emitter.renderShape.billboardMode)) {
        AddError(diagnostics, "Vfx.InvalidBillboardMode", "sprite orientation mode is invalid", emitter.renderShape.id);
    }
    if (!TEXT::IsNamedEnum(kVfxRenderShapeTypeNames, emitter.renderShape.type) ||
        !LIMITS::kRibbonWidth.Allows(emitter.renderShape.ribbonWidth) ||
        !IsFinite(emitter.renderShape.ringOuterRadius) ||
        !LIMITS::kRingInnerRadius.Allows(emitter.renderShape.ringInnerRadius) ||
        emitter.renderShape.ringOuterRadius < emitter.renderShape.ringInnerRadius ||
        !IsFinite(emitter.renderShape.ringStartAngleDegrees) || !IsFinite(emitter.renderShape.ringEndAngleDegrees)) {
        AddError(
            diagnostics, "Vfx.InvalidRenderGeometry",
            "Geometry requires a known shape, finite angles, non-negative width, and outer radius >= inner radius >= 0 "
            "(modules.renderShape type, ribbonWidth, ringInnerRadius, ringOuterRadius, ringStart/EndAngleDegrees)",
            emitter.renderShape.id);
    }
    if (!LIMITS::kRibbonSegments.Allows(emitter.renderShape.ribbonSegmentCount) ||
        !LIMITS::kRingSegments.Allows(emitter.renderShape.ringSegmentCount)) {
        AddError(diagnostics, "Vfx.InvalidRenderShapeSegments",
                 "ribbon/ring segment count exceeds the mesh shader "
                 "contract (modules.renderShape ribbonSegmentCount 2..64, ringSegmentCount 3..64)",
                 emitter.renderShape.id);
    }
    if (!TEXT::IsNamedEnum(kVfxShapeUvModeNames, emitter.renderShape.uvMode) ||
        (emitter.renderShape.uvMode == VfxShapeUvMode::WorldLength && emitter.renderShape.uvTileLength <= 0.0f) ||
        !LIMITS::kUvTileLength.Allows(emitter.renderShape.uvTileLength) ||
        !LIMITS::kUvTiling.Allows(emitter.renderShape.uvTilingU) ||
        !LIMITS::kUvTiling.Allows(emitter.renderShape.uvTilingV) || !IsFinite(emitter.renderShape.uvRotationDegrees)) {
        AddError(diagnostics, "Vfx.InvalidShapeUvContract",
                 "UV contract requires a known mode, a positive V tile "
                 "count, tile extent within 64, and finite rotation (modules.renderShape uvMode, uvTileLength -64..64 "
                 "and >0 with WorldLength, uvTilingU/V 0..64 exclusive of 0, uvRotationDegrees)",
                 emitter.renderShape.id);
    }
    if (!IsFinite(emitter.anchor)) {
        AddError(diagnostics, "Vfx.InvalidAnchor", "layer anchor must be finite", emitter.id);
    }
}

void ValidateConnectAndMeshOutput(const VfxAssetData& asset, const VfxEmitterData& emitter,
                                  std::vector<VfxDiagnostic>& diagnostics) {
    // 接続ターゲット: 範囲と、参照先レイヤーの存在を検証する。
    const VfxConnectTargetData& connect = emitter.connectTarget;
    if (connect.mode != VfxConnectTargetMode::None) {
        if (!IsFinite(connect.localPosition.x) || !IsFinite(connect.localPosition.y) ||
            !IsFinite(connect.localPosition.z) || !LIMITS::kConnectPivot.Allows(connect.pivot) ||
            !LIMITS::kConnectLengthScale.Allows(connect.lengthScale) ||
            !LIMITS::kConnectOffset.Allows(connect.startOffset) || !LIMITS::kConnectOffset.Allows(connect.endOffset)) {
            AddError(diagnostics, "Vfx.InvalidConnectTarget",
                     "connect target values are invalid (connectTarget pivot 0..1, lengthScale >= 0, startOffset and "
                     "endOffset >= 0)",
                     emitter.id);
        }
        if (connect.mode == VfxConnectTargetMode::LayerOrigin) {
            const bool targetExists =
                std::any_of(asset.emitters.begin(), asset.emitters.end(), [&connect](const VfxEmitterData& candidate) {
                    return candidate.id == connect.targetLayerId;
                });
            if (!targetExists) {
                AddError(diagnostics, "Vfx.MissingConnectTarget", "connect target layer does not exist", emitter.id);
            }
        }
    }

    // Mesh 出力は有効ならモデル素材が必須。参照が欠けたまま
    // 実行すると、そのレイヤーは何も描かないまま消える。
    if (emitter.meshOutput.enabled && !emitter.meshOutput.meshAssetGuid.IsValid()) {
        AddError(diagnostics, "Vfx.MissingMeshAsset", "mesh output requires a model asset", emitter.id);
    }
    if (emitter.meshOutput.enabled) {
        if (emitter.kind != VfxLayerKind::Shape || !emitter.effects.empty() ||
            emitter.history.mode != VfxHistoryMode::None) {
            AddError(
                diagnostics, "Vfx.UnsupportedMeshLayer",
                "Model output requires a shape layer and uses model/custom materials; particle effect stacks and history are not supported",
                emitter.id);
        }
        diagnostics.push_back(
            {VfxDiagnosticSeverity::Warning, "Vfx.MeshMaterialOwnership",
             "Model output supports layer transforms and model/custom materials. Layer tint, opacity and particle material curves are not applied to model surfaces.",
             emitter.id});
    }
}

// 事件で生成する層：元は別の粒子層、自分は世界空間の粒子層、数と割合は範囲の中。
void ValidateParticleEvents(const VfxEmitterData& emitter,
                            const std::unordered_map<std::string, const VfxEmitterData*>& emitters,
                            std::vector<VfxDiagnostic>& diagnostics) {
    const VfxSpawnModuleData& spawn = emitter.spawn;
    if (spawn.eventSourceLayerId.empty())
        return;
    const auto source = emitters.find(spawn.eventSourceLayerId);
    if (source == emitters.end() || source->second->kind != VfxLayerKind::Particles ||
        spawn.eventSourceLayerId == emitter.id)
        AddError(diagnostics, "Vfx.InvalidEventSource", "particle events must come from another particle layer",
                 emitter.id);
    if (emitter.kind != VfxLayerKind::Particles || emitter.basic.localSimulation)
        AddError(diagnostics, "Vfx.InvalidEventLayer",
                 "a layer spawned from particle events must be world-space particles", emitter.id);
    if (!TEXT::IsNamedEnum(kVfxParticleEventKindNames, spawn.eventKind) ||
        !LIMITS::kParticlesPerEvent.Allows(spawn.particlesPerEvent) ||
        !LIMITS::kInheritVelocity.Allows(spawn.inheritVelocity) ||
        !LIMITS::kMinimumImpactSpeed.Allows(spawn.minimumImpactSpeed))
        AddError(diagnostics, "Vfx.InvalidEventSpawn",
                 "particle event spawn values are outside their ranges (modules.spawn particlesPerEvent 1..16, "
                 "inheritVelocity 0..2, minimumImpactSpeed 0..100)",
                 emitter.id);
}

void ValidateSpecialOutputs(const VfxEmitterData& emitter, std::unordered_set<std::string>& ids,
                            std::vector<VfxDiagnostic>& diagnostics) {
    if (emitter.specialOutputs.size() > kMaximumVfxProgramSpecialOutputs) {
        AddError(diagnostics, "Vfx.SpecialOutputLimit", "special output count exceeds the native VFX budget",
                 emitter.id);
    }
    std::unordered_set<std::string> specialOutputIds{};
    for (const VfxSpecialOutputData& output : emitter.specialOutputs) {
        (void)RegisterId(output.id, "special output", ids, diagnostics);
        if (!specialOutputIds.emplace(output.id).second) {
            AddError(diagnostics, "Vfx.DuplicateSpecialOutputId", "special output stable ID is duplicated", output.id);
        }
        if (!TEXT::IsNamedEnum(kVfxSpecialOutputTypeNames, output.type)) {
            AddError(diagnostics, "Vfx.InvalidSpecialOutputType", "special output type is invalid", output.id);
        }
        if (IsRetiredVfxSpecialOutputType(output.type)) {
            // 廃止した出力は読み込みも保存もできるが、画面には出ない。廃止そのものは警告でありエラーにしない。
            // コンパイルはこの出力をプログラムへ入れずに捨てる。値の範囲の検証は今まで通り下で行う。
            diagnostics.push_back({VfxDiagnosticSeverity::Warning, "Vfx.RetiredSpecialOutput",
                                   "special output '" + output.id + "' (" + std::string(ToString(output.type)) +
                                       ") was retired and is not rendered; it is dropped when the effect is compiled",
                                   output.id});
        }
        if (output.type == VfxSpecialOutputType::Light && output.light.followFluidGlow &&
            emitter.kind != VfxLayerKind::Fluid) {
            AddError(diagnostics, "Vfx.FluidGlowLightOutsideDomain",
                     "a light that follows the fluid glow must be on a fluid domain layer", output.id);
        }
        if (!IsValidVfxSpecialOutputProfile(output)) {
            const bool light = output.type == VfxSpecialOutputType::Light;
            AddError(diagnostics, light ? "Vfx.InvalidLightOutput" : "Vfx.InvalidSpecialOutputProfile",
                     light ? "light output profile is invalid" : "special output profile contains invalid values",
                     output.id);
        }
    }
}

void ValidateInputLinks(const VfxEmitterData& emitter, const std::unordered_map<std::string, VfxValueType>& inputTypes,
                        std::unordered_set<std::string>& ids, std::vector<VfxDiagnostic>& diagnostics) {
    std::unordered_set<std::string> inputLinkTargets{};
    for (const VfxInputLinkData& link : emitter.inputLinks) {
        (void)RegisterId(link.id, "input link", ids, diagnostics);
        const std::string targetKey =
            link.target.emitterId + "\n" + link.target.moduleId + "\n" + link.target.propertyId;
        if (!inputLinkTargets.emplace(targetKey).second) {
            AddError(diagnostics, "Vfx.DuplicateInputTarget", "only one input link may bind a runtime property",
                     link.id);
        }
        const auto input = inputTypes.find(link.inputId);
        if (input == inputTypes.end()) {
            AddError(diagnostics, "Vfx.MissingInput", "input link references an unknown exposed input", link.id);
        }
        const VfxPropertySchema* schema = ResolveVfxPropertySchema(emitter, link.target);
        if (schema == nullptr) {
            AddError(diagnostics, "Vfx.UnknownPropertyAddress", "input link target does not resolve to a VFX property",
                     link.id);
        } else if (!schema->bindable || !schema->runtimeMutable) {
            AddError(diagnostics, "Vfx.PropertyNotBindable", "input link target is not runtime bindable", link.id);
        } else if (input != inputTypes.end() && !IsVfxInputTypeCompatible(input->second, *schema)) {
            AddError(diagnostics, "Vfx.InputTypeMismatch", "input type is incompatible with the target property",
                     link.id);
        }
        if (!IsFinite(link.scale) || !IsFinite(link.bias)) {
            AddError(diagnostics, "Vfx.InvalidInputLink", "input link scale and bias must be finite", link.id);
        }
    }
}

void ValidateComposition(const VfxAssetData& asset,
                         const std::unordered_map<std::string, const VfxEmitterData*>& emitters,
                         std::vector<VfxDiagnostic>& diagnostics) {
    const bool hasComposition = std::any_of(asset.emitters.begin(), asset.emitters.end(), [](const auto& layer) {
        return layer.kind == VfxLayerKind::Adjustment || !layer.matte.sourceLayerId.empty() || layer.matte.sourceOnly;
    });
    const bool requiresScreenComposition =
        std::any_of(asset.emitters.begin(), asset.emitters.end(), [](const auto& layer) {
            return !layer.matte.sourceLayerId.empty() || layer.matte.sourceOnly ||
                   std::any_of(layer.effects.begin(), layer.effects.end(), [](const auto& effect) {
                       return effect.enabled && effect.space == MaterialEffectSpace::LayerUv;
                   });
        });
    const VfxEmitterData* firstContent = nullptr;
    for (const VfxEmitterData& emitter : asset.emitters) {
        if (requiresScreenComposition &&
            (emitter.kind == VfxLayerKind::Particles || emitter.kind == VfxLayerKind::Shape)) {
            if (firstContent && firstContent->renderCommon.postProcessMode != emitter.renderCommon.postProcessMode)
                AddError(
                    diagnostics, "Vfx.MixedCompositionPostProcessMode",
                    "Track matte and LayerUv compositions require the same post-process mode on all content layers",
                    emitter.renderCommon.id);
            firstContent = &emitter;
        }
        if (!emitter.matte.sourceLayerId.empty()) {
            const auto source = emitters.find(emitter.matte.sourceLayerId);
            if (source == emitters.end() || source->second == &emitter ||
                source->second->parentEmitterId != emitter.parentEmitterId ||
                source->second->kind == VfxLayerKind::Adjustment)
                AddError(diagnostics, "Vfx.InvalidMatte",
                         "Matte requires another content/group layer in the same group", emitter.id);
            std::unordered_set<std::string> visited{emitter.id};
            auto current = &emitter;
            while (!current->matte.sourceLayerId.empty()) {
                if (!visited.insert(current->matte.sourceLayerId).second) {
                    AddError(diagnostics, "Vfx.MatteCycle", "Track matte dependency contains a cycle", emitter.id);
                    break;
                }
                const auto next = emitters.find(current->matte.sourceLayerId);
                if (next == emitters.end())
                    break;
                current = next->second;
            }
        }
        if (emitter.kind == VfxLayerKind::Adjustment && !emitter.matte.sourceLayerId.empty())
            AddError(diagnostics, "Vfx.AdjustmentMatte",
                     "Use local effect masks on adjustment layers; track mattes belong on content or groups",
                     emitter.id);
        if (emitter.kind == VfxLayerKind::Adjustment && emitter.matte.sourceOnly)
            AddError(diagnostics, "Vfx.InvalidMatteSource", "Adjustment layers cannot be matte-only sources",
                     emitter.id);
        if (hasComposition && emitter.meshOutput.enabled)
            AddError(diagnostics, "Vfx.CompositionMeshOutput",
                     "Adjustment compositions currently require procedural shape or particle layers", emitter.id);
        if (hasComposition) {
            const VfxEmitterData* parent = &emitter;
            size_t depth = 0;
            while (!parent->parentEmitterId.empty() && depth < 8) {
                const auto found = emitters.find(parent->parentEmitterId);
                if (found == emitters.end())
                    break;
                parent = found->second;
                ++depth;
                if (parent->kind == VfxLayerKind::Adjustment)
                    AddError(diagnostics, "Vfx.AdjustmentParent", "Adjustment layers cannot contain child layers",
                             emitter.id);
            }
            if (depth >= 8)
                AddError(diagnostics, "Vfx.CompositionDepth",
                         "Adjustment compositions support at most eight nested scopes", emitter.id);
        }
        if (!emitter.parentEmitterId.empty() && !emitters.contains(emitter.parentEmitterId)) {
            AddError(diagnostics, "Vfx.MissingParentEmitter", "emitter parent does not exist", emitter.id);
        }
    }
}

void ValidateHierarchyCycles(const VfxAssetData& asset,
                             const std::unordered_map<std::string, const VfxEmitterData*>& emitters,
                             std::vector<VfxDiagnostic>& diagnostics) {
    enum class Visit : uint8_t { None, Active, Complete };
    std::unordered_map<std::string, Visit> visits{};
    std::function<void(const VfxEmitterData&)> visit = [&](const VfxEmitterData& emitter) {
        Visit& state = visits[emitter.id];
        if (state == Visit::Complete) {
            return;
        }
        if (state == Visit::Active) {
            AddError(diagnostics, "Vfx.EmitterCycle", "emitter hierarchy contains a cycle", emitter.id);
            return;
        }
        state = Visit::Active;
        const auto parent = emitters.find(emitter.parentEmitterId);
        if (parent != emitters.end()) {
            visit(*parent->second);
        }
        state = Visit::Complete;
    };
    for (const VfxEmitterData& emitter : asset.emitters) {
        visit(emitter);
    }
}

// 流体層：域は他の域の中に置かない、源は域の下（群は挟んでよい）、数は GPU の表の上限まで、値は字段表の範囲。
// 流体層は効果・メッシュ出力・特殊出力・履歴・マットを使わない（描画は体積の步进が受け持つ）。
void ValidateFluidLayers(const VfxAssetData& asset,
                         const std::unordered_map<std::string, const VfxEmitterData*>& emitters,
                         std::unordered_set<std::string>& ids, std::vector<VfxDiagnostic>& diagnostics) {
    namespace FLUID = RENDER3D::FLUID;
    const auto find = [&emitters](const std::string& id) -> const VfxEmitterData* {
        const auto found = emitters.find(id);
        return found == emitters.end() ? nullptr : found->second;
    };
    std::unordered_map<const VfxEmitterData*, uint32_t> sourcesPerDomain{};
    uint32_t domains = 0u;
    for (const VfxEmitterData& emitter : asset.emitters) {
        if (emitter.kind != VfxLayerKind::Fluid && emitter.kind != VfxLayerKind::FluidSource)
            continue;
        // 流体域の層は Light 出力だけを持てる（火が自分の発光で周りを照らす）。流体源の層は特殊出力を持てない。
        const bool lightsOnly =
            emitter.kind == VfxLayerKind::Fluid &&
            std::all_of(emitter.specialOutputs.begin(), emitter.specialOutputs.end(),
                        [](const VfxSpecialOutputData& output) { return output.type == VfxSpecialOutputType::Light; });
        if (!emitter.effects.empty() || emitter.meshOutput.enabled ||
            (!emitter.specialOutputs.empty() && !lightsOnly) || emitter.history.mode != VfxHistoryMode::None ||
            !emitter.matte.sourceLayerId.empty() || emitter.matte.sourceOnly)
            AddError(diagnostics, "Vfx.FluidLayerFeature",
                     "Fluid layers take no effects, mesh output, history or track mattes; only fluid domains take "
                     "special outputs, and only light outputs",
                     emitter.id);
        const VfxEmitterData* domain = FindVfxFluidDomainLayer(emitter, find);
        if (emitter.kind == VfxLayerKind::Fluid) {
            ++domains;
            (void)RegisterId(emitter.fluidDomain.id, "fluid domain module", ids, diagnostics);
            const FLUID::FluidDomainSettings& settings = emitter.fluidDomain;
            if (JSONFIELDS::Sanitize(settings, FLUID::kFluidDomainSettingsFields) != settings)
                AddError(diagnostics, "Vfx.FluidDomainRange", "Fluid domain values are outside their ranges",
                         emitter.fluidDomain.id);
            if (domain != nullptr)
                AddError(diagnostics, "Vfx.NestedFluidDomain", "A fluid domain cannot be placed inside another",
                         emitter.id);
            continue;
        }
        (void)RegisterId(emitter.fluidSource.id, "fluid source module", ids, diagnostics);
        const FLUID::FluidSourceSettings& settings = emitter.fluidSource;
        if (JSONFIELDS::Sanitize(settings, FLUID::kFluidSourceSettingsFields) != settings)
            AddError(diagnostics, "Vfx.FluidSourceRange", "Fluid source values are outside their ranges",
                     emitter.fluidSource.id);
        // 域の外の流体源（流体注入层）は場面の域へ注入するので数えない。域自身の力場が表の一つを使う。
        if (domain != nullptr && ++sourcesPerDomain[domain] >= FLUID::kMaximumFluidSourcesPerDomain)
            AddError(diagnostics, "Vfx.FluidSourceBudget", "Fluid domain has too many sources", emitter.id);
    }
    if (domains > FLUID::kMaximumFluidDomainsPerAsset)
        AddError(diagnostics, "Vfx.FluidDomainBudget", "VFX asset has too many fluid domains");
}

} // namespace

std::vector<VfxDiagnostic> ValidateVfxAsset(const VfxAssetData& asset) {
    std::vector<VfxDiagnostic> diagnostics{};
    if (asset.version != kVfxSourceVersion) {
        AddError(diagnostics, "Vfx.UnsupportedVersion",
                 "unsupported VFX source version " + std::to_string(asset.version));
    }
    if (asset.name.empty()) {
        AddError(diagnostics, "Vfx.MissingName", "VFX asset name is empty");
    }
    if (!IsFinite(asset.durationSeconds) || asset.durationSeconds <= 0.0f || asset.durationSeconds > 3600.0f) {
        AddError(diagnostics, "Vfx.InvalidDuration", "durationSeconds must be within (0, 3600]");
    }
    if (asset.emitters.empty()) {
        AddError(diagnostics, "Vfx.MissingEmitter", "VFX asset requires at least one emitter");
    }
    if (asset.emitters.size() > kMaximumVfxProgramEmitters) {
        AddError(diagnostics, "Vfx.EmitterBudgetExceeded", "emitter count exceeds the native VFX program budget");
    }

    std::unordered_set<std::string> ids{};
    std::unordered_map<std::string, VfxValueType> inputTypes{};
    for (const VfxExposedInputData& input : asset.inputs) {
        (void)RegisterId(input.id, "exposed input", ids, diagnostics);
        if (input.name.empty()) {
            AddError(diagnostics, "Vfx.MissingInputName", "exposed input name is empty", input.id);
        }
        if (input.defaultValue.type != input.type || !input.defaultValue.IsFinite()) {
            AddError(diagnostics, "Vfx.InvalidInputDefault", "exposed input default value does not match its type",
                     input.id);
        }
        inputTypes.emplace(input.id, input.type);
    }

    std::unordered_map<std::string, const VfxEmitterData*> emitters{};
    for (const VfxEmitterData& emitter : asset.emitters) {
        ValidateLayerKindAndEffects(emitter, ids, diagnostics);
        (void)RegisterId(emitter.id, "emitter", ids, diagnostics);
        emitters.emplace(emitter.id, &emitter);
        if (emitter.name.empty()) {
            AddError(diagnostics, "Vfx.MissingEmitterName", "emitter name is empty", emitter.id);
        }
        RegisterModuleIds(emitter, ids, diagnostics);

        ValidateActivation(asset, emitter, diagnostics);
        ValidateAttachment(emitter, diagnostics);
        ValidateSpawn(asset, emitter, ids, diagnostics);
        ValidateMotionModules(emitter, ids, diagnostics);
        ValidateRenderMaterial(emitter, diagnostics);
        ValidateParameterTracks(emitter, ids, diagnostics);
        ValidateRenderShape(emitter, diagnostics);
        ValidateConnectAndMeshOutput(asset, emitter, diagnostics);
        ValidateSpecialOutputs(emitter, ids, diagnostics);
        ValidateInputLinks(emitter, inputTypes, ids, diagnostics);
        ValidateParticleEvents(emitter, emitters, diagnostics);
    }

    // maximumParticles は自動割当ての上限であり予約量ではない。
    // Shape/Group の実容量も異なるため、合計はコンパイル後の
    // ValidateVfxProgram が実際の simulation.capacity で判定する。

    ValidateComposition(asset, emitters, diagnostics);
    ValidateHierarchyCycles(asset, emitters, diagnostics);
    ValidateFluidLayers(asset, emitters, ids, diagnostics);
    return diagnostics;
}

bool HasVfxErrors(const std::vector<VfxDiagnostic>& diagnostics) noexcept {
    return std::any_of(diagnostics.begin(), diagnostics.end(), [](const VfxDiagnostic& diagnostic) {
        return diagnostic.severity == VfxDiagnosticSeverity::Error;
    });
}

namespace {
// 曲線の鍵の ID を探す。
std::string FindCurveKey(const VfxCurveData& curve, std::string_view id, const std::string& path) {
    for (size_t index = 0; index < curve.keys.size(); ++index)
        if (curve.keys[index].id == id)
            return path + ".keys[" + std::to_string(index) + "]";
    return {};
}

std::string FindAnimatedVec3Subject(const VfxAnimatedVec3Data& value, std::string_view id, const std::string& path) {
    const std::pair<const VfxCurveData*, const char*> curves[]{
        {&value.curve.x, ".curve.x"}, {&value.curve.y, ".curve.y"}, {&value.curve.z, ".curve.z"}};
    for (const auto& [curve, suffix] : curves)
        if (std::string found = FindCurveKey(*curve, id, path + suffix); !found.empty())
            return found;
    return {};
}
} // namespace

std::string LocateVfxSubject(const VfxAssetData& asset, std::string_view subjectId) {
    if (subjectId.empty())
        return {};
    for (size_t index = 0; index < asset.inputs.size(); ++index)
        if (asset.inputs[index].id == subjectId)
            return "inputs[" + std::to_string(index) + "]";
    for (size_t index = 0; index < asset.emitters.size(); ++index) {
        const VfxEmitterData& emitter = asset.emitters[index];
        const std::string layer = "emitters[" + std::to_string(index) + "]";
        if (emitter.id == subjectId)
            return layer;
        const std::pair<std::string_view, const char*> modules[]{{emitter.basic.id, "basic"},
                                                                 {emitter.emitterTransform.id, "emitterTransform"},
                                                                 {emitter.attachment.id, "attachment"},
                                                                 {emitter.spawn.id, "spawn"},
                                                                 {emitter.shape.id, "shape"},
                                                                 {emitter.position.id, "position"},
                                                                 {emitter.rotation.id, "rotation"},
                                                                 {emitter.scale.id, "scale"},
                                                                 {emitter.forces.id, "forces"},
                                                                 {emitter.color.id, "color"},
                                                                 {emitter.renderCommon.id, "renderCommon"},
                                                                 {emitter.renderShape.id, "renderShape"},
                                                                 {emitter.fluidDomain.id, "fluidDomain"},
                                                                 {emitter.fluidSource.id, "fluidSource"}};
        for (const auto& [id, name] : modules)
            if (!id.empty() && id == subjectId)
                return layer + ".modules." + name;
        for (size_t burst = 0; burst < emitter.spawn.burstTimeline.size(); ++burst)
            if (emitter.spawn.burstTimeline[burst].id == subjectId)
                return layer + ".modules.spawn.burstTimeline[" + std::to_string(burst) + "]";
        for (size_t stop = 0; stop < emitter.color.value.gradient.stops.size(); ++stop)
            if (emitter.color.value.gradient.stops[stop].id == subjectId)
                return layer + ".modules.color.value.gradient.stops[" + std::to_string(stop) + "]";
        for (const auto& [value, name] : {std::pair{&emitter.position.value, "position.value"},
                                          std::pair{&emitter.rotation.eulerDegrees, "rotation.eulerDegrees"},
                                          std::pair{&emitter.scale.value, "scale.value"}})
            if (std::string found = FindAnimatedVec3Subject(*value, subjectId, layer + ".modules." + name);
                !found.empty())
                return found;
        const std::pair<const VfxCurveData*, const char*> colorCurves[]{{&emitter.color.value.curve.r, "r"},
                                                                        {&emitter.color.value.curve.g, "g"},
                                                                        {&emitter.color.value.curve.b, "b"},
                                                                        {&emitter.color.value.curve.a, "a"}};
        for (const auto& [curve, name] : colorCurves)
            if (std::string found = FindCurveKey(*curve, subjectId, layer + ".modules.color.value.curve." + name);
                !found.empty())
                return found;
        for (size_t effect = 0; effect < emitter.effects.size(); ++effect) {
            const MaterialEffectStep& step = emitter.effects[effect];
            const std::string where = layer + ".effects[" + std::to_string(effect) + "]";
            if (step.id == subjectId)
                return where;
            for (size_t stop = 0; stop < step.colorStops.size(); ++stop)
                if (step.colorStops[stop].id == subjectId)
                    return where + ".colorStops[" + std::to_string(stop) + "]";
        }
        for (size_t output = 0; output < emitter.specialOutputs.size(); ++output)
            if (emitter.specialOutputs[output].id == subjectId)
                return layer + ".specialOutputs[" + std::to_string(output) + "]";
        for (size_t link = 0; link < emitter.inputLinks.size(); ++link)
            if (emitter.inputLinks[link].id == subjectId)
                return layer + ".inputLinks[" + std::to_string(link) + "]";
        for (size_t track = 0; track < emitter.parameterTracks.size(); ++track) {
            const std::string where = layer + ".parameterTracks[" + std::to_string(track) + "]";
            if (emitter.parameterTracks[track].id == subjectId)
                return where;
            if (std::string found = FindCurveKey(emitter.parameterTracks[track].curve, subjectId, where + ".curve");
                !found.empty())
                return found;
        }
    }
    return {};
}

void AppendVfxTextureColorSpaceDiagnostics(
    const VfxAssetData& asset,
    const std::function<std::optional<TextureAssetColorSpace>(const AssetGuid&)>& colorSpaceOf,
    std::vector<VfxDiagnostic>& diagnostics) {
    for (const VfxEmitterData& emitter : asset.emitters) {
        const VfxRenderCommonModuleData& render = emitter.renderCommon;
        const std::pair<const AssetGuid*, std::string_view> slots[]{
            {&render.maskTextureAssetGuid, "mask"},
            {&render.noiseTextureAssetGuid, "noise"},
            {&render.detailNoiseTextureAssetGuid, "detailNoise"},
            {&render.flowMapTextureAssetGuid, "flowMap"},
        };
        for (const auto& [guid, slot] : slots) {
            if (!guid->IsValid() || colorSpaceOf(*guid) != TextureAssetColorSpace::Srgb)
                continue;
            diagnostics.push_back({VfxDiagnosticSeverity::Warning, "Vfx.TextureColorSpace",
                                   "layer '" + emitter.name + "' " + std::string(slot) + " texture " + guid->value +
                                       " is imported as sRGB, but this slot reads data; set the texture's colorSpace "
                                       "to Linear (usage Mask) so thresholds and directions are not gamma-skewed",
                                   emitter.id});
        }
    }
}

void AppendVfxTextureColorSpaceDiagnostics(const VfxAssetData& asset, const AssetDatabase& database,
                                           std::vector<VfxDiagnostic>& diagnostics) {
    AppendVfxTextureColorSpaceDiagnostics(
        asset,
        [&database](const AssetGuid& guid) -> std::optional<TextureAssetColorSpace> {
            const AssetRecord* texture = database.FindByGuid(guid);
            if (texture == nullptr || texture->type != AssetType::Texture)
                return std::nullopt;
            return ASSETS::IMPORT_POLICY::ResolveTextureImportSettings(texture->sourcePath,
                                                                       texture->meta.importSettingsJson)
                .colorSpace;
        },
        diagnostics);
}

} // namespace HIKARI::VFX

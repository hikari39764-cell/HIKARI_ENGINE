#pragma once

#include <cstdint>
#include <array>
#include <span>
#include <string_view>
#include <utility>

#include "Assets/Vfx/HIKARI_VfxAssetData.h"
#include "Core/Text/HIKARI_EnumNames.h"

namespace HIKARI::VFX {

enum class VfxModuleKind : uint8_t {
    Basic,
    EmitterTransform,
    Attachment,
    Spawn,
    Shape,
    Position,
    Rotation,
    Scale,
    Forces,
    Color,
    RenderCommon,
    RenderShape,
    FluidSource,
};

enum class VfxRuntimeBindingSemantic : uint8_t {
    EmitterEnabled,
    SpawnRateMultiplier,
    RadialSpeedMultiplier,
    ScaleMultiplier,
    GravityMultiplier,
    ColorMultiplier,
    RingInnerRadius,
    RingOuterRadius,
    RingStartAngleDegrees,
    RingEndAngleDegrees,
    FluidTemperatureMultiplier,
    FluidTurbulenceMultiplier,
    FluidShapeFillMultiplier,
};

inline constexpr TEXT::EnumName<VfxRuntimeBindingSemantic> kVfxRuntimeBindingNames[]{
    {VfxRuntimeBindingSemantic::EmitterEnabled, "EmitterEnabled"},
    {VfxRuntimeBindingSemantic::SpawnRateMultiplier, "SpawnRateMultiplier"},
    {VfxRuntimeBindingSemantic::RadialSpeedMultiplier, "RadialSpeedMultiplier"},
    {VfxRuntimeBindingSemantic::ScaleMultiplier, "ScaleMultiplier"},
    {VfxRuntimeBindingSemantic::GravityMultiplier, "GravityMultiplier"},
    {VfxRuntimeBindingSemantic::ColorMultiplier, "ColorMultiplier"},
    {VfxRuntimeBindingSemantic::RingInnerRadius, "RingInnerRadius"},
    {VfxRuntimeBindingSemantic::RingOuterRadius, "RingOuterRadius"},
    {VfxRuntimeBindingSemantic::RingStartAngleDegrees, "RingStartAngleDegrees"},
    {VfxRuntimeBindingSemantic::RingEndAngleDegrees, "RingEndAngleDegrees"},
    {VfxRuntimeBindingSemantic::FluidTemperatureMultiplier, "FluidTemperatureMultiplier"},
    {VfxRuntimeBindingSemantic::FluidTurbulenceMultiplier, "FluidTurbulenceMultiplier"},
    {VfxRuntimeBindingSemantic::FluidShapeFillMultiplier, "FluidShapeFillMultiplier"},
};

struct VfxPropertyRange {
    bool hasMinimum = false;
    bool hasMaximum = false;
    float minimum = 0.0f;
    float maximum = 0.0f;
};

struct VfxPropertySchema {
    VfxModuleKind moduleKind = VfxModuleKind::Basic;
    std::string_view propertyId{};
    std::string_view displayKey{};
    VfxValueType valueType = VfxValueType::Float;
    bool bindable = false;
    bool runtimeMutable = false;
    VfxRuntimeBindingSemantic runtimeSemantic = VfxRuntimeBindingSemantic::EmitterEnabled;
    VfxPropertyRange range{};
    std::string_view units{};
    // 英語一文の説明（バインドした値がどう画面に効くか）。能力一覧が読む。
    std::string_view description{};
};

inline bool IsVfxInputTypeCompatible(VfxValueType inputType, VfxValueType propertyType) noexcept {
    if (inputType == propertyType) {
        return true;
    }
    if (propertyType == VfxValueType::Float) {
        return inputType == VfxValueType::Int;
    }
    if (propertyType == VfxValueType::Color) {
        return inputType == VfxValueType::Float4;
    }
    return false;
}

inline bool IsVfxInputTypeCompatible(VfxValueType inputType, const VfxPropertySchema& property) noexcept {
    return IsVfxInputTypeCompatible(inputType, property.valueType);
}

inline constexpr std::array<VfxPropertySchema, 13u> kVfxPropertySchemas{
    VfxPropertySchema{
        VfxModuleKind::Basic,
        "enabled",
        "vfx.property.enabled",
        VfxValueType::Bool,
        true,
        true,
        VfxRuntimeBindingSemantic::EmitterEnabled,
        {},
        {},
        "Switches the layer on or off at runtime; a disabled layer draws and spawns nothing.",
    },
    VfxPropertySchema{
        VfxModuleKind::Spawn,
        "rateMultiplier",
        "vfx.property.spawn_rate_multiplier",
        VfxValueType::Float,
        true,
        true,
        VfxRuntimeBindingSemantic::SpawnRateMultiplier,
        {true, true, 0.0f, 1024.0f},
        "multiplier",
        "Multiplies the particle spawn rate and burst counts (2 = twice as many particles, 0 = none).",
    },
    VfxPropertySchema{
        VfxModuleKind::Position,
        "radialSpeedMultiplier",
        "vfx.property.radial_speed_multiplier",
        VfxValueType::Float,
        true,
        true,
        VfxRuntimeBindingSemantic::RadialSpeedMultiplier,
        {true, true, 0.0f, 1024.0f},
        "multiplier",
        "Multiplies the outward launch speed of new particles (2 = they fly twice as fast and twice as far).",
    },
    VfxPropertySchema{
        VfxModuleKind::Scale,
        "valueMultiplier",
        "vfx.property.scale_multiplier",
        VfxValueType::Float,
        true,
        true,
        VfxRuntimeBindingSemantic::ScaleMultiplier,
        {true, true, 0.0f, 1024.0f},
        "multiplier",
        "Multiplies the size of the layer's particles or shape (2 = twice as large in every axis).",
    },
    VfxPropertySchema{
        VfxModuleKind::Forces,
        "gravityMultiplier",
        "vfx.property.gravity_multiplier",
        VfxValueType::Float,
        true,
        true,
        VfxRuntimeBindingSemantic::GravityMultiplier,
        {true, true, -1024.0f, 1024.0f},
        "multiplier",
        "Multiplies the layer's gravity vector (negative flips it, 0 removes it); on fluid layers it scales the wind force.",
    },
    VfxPropertySchema{
        VfxModuleKind::Color,
        "valueMultiplier",
        "vfx.property.color_multiplier",
        VfxValueType::Color,
        true,
        true,
        VfxRuntimeBindingSemantic::ColorMultiplier,
        {true, true, 0.0f, 64.0f},
        "multiplier",
        "Multiplies the layer colour (rgba, linear); values above 1 push it into HDR and brighten it.",
    },
    VfxPropertySchema{
        VfxModuleKind::RenderShape,
        "ringInnerRadius",
        "vfx.property.ring_inner_radius",
        VfxValueType::Float,
        true,
        true,
        VfxRuntimeBindingSemantic::RingInnerRadius,
        {true, false, 0.f, 0.f},
        "meters",
        "Inner radius of a Ring layer in its unit circle (scaled by the layer scale); raising it thins the band, and it never exceeds the outer radius."},
    VfxPropertySchema{
        VfxModuleKind::RenderShape,
        "ringOuterRadius",
        "vfx.property.ring_outer_radius",
        VfxValueType::Float,
        true,
        true,
        VfxRuntimeBindingSemantic::RingOuterRadius,
        {true, false, 0.f, 0.f},
        "meters",
        "Outer radius of a Ring layer in its unit circle (scaled by the layer scale); animate it to expand a shockwave."},
    VfxPropertySchema{VfxModuleKind::RenderShape,
                      "ringStartAngleDegrees",
                      "vfx.property.ring_start_angle",
                      VfxValueType::Float,
                      true,
                      true,
                      VfxRuntimeBindingSemantic::RingStartAngleDegrees,
                      {},
                      "degrees",
                      "Angle where a Ring layer's arc starts (0 = local +X, counter-clockwise in the ring plane)."},
    VfxPropertySchema{
        VfxModuleKind::RenderShape,
        "ringEndAngleDegrees",
        "vfx.property.ring_end_angle",
        VfxValueType::Float,
        true,
        true,
        VfxRuntimeBindingSemantic::RingEndAngleDegrees,
        {},
        "degrees",
        "Angle where a Ring layer's arc ends; 360 above the start angle closes a full circle, less leaves a gap."},
    VfxPropertySchema{VfxModuleKind::FluidSource,
                      "temperatureMultiplier",
                      "vfx.property.fluid_temperature_multiplier",
                      VfxValueType::Float,
                      true,
                      true,
                      VfxRuntimeBindingSemantic::FluidTemperatureMultiplier,
                      {true, true, 0.0f, 64.0f},
                      "multiplier",
                      "Fluid source layers only: multiplies the temperature of the smoke the source injects."},
    VfxPropertySchema{VfxModuleKind::Forces,
                      "turbulenceMultiplier",
                      "vfx.property.fluid_turbulence_multiplier",
                      VfxValueType::Float,
                      true,
                      true,
                      VfxRuntimeBindingSemantic::FluidTurbulenceMultiplier,
                      {true, true, 0.0f, 64.0f},
                      "multiplier",
                      "Fluid layers only: multiplies the curl-noise turbulence of the force field (0 = smooth flow)."},
    VfxPropertySchema{
        VfxModuleKind::FluidSource,
        "shapeFillMultiplier",
        "vfx.property.fluid_shape_fill_multiplier",
        VfxValueType::Float,
        true,
        true,
        VfxRuntimeBindingSemantic::FluidShapeFillMultiplier,
        {true, true, 0.0f, 64.0f},
        "multiplier",
        "Fluid source layers only: multiplies how much of the source model's shape is filled with smoke."},
};

inline std::string_view ToString(VfxModuleKind value) noexcept {
    switch (value) {
    case VfxModuleKind::Attachment: return "Attachment";
    case VfxModuleKind::EmitterTransform: return "EmitterTransform";
    case VfxModuleKind::Spawn: return "Spawn";
    case VfxModuleKind::Shape: return "Shape";
    case VfxModuleKind::Position: return "Position";
    case VfxModuleKind::Rotation: return "Rotation";
    case VfxModuleKind::Scale: return "Scale";
    case VfxModuleKind::Forces: return "Forces";
    case VfxModuleKind::Color: return "Color";
    case VfxModuleKind::RenderCommon: return "RenderCommon";
    case VfxModuleKind::RenderShape: return "RenderShape";
    case VfxModuleKind::FluidSource: return "FluidSource";
    case VfxModuleKind::Basic:
    default: return "Basic";
    }
}

inline std::string_view ToString(VfxRuntimeBindingSemantic value) noexcept {
    return TEXT::EnumToName(kVfxRuntimeBindingNames, value);
}

inline std::span<const VfxPropertySchema> GetVfxPropertySchemas() noexcept { return kVfxPropertySchemas; }

inline bool TryResolveVfxModuleKind(const VfxEmitterData& emitter, std::string_view moduleId,
                                    VfxModuleKind& outKind) noexcept {
    const std::array<std::pair<std::string_view, VfxModuleKind>, 13u> modules{
        std::pair{std::string_view(emitter.basic.id), VfxModuleKind::Basic},
        std::pair{std::string_view(emitter.emitterTransform.id), VfxModuleKind::EmitterTransform},
        std::pair{std::string_view(emitter.attachment.id), VfxModuleKind::Attachment},
        std::pair{std::string_view(emitter.spawn.id), VfxModuleKind::Spawn},
        std::pair{std::string_view(emitter.shape.id), VfxModuleKind::Shape},
        std::pair{std::string_view(emitter.position.id), VfxModuleKind::Position},
        std::pair{std::string_view(emitter.rotation.id), VfxModuleKind::Rotation},
        std::pair{std::string_view(emitter.scale.id), VfxModuleKind::Scale},
        std::pair{std::string_view(emitter.forces.id), VfxModuleKind::Forces},
        std::pair{std::string_view(emitter.color.id), VfxModuleKind::Color},
        std::pair{std::string_view(emitter.renderCommon.id), VfxModuleKind::RenderCommon},
        std::pair{std::string_view(emitter.renderShape.id), VfxModuleKind::RenderShape},
        std::pair{
            std::string_view(emitter.kind == VfxLayerKind::FluidSource ? emitter.fluidSource.id : std::string_view{}),
            VfxModuleKind::FluidSource},
    };
    for (const auto& [candidate, kind] : modules) {
        if (!candidate.empty() && candidate == moduleId) {
            outKind = kind;
            return true;
        }
    }
    return false;
}

inline const VfxPropertySchema* FindVfxPropertySchema(VfxModuleKind moduleKind, std::string_view propertyId) noexcept {
    for (const VfxPropertySchema& schema : kVfxPropertySchemas) {
        if (schema.moduleKind == moduleKind && schema.propertyId == propertyId) {
            return &schema;
        }
    }
    return nullptr;
}

// 層の種類ごとに意味のある値だけを繋げる。流体源は 有効・注入の速さ・風（重力の倍率）・色・温度・乱流、流体域は 有効・風・
// 乱流（域全体の力場）、他の層は流体の温度と乱流を除く全部。
inline bool IsVfxPropertyApplicable(const VfxEmitterData& emitter, const VfxPropertySchema& schema) noexcept {
    using Semantic = VfxRuntimeBindingSemantic;
    switch (emitter.kind) {
    case VfxLayerKind::FluidSource:
        return schema.runtimeSemantic == Semantic::EmitterEnabled ||
               schema.runtimeSemantic == Semantic::SpawnRateMultiplier ||
               schema.runtimeSemantic == Semantic::GravityMultiplier ||
               schema.runtimeSemantic == Semantic::ColorMultiplier ||
               schema.runtimeSemantic == Semantic::FluidTemperatureMultiplier ||
               schema.runtimeSemantic == Semantic::FluidTurbulenceMultiplier ||
               schema.runtimeSemantic == Semantic::FluidShapeFillMultiplier;
    case VfxLayerKind::Fluid:
        return schema.runtimeSemantic == Semantic::EmitterEnabled ||
               schema.runtimeSemantic == Semantic::GravityMultiplier ||
               schema.runtimeSemantic == Semantic::FluidTurbulenceMultiplier;
    default:
        return schema.runtimeSemantic != Semantic::FluidTemperatureMultiplier &&
               schema.runtimeSemantic != Semantic::FluidTurbulenceMultiplier &&
               schema.runtimeSemantic != Semantic::FluidShapeFillMultiplier;
    }
}

inline const VfxPropertySchema* ResolveVfxPropertySchema(const VfxEmitterData& emitter,
                                                         const VfxPropertyAddress& address) noexcept {
    if (address.emitterId != emitter.id)
        return nullptr;
    VfxModuleKind kind{};
    if (!TryResolveVfxModuleKind(emitter, address.moduleId, kind))
        return nullptr;
    const VfxPropertySchema* schema = FindVfxPropertySchema(kind, address.propertyId);
    return schema != nullptr && IsVfxPropertyApplicable(emitter, *schema) ? schema : nullptr;
}

} // namespace HIKARI::VFX

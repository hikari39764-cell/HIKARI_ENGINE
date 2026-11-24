#include "RenderContracts/Material/HIKARI_MaterialEffectStack.h"
#include "Core/Math/HIKARI_MathValidation.h"
#include <algorithm>
#include <cmath>

namespace HIKARI {
bool SupportsSpatialMaterialEffect(MaterialEffectKind kind) noexcept {
    return kind == MaterialEffectKind::Polar || kind == MaterialEffectKind::Twirl || kind == MaterialEffectKind::Wave ||
           kind == MaterialEffectKind::TurbulentDisplace;
}
bool IsCompositeAdjustmentEffect(const MaterialEffectStep& effect) noexcept {
    return !SupportsSpatialMaterialEffect(effect.kind);
}
std::span<const std::string_view> GetMaterialEffectMasks(MaterialEffectSpace space) noexcept {
    static constexpr std::string_view masks[]{"None",     "Radial",      "Horizontal",
                                              "Vertical", "Input alpha", "Input luminance"};
    return std::span(masks).first(space == MaterialEffectSpace::LayerUv   ? 6
                                  : space == MaterialEffectSpace::Group3D ? 4
                                                                          : 0);
}
std::string_view ValidateMaterialEffect(const MaterialEffectStep& s) noexcept {
    if (GetMaterialEffectMasks(s.space).empty() ||
        (s.space == MaterialEffectSpace::Group3D && !SupportsSpatialMaterialEffect(s.kind)) ||
        size_t(s.mask) >= GetMaterialEffectMasks(s.space).size())
        return "Effect space requires a supported mapping and compatible mask";
    if (MaterialEffectName(s.kind) == "Invalid" || !MATH::IsFinite(s.parameters) || !MATH::IsFinite(s.parameters2) ||
        !MATH::IsFinite(s.colorA) || !MATH::IsFinite(s.colorB) || !MATH::IsFinite(s.maskParameters) ||
        !std::isfinite(s.mix) || s.mix < 0 || s.mix > 1 || s.maskParameters.z < 0 ||
        s.maskParameters.z > kMaterialEffectMaskParameterMax || s.maskParameters.w < 0 ||
        s.maskParameters.w > kMaterialEffectMaskParameterMax)
        return "Effect values must be finite and blend/mask values within range";
    if (size_t(s.textureTarget) >= GetMaterialEffectTextureTargets(s.kind).size())
        return "Texture target is not supported by this effect";
    if (s.colorStops.size() > kMaximumMaterialEffectColorStops ||
        std::any_of(s.colorStops.begin(), s.colorStops.end(), [&](const auto& stop) {
            return !std::isfinite(stop.time) || stop.time < 0 || stop.time > 1 || !MATH::IsFinite(stop.color);
        }))
        return "Gradient stops must be finite and within 0..1 and the stop limit";
    return {};
}
namespace {
constexpr std::string_view names[]{
#define HIKARI_EFFECT(name, id) #name,
#include "Include/Vfx/HIKARI_MaterialEffectKinds.hlsli"
#undef HIKARI_EFFECT
};
} // namespace
std::span<const std::string_view> GetMaterialEffectTextureTargets() noexcept {
    static constexpr std::array<std::string_view, 6> targets{"Shared", "BaseColor",   "Mask",
                                                             "Noise",  "DetailNoise", "FlowMap"};
    return targets;
}
std::span<const std::string_view> GetMaterialEffectTextureTargets(MaterialEffectKind kind) noexcept {
    const auto targets = GetMaterialEffectTextureTargets();
    return targets.first(kind == MaterialEffectKind::UvFlow    ? targets.size()
                         : kind == MaterialEffectKind::FlowMap ? 3
                                                               : 1);
}
std::string_view MaterialEffectTextureTargetName(MaterialEffectTextureTarget target) noexcept {
    const auto targets = GetMaterialEffectTextureTargets();
    return static_cast<size_t>(target) < targets.size() ? targets[static_cast<size_t>(target)] : "Invalid";
}
bool ParseMaterialEffectTextureTarget(std::string_view name, MaterialEffectTextureTarget& target) noexcept {
    const auto targets = GetMaterialEffectTextureTargets();
    for (size_t i = 0; i < targets.size(); ++i) {
        if (targets[i] == name) {
            target = static_cast<MaterialEffectTextureTarget>(i);
            return true;
        }
    }
    return false;
}
MaterialEffectStage GetMaterialEffectStage(MaterialEffectKind kind) noexcept {
    switch (kind) {
    case MaterialEffectKind::Pixelate:
    case MaterialEffectKind::Polar:
    case MaterialEffectKind::Twirl:
    case MaterialEffectKind::Wave:
    case MaterialEffectKind::FlowMap:
    case MaterialEffectKind::UvFlow:
    case MaterialEffectKind::UvDistortion:
    case MaterialEffectKind::TurbulentDisplace: return MaterialEffectStage::Uv;
    case MaterialEffectKind::Blur: return MaterialEffectStage::Blur;
    case MaterialEffectKind::Streak: return MaterialEffectStage::Streak;
    case MaterialEffectKind::RadialBlur: return MaterialEffectStage::RadialBlur;
    default: return MaterialEffectStage::Surface;
    }
}
std::string_view MaterialEffectStageName(MaterialEffectStage stage) noexcept {
    switch (stage) {
    case MaterialEffectStage::Uv: return "UV mapping";
    case MaterialEffectStage::Blur: return "Texture blur";
    case MaterialEffectStage::Streak: return "Texture streak";
    case MaterialEffectStage::RadialBlur: return "Texture radial blur";
    case MaterialEffectStage::Surface: return "Color, coverage & emission";
    default: return "Invalid";
    }
}
bool IsAdjustmentMaterialEffect(MaterialEffectKind kind) noexcept {
    // 時間依存の粒子専用効果は調整の時計へ暗黙に読み替えない。
    switch (kind) {
    case MaterialEffectKind::UvFlow:
    case MaterialEffectKind::FlowMap:
    case MaterialEffectKind::UvDistortion:
    case MaterialEffectKind::Fade:
    case MaterialEffectKind::Wipe:
    case MaterialEffectKind::Dissolve:
    case MaterialEffectKind::Emission:
    case MaterialEffectKind::Fresnel: return false;
    default: return MaterialEffectName(kind) != "Invalid";
    }
}
MaterialEffectCategory GetMaterialEffectCategory(MaterialEffectKind kind) noexcept {
    using C = MaterialEffectCategory;
    switch (kind) {
    case MaterialEffectKind::UvFlow:
    case MaterialEffectKind::FlowMap:
    case MaterialEffectKind::UvDistortion:
    case MaterialEffectKind::TurbulentDisplace:
    case MaterialEffectKind::Polar:
    case MaterialEffectKind::Twirl:
    case MaterialEffectKind::Wave: return C::Mapping;
    case MaterialEffectKind::Fade:
    case MaterialEffectKind::Wipe:
    case MaterialEffectKind::Dissolve:
    case MaterialEffectKind::Opacity:
    case MaterialEffectKind::LuminanceMask:
    case MaterialEffectKind::AlphaMorph:
    case MaterialEffectKind::Noise: return C::Mask;
    case MaterialEffectKind::Gradient:
    case MaterialEffectKind::ColorCorrect:
    case MaterialEffectKind::Levels:
    case MaterialEffectKind::ChannelMixer:
    case MaterialEffectKind::Duotone: return C::Color;
    case MaterialEffectKind::Emission:
    case MaterialEffectKind::Fresnel:
    case MaterialEffectKind::Glow:
    case MaterialEffectKind::LightSweep: return C::Light;
    case MaterialEffectKind::Blur:
    case MaterialEffectKind::RadialBlur:
    case MaterialEffectKind::Streak:
    case MaterialEffectKind::Chromatic:
    case MaterialEffectKind::Outline: return C::Filter;
    default: return C::Style;
    }
}
std::string_view MaterialEffectCategoryName(MaterialEffectCategory category) noexcept {
    constexpr std::string_view categories[]{"Mapping", "Mask", "Color", "Light", "Filter", "Style"};
    const auto index = static_cast<size_t>(category);
    return index < std::size(categories) ? categories[index] : "Invalid";
}
bool MaterialEffectUsesColor(MaterialEffectKind kind, bool secondary) noexcept {
    if (secondary)
        return kind == MaterialEffectKind::Gradient || kind == MaterialEffectKind::Duotone ||
               kind == MaterialEffectKind::Threshold || kind == MaterialEffectKind::Halftone;
    return MaterialEffectUsesColor(kind, true) || kind == MaterialEffectKind::Dissolve ||
           kind == MaterialEffectKind::Emission || kind == MaterialEffectKind::Fresnel ||
           kind == MaterialEffectKind::Glow || kind == MaterialEffectKind::LightSweep ||
           kind == MaterialEffectKind::Ink || kind == MaterialEffectKind::Outline;
}
static std::array<MaterialEffectParameterInfo, 4> DescribeParameters(MaterialEffectKind kind, bool secondary) noexcept {
    using Info = MaterialEffectParameterInfo;
    // P(名前, 英語一文の説明, 最小, 最大, アニメーション可否)。説明の単位は特に書かない限り層の UV（0..1 が 1 枚）。
    const auto P = [](const char* name, const char* description, float lo = 0, float hi = 1, bool animated = true) {
        return Info{name, lo, hi, animated, description};
    };
    if (secondary) {
        switch (kind) {
        case MaterialEffectKind::UvFlow:
            return {
                P("rotation", "Rotates the UV about the pivot, in degrees.", -360, 360),
                P("swapAxes", "1 swaps U and V before mapping (turns a horizontal flow vertical), 0 leaves them.", 0, 1,
                  false),
                P("pivotU", "U of the pivot that rotation and tiling are centred on (0.5 = middle).", -2, 2, false),
                P("pivotV", "V of the pivot that rotation and tiling are centred on (0.5 = middle).", -2, 2, false)};
        case MaterialEffectKind::Glow:
            return {
                P("farRadius",
                  "Offset of a second, wider halo tap along V in UV units; 0 disables it, and it only acts when it exceeds radius.",
                  0, 1, false),
                P("farWeight", "Strength of the wider halo relative to the near one (0 falls back to 0.5).", 0, 4,
                  false)};
        case MaterialEffectKind::RadialBlur:
            return {P("direction",
                      "Positive smears outward from the centre and negative toward it; only the sign matters.", -1, 1)};
        case MaterialEffectKind::ColorCorrect:
            return {P("hue", "Rotates hue around the grey axis in degrees; 0 leaves colour unchanged.", -180, 180)};
        case MaterialEffectKind::Polar:
            return {
                P("inverse",
                  "0 wraps the texture around a circle (strip to ring), 1 unwraps a ring-shaped texture into a strip.",
                  0, 1, false)};
        case MaterialEffectKind::Wave:
            return {P("radial", "1 makes circular ripples around the centre, 0 makes plane waves along angle.", 0, 1,
                      false),
                    P("centerU", "U of the ripple centre and falloff origin (0.5 = middle).", -2, 2),
                    P("centerV", "V of the ripple centre and falloff origin (0.5 = middle).", -2, 2),
                    P("angle", "Travel direction of plane waves in degrees; ignored when radial is 1.", -360, 360)};
        case MaterialEffectKind::Noise:
            return {
                P("cellular", "1 uses cellular (Voronoi) noise, 0 uses smooth value noise.", 0, 1, false),
                P("seed", "Shifts the noise pattern (added to evolution); change it for a different pattern.", 0, 1000),
                P("maskMix", "How strongly the noise multiplies opacity (0 = not at all, 1 = fully)."),
                P("colorMix", "How strongly the noise multiplies colour (0 = not at all, 1 = fully).")};
        case MaterialEffectKind::Ink:
            return {
                P("bleed",
                  "How far opacity spreads past the edge in UV units; it reaches full spread when it equals edgeWidth.",
                  0, 0.05f),
                P("paperScale", "Frequency of the paper-grain noise; higher is finer grain.", 0.1f, 8),
                P("dryBrush", "How much paper grain breaks up opacity (0 = solid, 1 = dry-brush gaps)."),
                P("paperStrength", "How much paper grain darkens the ink colour (needs detail above 0).")};
        case MaterialEffectKind::FlowMap:
            return {
                P("direction", "Rotates every flow-map vector by this angle in degrees.", -180, 180),
                P("speedVariation",
                  "How much the flow map's blue channel varies the local flow speed (needs channelBModulation = 1)."),
                P("channelBModulation", "1 lets the flow map's blue channel scale the local flow speed.", 0, 1, false)};
        default: return {};
        }
    }
    const float radius = 0.5f;
    switch (kind) {
    case MaterialEffectKind::UvFlow:
        return {P("speedU", "Scroll speed along U in UV units per second; negative reverses it.", -20, 20),
                P("speedV", "Scroll speed along V in UV units per second; negative reverses it.", -20, 20),
                P("repeatU", "How many times the texture tiles along U (2 = twice as dense).", 0.001f, 20),
                P("repeatV", "How many times the texture tiles along V (2 = twice as dense).", 0.001f, 20)};
    case MaterialEffectKind::FlowMap:
        return {P("strength", "How far the flow-map directions push the texture, in UV units per phase.", 0, 2),
                P("speed", "How fast the two-phase flow cycles, per second; negative flows backwards.", -8, 8),
                P("repeat", "How many times the flow map tiles across the layer.", 0.001f, 20),
                P("mix", "Blend between the unflowed (0) and flowed (1) texture.")};
    case MaterialEffectKind::UvDistortion:
        return {
            P("strength", "Peak UV push of the noise in UV units (the offset swings about plus or minus half of it)."),
            P("noiseScale", "Noise frequency across the UV; higher gives finer, busier wobble.", 0.01f, 64, false),
            P("speed", "Drift speed of the noise field per second; the sign sets its direction.", -8, 8, false)};
    case MaterialEffectKind::Fade:
        return {
            P("fadeIn", "Fraction of the lifetime spent fading in (0.1 = the first 10%).", 0, 1, false),
            P("fadeOut", "Fraction of the lifetime spent fading out at the end (0.3 = the last 30%).", 0, 1, false)};
    case MaterialEffectKind::Wipe:
        return {P("start",
                  "Wipe threshold at the start of life; pixels whose U or V is below it are hidden (0 hides nothing).",
                  0, 1, false),
                P("end", "Wipe threshold at the end of life (1 hides everything).", 0, 1, false),
                P("softness", "Width of the soft edge in UV units.", 0.001f, 1, false),
                P("axis", "0 wipes along U, 1 wipes along V.", 0, 1, false)};
    case MaterialEffectKind::Dissolve:
        return {
            P("start", "Dissolve threshold at the start of life (0 = fully visible).", 0, 1, false),
            P("end", "Dissolve threshold at the end of life (1 = fully gone).", 0, 1, false),
            P("noiseScale", "Noise frequency of the dissolve pattern; higher gives smaller holes.", 0.01f, 64, false),
            P("edgeWidth", "Width of the glowing burn edge in noise-threshold units; colorA is its colour.", 0.001f, 1,
              false)};
    case MaterialEffectKind::Emission:
        return {P("intensity", "HDR strength of the emissive colour added to the surface.", 0, 32),
                P("pulse", "Depth of the sine pulse: 0 is steady, 1 swings the light between 0 and twice intensity.", 0,
                  1, false),
                P("frequency", "Pulses per second.", 0, 32, false)};
    case MaterialEffectKind::Fresnel:
        return {P("power", "Rim sharpness; higher keeps the light at grazing angles only.", 0.01f, 16, false),
                P("intensity", "HDR strength of the rim colour.", 0, 32),
                P("rimOpacity", "0 leaves opacity alone, 1 makes the surface visible only at the rim.", 0, 1, false)};
    case MaterialEffectKind::Opacity:
        return {P("amount", "Multiplier on the final opacity (0 = invisible, 1 = unchanged).")};
    case MaterialEffectKind::Glow:
        return {
            P("threshold", "Brightness (linear luminance) above which the texture feeds the glow.", 0, 16),
            P("intensity", "HDR strength of the glow colour.", 0, 32),
            P("softness", "Width of the brightness ramp above threshold; larger also admits dimmer areas.", 0.001f, 1),
            P("radius",
              "Spread of the halo in UV units; 0 glows only on the shape, above 0 blurs it outward at a cost of 4 extra texture reads.",
              0, 0.5f)};
    case MaterialEffectKind::Blur:
        return {P("radius", "Distance of the farthest sample in UV units; 0 turns the blur off.", 0, radius),
                P("angle", "Blur direction in degrees (0 = along U).", -180, 180, false),
                P("taps", "Samples per side along the direction; each tap costs 2 texture reads (4 with crossBlur).", 1,
                  float(kMaterialEffectBlurMaxTaps), false),
                P("crossBlur",
                  "1 also blurs perpendicular to the direction (2D blur, doubles the reads), 0 is one-directional.", 0,
                  1, false)};
    case MaterialEffectKind::LightSweep:
        return {P("center",
                  "Position of the band centre along the sweep direction in UV units (0 to 1 crosses the layer).", -1,
                  2),
                P("width", "Width of the band in UV units.", 0.001f, 2),
                P("angle", "Sweep direction in degrees (0 = along U).", -180, 180),
                P("intensity", "HDR strength of the band colour.", 0, 32)};
    case MaterialEffectKind::LuminanceMask:
        return {
            P("threshold", "Brightness at which the layer starts to become visible."),
            P("softness", "Width of the ramp from transparent to visible.", 0.001f, 1),
            P("replace", "0 multiplies the existing opacity by the mask, 1 replaces opacity with it.", 0, 1, false)};
    case MaterialEffectKind::RadialBlur:
        return {P("radius", "Zoom-blur length as a fraction of each pixel's distance from the centre; 0 turns it off.",
                  0, 0.5f),
                P("centerU", "U of the blur centre in layer UV (0.5 = middle).", -1, 2),
                P("centerV", "V of the blur centre in layer UV (0.5 = middle).", -1, 2),
                P("taps", "Samples along the zoom line; each costs one texture read.", 1,
                  float(kMaterialEffectRadialBlurMaxTaps), false)};
    case MaterialEffectKind::TurbulentDisplace:
        return {P("amount", "Peak UV displacement in UV units (the offset swings about plus or minus half of it).", 0,
                  0.5f),
                P("frequency", "Frequency of the displacement field; higher gives finer, tighter swirls.", 0.01f, 32),
                P("speed", "How fast the field evolves, in noise units per second; negative runs it backwards.", -8, 8),
                P("detail", "Strength of the second, finer noise octave (0 = a single smooth octave).", 0, 1)};
    case MaterialEffectKind::ColorCorrect:
        return {P("exposure", "Brightness multiplier (1 = unchanged, 2 = twice as bright).", 0, 8),
                P("contrast", "Contrast around mid grey (1 = unchanged, 0 = flat grey).", 0, 4),
                P("saturation", "Colour saturation (1 = unchanged, 0 = greyscale).", 0, 4),
                P("blackPoint", "Value subtracted before exposure; positive darkens shadows and clips them to black.",
                  -1, 1)};
    case MaterialEffectKind::Streak:
        return {
            P("length", "Tail length in UV units.", 0, radius),
            P("angle", "Smear direction in degrees in UV space (0 drags content toward +U, 90 toward +V).", -180, 180),
            P("taps", "Samples along the tail; each costs one texture read.", 1, float(kMaterialEffectStreakMaxTaps),
              false),
            P("decay", "How fast sample weights fall off along the tail (0 = even weights, 1 = no smear).")};
    case MaterialEffectKind::Pixelate:
        return {P("cellSize", "Mosaic cell size in UV units (0.05 = 20 cells across).", 0.001f, 1),
                P("mix", "Blend between the original UV (0) and the snapped UV (1).")};
    case MaterialEffectKind::Posterize:
        return {P("levels", "Number of brightness steps per colour channel.", 2, 64),
                P("mix", "Blend between the original (0) and posterized (1) colour.")};
    case MaterialEffectKind::Ink:
        return {P("edgeWidth", "Edge-detection distance in UV units; larger gives thicker strokes.", 0.001f, 0.05f),
                P("intensity", "Strength of the dark edge strokes.", 0, 4),
                P("detail", "How much paper grain modulates the ink colour (0 = clean ink)."),
                P("mix", "Blend of the whole ink look over the original (0 = off, 1 = full).")};
    case MaterialEffectKind::Noise:
        return {
            P("frequency", "Noise cells across the UV; higher is finer.", 0.01f, 64),
            P("evolution", "Shifts the pattern diagonally in noise units; animate it for drifting noise.", -100, 100),
            P("detail", "Strength of a second octave 2.7 times finer (0 = single octave)."),
            P("contrast", "Contrast of the noise around 0.5; higher gives harder blobs.", 0.01f, 8)};
    case MaterialEffectKind::Polar:
        return {P("mix", "Blend between the original UV (0) and the polar-mapped UV (1)."),
                P("centerU", "U of the polar centre in layer UV (0.5 = middle).", -2, 2),
                P("centerV", "V of the polar centre in layer UV (0.5 = middle).", -2, 2),
                P("scale", "Scales the radial axis; larger values compress more of the radius into one UV unit.",
                  0.001f, 8)};
    case MaterialEffectKind::Twirl:
        return {P("angle", "Twist at the centre in degrees; it fades to zero at radius.", -720, 720),
                P("radius", "Radius of the twirl in UV units.", 0.001f, 2),
                P("centerU", "U of the twirl centre in layer UV (0.5 = middle).", -2, 2),
                P("centerV", "V of the twirl centre in layer UV (0.5 = middle).", -2, 2)};
    case MaterialEffectKind::Wave:
        return {P("amount", "Peak UV displacement of the wave in UV units.", 0, 0.5f),
                P("frequency", "Number of waves per UV unit.", 0.01f, 64),
                P("phase", "Phase shift in cycles; animate it for travelling waves.", -100, 100),
                P("falloff", "How fast the wave fades with distance from the centre (0 = no fade).", 0, 8)};
    case MaterialEffectKind::AlphaMorph:
        return {P("radius", "Grows (positive) or shrinks (negative) the opaque region, in UV units.", -0.125f, 0.125f),
                P("feather", "Softens the edge by blending the grown and shrunk coverage, in UV units.", 0, 0.0625f),
                P("mix", "Blend between the original (0) and morphed (1) opacity.")};
    case MaterialEffectKind::Outline:
        return {P("width", "Outline thickness in UV units.", 0, 0.125f),
                P("inner", "0 draws the outline outside the shape, 1 draws it inside.", 0, 1, false),
                P("opacity", "Opacity of the outline colour (colorA)."),
                P("mix", "Overall blend of the outline (0 = off, 1 = full).")};
    case MaterialEffectKind::Levels:
        return {P("blackPoint", "Input value that maps to black.", 0, 4),
                P("whitePoint", "Input value that maps to white; HDR values above it stay above 1.", 0.001f, 16),
                P("gamma", "Midtone curve; above 1 brightens the mid-tones, below 1 darkens them.", 0.05f, 8),
                P("mix", "Blend between the original (0) and levelled (1) colour.")};
    case MaterialEffectKind::ChannelMixer:
        return {P("redWeight", "Weight of the red channel in the mask (the mask is the clamped weighted sum).", -2, 2),
                P("greenWeight", "Weight of the green channel in the mask.", -2, 2),
                P("blueWeight", "Weight of the blue channel in the mask.", -2, 2),
                P("maskMix", "How strongly the mask multiplies opacity (0 = ignored, 1 = fully).")};
    case MaterialEffectKind::Chromatic:
        return {P("distance", "Separation of the red and blue taps in UV units; negative swaps their sides.", -0.25f,
                  0.25f),
                P("angle", "Direction of the split in degrees when radial is 0.", -180, 180),
                P("radial", "0 splits along angle, 1 splits away from the layer centre (lens fringing)."),
                P("mix", "Blend between the original (0) and split (1) colour.")};
    case MaterialEffectKind::Dither:
        return {P("levels", "Colour steps per channel after dithering.", 2, 64),
                P("cellSize", "Size of one dither cell in UV units.", 0.001f, 0.125f),
                P("amount", "Strength of the Bayer pattern added before quantizing."),
                P("mix", "Blend between the original (0) and dithered (1) colour.")};
    case MaterialEffectKind::Halftone:
        return {P("cellSize", "Dot grid spacing in UV units.", 0.002f, 0.25f),
                P("angle", "Rotation of the dot grid in degrees.", -180, 180),
                P("contrast", "Scales dot size with brightness; higher gives bigger dots.", 0.01f, 4),
                P("mix", "Blend between the original (0) and halftone (1) colour.")};
    case MaterialEffectKind::Duotone:
        return {P("balance", "Shifts the tone ramp toward colorB (positive) or colorA (negative).", -1, 1),
                P("contrast", "Contrast of the tone ramp.", 0.01f, 4),
                P("preserveLight", "How much HDR brightness above 1 is kept (0 = flat colours)."),
                P("mix", "Blend between the original (0) and duotone (1) colour.")};
    case MaterialEffectKind::Threshold:
        return {P("threshold", "Brightness cut-off between colorA (below) and colorB (above).", 0, 4),
                P("softness", "Width of the transition around the cut-off.", 0.001f, 1),
                P("preserveLight", "How much HDR brightness above 1 is kept (0 = flat colours)."),
                P("mix", "Blend between the original (0) and thresholded (1) colour.")};
    case MaterialEffectKind::Vignette:
        return {P("amount", "Darkening at the edges (1 = black)."),
                P("radius", "Distance from the centre where darkening starts (1 = the layer edge).", 0.01f, 2),
                P("softness", "Width of the darkening falloff.", 0.001f, 1),
                P("roundness", "Horizontal distance multiplier; above 1 darkens the left and right sooner.", 0.1f, 4)};
    case MaterialEffectKind::Grain:
        return {P("amount", "Strength of the brightness noise."),
                P("cellSize", "Grain size in UV units.", 0.001f, 0.125f),
                P("seed", "Changes the grain pattern; animate it for living film grain.", 0, 1000),
                P("mix", "Blend between the original (0) and grainy (1) colour.")};
    case MaterialEffectKind::Scanlines:
        return {P("cellSize", "Spacing between lines in UV units.", 0.001f, 0.25f),
                P("amount", "How dark the lines are."),
                P("phase", "Shifts the lines in cycles; animate it to roll them.", -100, 100),
                P("angle", "Rotation of the lines in degrees (0 = horizontal lines).", -180, 180)};
    default: return {};
    }
}
std::array<MaterialEffectParameterInfo, 4> GetMaterialEffectParameters(const MaterialEffectStep& effect,
                                                                       bool secondary) noexcept {
    auto parameters = DescribeParameters(effect.kind, secondary);
    if (secondary && effect.kind == MaterialEffectKind::Wave && effect.parameters2.x > 0.5f)
        parameters[3].animatable = false;
    if (secondary && effect.kind == MaterialEffectKind::FlowMap && effect.parameters2.z <= 0.5f)
        parameters[1].animatable = false;
    return parameters;
}
std::string_view MaterialEffectCostName(MaterialEffectCost cost) noexcept {
    switch (cost) {
    case MaterialEffectCost::Free: return "Free";
    case MaterialEffectCost::Low: return "Low";
    case MaterialEffectCost::Medium: return "Medium";
    case MaterialEffectCost::High: return "High";
    }
    return "Invalid";
}
namespace {
// 効果ごとの説明と代価の見積り。数は HIKARI_MaterialEffectStack.cpp の実装から数えた（コメントは根拠）。
struct EffectInfoRow {
    std::string_view overview;
    uint32_t minimumExtraSamples;
    uint32_t maximumExtraSamples;
    bool proceduralNoise;
    std::string_view costNote;
    std::string_view colorA;
    std::string_view colorB;
};
constexpr uint32_t kBlurMaxExtraSamples = 4u * uint32_t(kMaterialEffectBlurMaxTaps);
constexpr EffectInfoRow DescribeEffect(MaterialEffectKind kind) noexcept {
    using K = MaterialEffectKind;
    switch (kind) {
    case K::UvFlow:
        return {
            "Scrolls, tiles, rotates and swaps the UV of a texture over time (flowing energy, light belts, scrolling noise).",
            0,
            0,
            false,
            {},
            {},
            {}};
    case K::UvDistortion:
        // ノイズ貼図があれば 2 回読み、無ければ手続き型ノイズ 2 回。
        return {
            "Warps the UV with a moving noise field so the picture wobbles or shimmers (heat haze, energy ripples).",
            0,
            2,
            true,
            "Two procedural noise evaluations; with a noise texture assigned it reads that texture twice instead.",
            {},
            {}};
    case K::Gradient:
        return {"Maps brightness onto a two-colour or multi-stop colour ramp (fire, plasma, toon tints).",
                0,
                0,
                false,
                {},
                "Start colour of the ramp when colorStops is empty.",
                "End colour of the ramp when colorStops is empty; colorStops replace both colours."};
    case K::Fade: return {"Fades opacity in at the start and out at the end of the lifetime.", 0, 0, false, {}, {}, {}};
    case K::Wipe:
        return {
            "Reveals or hides the layer with a soft-edged sweep along U or V over the lifetime (slash reveals, bars).",
            0,
            0,
            false,
            {},
            {},
            {}};
    case K::Dissolve:
        return {"Burns the layer away through noise with a glowing edge (disintegration, burn in or out).",
                0,
                1,
                true,
                "One procedural noise evaluation, or one read of the noise texture when one is assigned.",
                "Colour of the glowing burn edge (HDR).",
                {}};
    case K::Emission:
        return {"Adds HDR emissive light of a colour, optionally pulsing (glowing cores, hot metal).",
                0,
                0,
                false,
                {},
                "Emissive colour (HDR).",
                {}};
    case K::Fresnel:
        return {
            "Adds rim light, and optionally limits opacity to the rim, where the surface turns away from the camera (shields, auras); it needs surface normals so it shows on mesh shapes, not on camera-facing sprites.",
            0,
            0,
            false,
            {},
            "Rim colour (HDR).",
            {}};
    case K::Opacity:
        return {"Multiplies the final opacity by a constant; animate it for custom fades.", 0, 0, false, {}, {}, {}};
    case K::Glow:
        return {
            "Adds a coloured emissive halo from the bright parts of the texture; a radius makes the halo spread outside the shape.",
            0,
            5,
            false,
            "Only with a base texture: radius above 0 adds 4 base-texture reads (cross taps), farRadius above radius adds 1 more.",
            "Glow colour (HDR).",
            {}};
    case K::Blur:
        return {
            "Averages base-texture samples along one direction, or both with crossBlur, for soft or motion-smeared looks.",
            2,
            kBlurMaxExtraSamples,
            false,
            "Only with a base texture: 2 base-texture reads per tap, 4 per tap with crossBlur; taps is capped by its parameter range.",
            {},
            {}};
    case K::LightSweep:
        return {"Adds a moving band of emissive light across the layer UV at an angle (shine sweeps, glints).",
                0,
                0,
                false,
                {},
                "Band colour (HDR).",
                {}};
    case K::LuminanceMask:
        return {
            "Turns brightness into opacity so dark areas become transparent (black-background textures on alpha blending).",
            0,
            0,
            false,
            {},
            {},
            {}};
    case K::RadialBlur:
        return {"Zoom-blurs the base texture toward or away from a centre (impact bursts, speed lines).",
                1,
                uint32_t(kMaterialEffectRadialBlurMaxTaps),
                false,
                "Only with a base texture: 1 base-texture read per tap.",
                {},
                {}};
    case K::TurbulentDisplace:
        return {
            "Displaces the UV with two-octave noise that evolves over time for boiling, flame-like edges.", 0,  2, true,
            "Four procedural noise evaluations (two octaves per axis); a noise texture adds two reads.",    {}, {}};
    case K::ColorCorrect:
        return {"Tunes exposure, contrast, saturation, black point and hue (hue lives in the secondary slot).",
                0,
                0,
                false,
                {},
                {},
                {}};
    case K::Streak:
        return {"Smears the base texture along an angle with decaying weights, like a comet tail.",
                1,
                uint32_t(kMaterialEffectStreakMaxTaps),
                false,
                "Only with a base texture: 1 base-texture read per tap.",
                {},
                {}};
    case K::Pixelate: return {"Snaps the UV to a coarse grid for a mosaic or retro look.", 0, 0, false, {}, {}, {}};
    case K::Posterize: return {"Quantizes colour into a few levels for flat toon bands.", 0, 0, false, {}, {}, {}};
    case K::Ink:
        return {
            "Brush-ink look: dark edge strokes and bleed in an ink colour with paper grain.",
            4,
            4,
            true,
            "Only with a base texture: 4 neighbour reads of the base texture for edge detection, plus one procedural noise evaluation.",
            "Ink colour.",
            {}};
    case K::FlowMap:
        return {
            "Pushes the texture along directions stored in an RG flow map with a two-phase blend, for flow that follows a pattern (water, energy).",
            2,
            3,
            false,
            "One read of the flow map plus a second tap of the target texture (one more with mix below 1); every other read of the target texture is doubled while it is active.",
            {},
            {}};
    case K::Noise:
        return {
            "Generates procedural value or cellular noise and multiplies it into opacity and/or colour (cloudy, grainy or cell-like breakup).",
            0,
            0,
            true,
            "Two procedural noise evaluations; cellular noise is the more expensive one.",
            {},
            {}};
    case K::Polar:
        return {"Remaps the UV to polar coordinates, or back, to bend a strip into a ring or a disc and vice versa.",
                0,
                0,
                false,
                {},
                {},
                {}};
    case K::Twirl:
        return {"Swirls the UV around a centre, strongest at the centre and fading out at the radius.",
                0,
                0,
                false,
                {},
                {},
                {}};
    case K::Wave:
        return {"Ripples the UV with a sine wave along a direction or radially from a point (water, heat shimmer).",
                0,
                0,
                false,
                {},
                {},
                {}};
    case K::AlphaMorph:
        return {
            "Grows or shrinks the opaque region by sampling neighbouring pixels, with optional feathering (fatten or erode a shape).",
            4,
            4,
            false,
            "Only with a base texture: 4 neighbour reads of the base texture.",
            {},
            {}};
    case K::Outline:
        return {
            "Draws an outline in a colour around or inside the shape from its opacity edge (sticker or toon outline).",
            4,
            4,
            false,
            "Only with a base texture: 4 neighbour reads of the base texture.",
            "Outline colour.",
            {}};
    case K::Levels:
        return {"Remaps black point, white point and gamma of each colour channel.", 0, 0, false, {}, {}, {}};
    case K::ChannelMixer:
        return {
            "Builds a mask from a weighted mix of the red, green and blue channels and multiplies it into opacity (use one channel as a mask).",
            0,
            0,
            false,
            {},
            {},
            {}};
    case K::Chromatic:
        return {"Splits red and blue apart along a direction or away from the centre (chromatic aberration, glitch).",
                2,
                2,
                false,
                "Only with a base texture: 2 extra base-texture reads (the red and blue taps).",
                {},
                {}};
    case K::Dither:
        return {"Ordered 4x4 Bayer dithering with quantization for retro banded looks.", 0, 0, false, {}, {}, {}};
    case K::Halftone:
        return {"Rotated dot-grid halftone between two colours driven by brightness (comic print).",
                0,
                0,
                false,
                {},
                "Background colour between the dots.",
                "Dot colour."};
    case K::Duotone:
        return {"Remaps brightness between two colours (two-tone grading).",
                0,
                0,
                false,
                {},
                "Colour for dark tones.",
                "Colour for light tones."};
    case K::Threshold:
        return {"Cuts brightness at a threshold between two colours (cel-style flats, hard masks).",
                0,
                0,
                false,
                {},
                "Colour below the cut-off.",
                "Colour above the cut-off."};
    case K::Vignette:
        return {"Darkens toward the UV edges (focus the eye, soften rectangular texture borders).",
                0,
                0,
                false,
                {},
                {},
                {}};
    case K::Grain:
        return {"Adds static per-cell noise to brightness (film grain).",
                0,
                0,
                true,
                "One procedural noise evaluation.",
                {},
                {}};
    case K::Scanlines: return {"Darkens evenly spaced lines for CRT or hologram looks.", 0, 0, false, {}, {}, {}};
    }
    return {};
}
} // namespace
MaterialEffectInfo GetMaterialEffectInfo(MaterialEffectKind kind) noexcept {
    const EffectInfoRow row = DescribeEffect(kind);
    MaterialEffectInfo info;
    info.overview = row.overview;
    info.minimumExtraSamples = row.minimumExtraSamples;
    info.maximumExtraSamples = row.maximumExtraSamples;
    info.costNote = row.costNote;
    info.colorA = row.colorA;
    info.colorB = row.colorB;
    info.cost = row.maximumExtraSamples > 8u                          ? MaterialEffectCost::High
                : row.maximumExtraSamples > 2u                        ? MaterialEffectCost::Medium
                : row.maximumExtraSamples > 0u || row.proceduralNoise ? MaterialEffectCost::Low
                                                                      : MaterialEffectCost::Free;
    return info;
}
std::span<const MaterialEffectFieldInfo> GetMaterialEffectCommonFields() noexcept {
    static constexpr MaterialEffectFieldInfo fields[]{
        {"enabled", "Turns the effect on or off without deleting it."},
        {"space",
         "LayerUv works on the layer's texture coordinates; Group3D (only Polar, Twirl, Wave and TurbulentDisplace) "
         "deforms the 3D geometry of the layers below an adjustment layer instead."},
        {"mix", "Blend of the effect over the stack below it (0 = off, 1 = full); can be animated."},
        {"mask",
         "Restricts where the effect applies: Radial, Horizontal or Vertical (shaped by maskParameters), or the Alpha or "
         "Luminance of the input (LayerUv effects only). Written as an integer index into the mask list of the effect's "
         "space."},
        {"maskInvert", "Applies the effect where the mask is off instead of where it is on."},
        {"maskParameters",
         "[centreU, centreV, edge, softness]: the effect applies where the coordinate (U for Horizontal, V for "
         "Vertical, distance from the centre for Radial) is below edge, fading out over softness; centreU and centreV "
         "matter only for Radial, and edge and softness must stay within 0..2."},
        {"textureTarget",
         "Which texture slot the effect acts on; only UvFlow (all slots) and FlowMap (Shared, BaseColor, Mask) can "
         "choose, every other effect uses Shared."},
        {"parameters", "First four effect parameters in the order of parameters[], see each effect's table."},
        {"parameters2", "Secondary parameters (rotation, pivots, far halo and so on) in the order of parameters2[]."},
        {"colorA", "Primary colour, used only by the effects that list a colorA role."},
        {"colorB", "Secondary colour, used only by the effects that list a colorB role."},
        {"colorStops",
         "Gradient only: up to 8 {id, time 0..1, color} stops that replace colorA/colorB as a multi-stop ramp."},
    };
    return fields;
}
std::string_view MaterialEffectName(MaterialEffectKind kind) noexcept {
    const size_t index = static_cast<size_t>(kind);
    return index < std::size(names) ? names[index] : "Invalid";
}
std::span<const std::string_view> GetMaterialEffectKindNames() noexcept { return names; }
std::string MaterialEffectKindList() {
    std::string result;
    for (const std::string_view name : names) {
        if (!result.empty())
            result += ", ";
        result += name;
    }
    return result;
}
bool ParseMaterialEffectKind(std::string_view text, MaterialEffectKind& kind) noexcept {
    for (size_t i = 0; i < std::size(names); ++i)
        if (names[i] == text) {
            kind = static_cast<MaterialEffectKind>(i);
            return true;
        }
    return false;
}
MaterialEffectStep MakeMaterialEffect(MaterialEffectKind kind, std::string id) {
    MaterialEffectStep step;
    step.id = std::move(id);
    step.kind = kind;
    switch (kind) {
    case MaterialEffectKind::FlowMap:
        step.parameters = {0.15f, 0.8f, 1, 1};
        step.textureTarget = MaterialEffectTextureTarget::BaseColor;
        break;
    case MaterialEffectKind::Pixelate: step.parameters = {0.024f, 1, 0, 0}; break;
    case MaterialEffectKind::Posterize: step.parameters = {5, 1, 0, 0}; break;
    case MaterialEffectKind::Ink:
        step.parameters = {0.006f, 1, 0.3f, 1};
        step.colorA = {0.015f, 0.02f, 0.03f, 1};
        step.parameters2 = {0, 1, 0, 0};
        break;
    // UvFlow: x/y=フロー速度, z/w=タイル, parameters2=回転/軸交換/ピボット。
    case MaterialEffectKind::UvFlow: step.parameters = {0.5f, 0, 1, 1}; break;
    case MaterialEffectKind::UvDistortion: step.parameters = {0.06f, 5, 0.2f, 0}; break;
    case MaterialEffectKind::Gradient:
        step.colorA = {0.05f, 0.15f, 0.8f, 1};
        step.colorB = {0.4f, 1.5f, 3, 1};
        // 既定は 2 ストップ。増やすと多段ランプとして評価される。
        step.colorStops.push_back({step.id + ".start", 0.0f, step.colorA});
        step.colorStops.push_back({step.id + ".end", 1.0f, step.colorB});
        break;
    case MaterialEffectKind::Fade: step.parameters = {0.08f, 0.35f, 0, 0}; break;
    case MaterialEffectKind::Wipe: step.parameters = {0, 1, 0.06f, 0}; break;
    case MaterialEffectKind::Dissolve:
        step.parameters = {0, 1, 8, 0.08f};
        step.colorA = {0.4f, 2, 4, 1};
        break;
    case MaterialEffectKind::Emission: step.parameters = {1.5f, 0.15f, 2, 0}; break;
    case MaterialEffectKind::Fresnel:
        step.parameters = {3, 2, 0.8f, 0};
        step.colorA = {0.1f, 0.7f, 2, 1};
        break;
    case MaterialEffectKind::Opacity: step.parameters = {1, 0, 0, 0}; break;
    // Glow: x=しきい値, y=強度, z=軟らかさ。ぼかしは Blur が担当する。
    case MaterialEffectKind::Glow:
        // x=しきい値, y=強度, z=軟らかさ, w=ぼかし半径(UV)。
        // w=0 は加算のみ（従来動作）。w>0 で十字 4 タップのぼかしが入るが、
        // マテリアル式の命令/レジスタ予算を消費するので既定では切っておく。
        // 光輪が要る層だけ明示的に有効化する。
        step.parameters = {0.75f, 1.5f, 0.15f, 0.0f};
        step.colorA = {1, 0.85f, 0.6f, 1};
        break;
    // Blur: x=半径(UV), y=方向(度), z=片側タップ数(1..4)。
    case MaterialEffectKind::Blur: step.parameters = {0.02f, 0, 2, 0}; break;
    // LightSweep: x=中心, y=幅, z=方向(度), w=強度。
    case MaterialEffectKind::LightSweep:
        step.parameters = {0.5f, 0.35f, 0, 1.5f};
        step.colorA = {1, 0.95f, 0.8f, 1};
        break;
    // LuminanceMask: x=しきい値, y=軟らかさ, z=0 乗算 / 1 置換。
    case MaterialEffectKind::LuminanceMask: step.parameters = {0.05f, 0.1f, 0, 0}; break;
    // RadialBlur: x=半径, y/z=中心 UV, w=片側タップ数。parameters2.x は
    // 正=外側へ / 負=中心へ引く方向。
    case MaterialEffectKind::RadialBlur:
        step.parameters = {0.06f, 0.5f, 0.5f, 2.0f};
        step.parameters2 = {1.0f, 0, 0, 0};
        break;
    // TurbulentDisplace: x=振幅, y=周波数, z=進化速度, w=第 2 オクターブの比率。
    case MaterialEffectKind::TurbulentDisplace: step.parameters = {0.04f, 6.0f, 0.6f, 0.45f}; break;
    // ColorCorrect: x=露出(乗算), y=コントラスト, z=彩度, w=黒レベル。
    case MaterialEffectKind::ColorCorrect: step.parameters = {1.0f, 1.0f, 1.0f, 0.0f}; break;
    // Streak: x=長さ(UV), y=角度(度), z=タップ数, w=減衰(0..1)。
    case MaterialEffectKind::Streak: step.parameters = {0.06f, 0.0f, 4.0f, 0.6f}; break;
    case MaterialEffectKind::Noise:
        step.parameters = {8, 0, 0.5f, 1};
        step.parameters2 = {0, 0, 1, 0};
        break;
    case MaterialEffectKind::Polar: step.parameters = {1, 0.5f, 0.5f, 1}; break;
    case MaterialEffectKind::Twirl: step.parameters = {90, 0.5f, 0.5f, 0.5f}; break;
    case MaterialEffectKind::Wave:
        step.parameters = {0.03f, 4, 0, 1};
        step.parameters2 = {1, 0.5f, 0.5f, 0};
        break;
    case MaterialEffectKind::AlphaMorph: step.parameters = {0.008f, 0, 1, 0}; break;
    case MaterialEffectKind::Outline: step.parameters = {0.008f, 0, 1, 1}; break;
    case MaterialEffectKind::Levels: step.parameters = {0, 1, 1, 1}; break;
    case MaterialEffectKind::ChannelMixer: step.parameters = {0.2126f, 0.7152f, 0.0722f, 1}; break;
    case MaterialEffectKind::Chromatic: step.parameters = {0.008f, 0, 0, 1}; break;
    case MaterialEffectKind::Dither: step.parameters = {5, 0.004f, 0.5f, 1}; break;
    case MaterialEffectKind::Halftone:
        step.parameters = {0.024f, 45, 1, 1};
        step.colorA = {0.01f, 0.015f, 0.02f, 1};
        break;
    case MaterialEffectKind::Duotone:
        step.parameters = {0, 1, 1, 1};
        step.colorA = {0.02f, 0.03f, 0.12f, 1};
        step.colorB = {0.8f, 0.5f, 0.15f, 1};
        break;
    case MaterialEffectKind::Threshold:
        step.parameters = {0.5f, 0.02f, 1, 1};
        step.colorA = {0, 0, 0, 1};
        break;
    case MaterialEffectKind::Vignette: step.parameters = {0.5f, 0.6f, 0.4f, 1}; break;
    case MaterialEffectKind::Grain: step.parameters = {0.15f, 0.004f, 0, 1}; break;
    case MaterialEffectKind::Scanlines: step.parameters = {0.012f, 0.25f, 0, 0}; break;
    default: break;
    }
    return step;
}

} // namespace HIKARI

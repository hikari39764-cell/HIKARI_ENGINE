#include "Editor/Workspaces/Vfx/HIKARI_VfxPreviewCamera.h"

#include <algorithm>
#include <cmath>

#include "Core/Math/HIKARI_MathValidation.h"

namespace HIKARI::EDITOR {
namespace {
constexpr float kDegreesToRadians = 3.14159265358979323846f / 180.0f;
constexpr float kMinimumFovDegrees = 5.0f;
constexpr float kMaximumFovDegrees = 150.0f;

struct PresetDirection {
    const char* name;
    float yawDegrees;   // 0 で +Z を向き、負で +X 側から見る（エディタの機位操作と同じ向き）
    float pitchDegrees; // 負で見下ろす
};

// top が -90° でないのは、真下を向くと上方向が定まらないため（エディタの機位操作の上限と同じ 87°）。
constexpr PresetDirection kDirections[] = {
    {"front", 0.0f, 0.0f},
    {"side", -90.0f, 0.0f},
    {"top", 0.0f, -87.0f},
    {"three_quarter", -45.0f, -25.0f},
    {"gameplay_top", 0.0f, -kGameplayTopPitchDegrees},
};

const PresetDirection& DirectionOf(VfxPreviewCameraPreset preset) noexcept {
    return kDirections[static_cast<size_t>(preset)];
}

bool ReadVec3(const nlohmann::json& value, MATH::Vec3& out) {
    if (!value.is_array() || value.size() != 3u)
        return false;
    for (const nlohmann::json& component : value)
        if (!component.is_number() || !MATH::IsFinite(component.get<float>()))
            return false;
    out = {value[0].get<float>(), value[1].get<float>(), value[2].get<float>()};
    return true;
}

nlohmann::json Vec3Json(const MATH::Vec3& value) { return nlohmann::json::array({value.x, value.y, value.z}); }

std::string PresetNameList() {
    std::string names;
    for (const VfxPreviewCameraPreset preset : kVfxPreviewCameraPresets) {
        if (!names.empty())
            names += ", ";
        names += VfxPreviewCameraPresetName(preset);
    }
    return names;
}
} // namespace

const char* VfxPreviewCameraPresetName(VfxPreviewCameraPreset preset) noexcept { return DirectionOf(preset).name; }

std::optional<VfxPreviewCameraPreset> FindVfxPreviewCameraPreset(std::string_view name) noexcept {
    for (const VfxPreviewCameraPreset preset : kVfxPreviewCameraPresets)
        if (name == DirectionOf(preset).name)
            return preset;
    return std::nullopt;
}

bool ReadVfxPreviewCameraSpec(const nlohmann::json& value, VfxPreviewCameraSpec& spec, std::string& error) {
    spec = {};
    if (value.is_string()) {
        const std::string name = value.get<std::string>();
        const auto preset = FindVfxPreviewCameraPreset(name);
        if (!preset) {
            error = "Unknown camera preset '" + name + "'. Presets: " + PresetNameList() + ".";
            return false;
        }
        spec.preset = preset;
        spec.label = name;
        return true;
    }
    if (!value.is_object()) {
        error = "A camera is a preset name (" + PresetNameList() +
                ") or {position:[x,y,z], target:[x,y,z], fovDegrees?, label?}.";
        return false;
    }
    for (const auto& item : value.items()) {
        const std::string key = item.key();
        if (key != "preset" && key != "position" && key != "target" && key != "fovDegrees" && key != "label") {
            error = "Unknown camera field '" + key + "'. Fields: preset, position, target, fovDegrees, label.";
            return false;
        }
    }
    if (const auto label = value.find("label"); label != value.end()) {
        if (!label->is_string() || label->get<std::string>().empty()) {
            error = "camera label must be a non-empty string.";
            return false;
        }
        spec.label = label->get<std::string>();
    }
    if (const auto fov = value.find("fovDegrees"); fov != value.end()) {
        const float degrees = fov->is_number() ? fov->get<float>() : 0.0f;
        if (!MATH::IsFinite(degrees) || degrees < kMinimumFovDegrees || degrees > kMaximumFovDegrees) {
            error = "fovDegrees must be a vertical field of view from " + std::to_string(int(kMinimumFovDegrees)) +
                    " to " + std::to_string(int(kMaximumFovDegrees)) + " degrees.";
            return false;
        }
        spec.fovDegrees = degrees;
    }
    const bool hasPreset = value.contains("preset");
    const bool hasPose = value.contains("position") || value.contains("target");
    if (hasPreset == hasPose) {
        error = "A camera object needs either preset or position and target.";
        return false;
    }
    if (hasPreset) {
        const nlohmann::json& name = value["preset"];
        const auto preset = name.is_string() ? FindVfxPreviewCameraPreset(name.get<std::string>()) : std::nullopt;
        if (!preset) {
            error = "Unknown camera preset. Presets: " + PresetNameList() + ".";
            return false;
        }
        spec.preset = preset;
        if (spec.label.empty())
            spec.label = VfxPreviewCameraPresetName(*preset);
        return true;
    }
    if (!value.contains("position") || !value.contains("target") || !ReadVec3(value["position"], spec.position) ||
        !ReadVec3(value["target"], spec.target)) {
        error = "camera position and target must each be [x, y, z] with finite numbers.";
        return false;
    }
    if (MATH::Length(spec.target - spec.position) < 1.0e-3f) {
        error = "camera position and target must be at least 0.001 apart.";
        return false;
    }
    return true;
}

VfxPreviewBounds FallbackVfxPreviewBounds() noexcept {
    VfxPreviewBounds bounds{};
    bounds.valid = true;
    bounds.center = {0.0f, 0.75f, 0.0f};
    bounds.radius = 1.5f;
    bounds.minimum = {-1.5f, -0.75f, -1.5f};
    bounds.maximum = {1.5f, 2.25f, 1.5f};
    return bounds;
}

Camera3D ResolveVfxPreviewCamera(const VfxPreviewCameraSpec& spec, const VfxPreviewBounds& bounds, const Camera3D& base,
                                 float aspect) {
    Camera3D camera = base;
    const float safeAspect = (std::max)(MATH::IsFinite(aspect) ? aspect : 1.0f, 0.05f);
    const float fovRadians = spec.fovDegrees ? *spec.fovDegrees * kDegreesToRadians : base.GetFovYRad();
    const float nearZ = base.GetNearZ();
    float farZ = base.GetFarZ();
    if (!spec.preset) {
        farZ = (std::max)(farZ, MATH::Length(spec.target - spec.position) * 2.0f + bounds.radius * 2.0f + 10.0f);
        camera.SetPerspective(fovRadians, safeAspect, nearZ, farZ);
        camera.SetLookAt(spec.position, spec.target);
        return camera;
    }

    const VfxPreviewBounds& framing = bounds.valid ? bounds : FallbackVfxPreviewBounds();
    const PresetDirection& direction = DirectionOf(*spec.preset);
    const float yaw = direction.yawDegrees * kDegreesToRadians;
    const float pitch = direction.pitchDegrees * kDegreesToRadians;
    const MATH::Vec3 forward{std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
    // 外接球の直径が、画面の短辺のうち fraction を占める距離。
    const float tanHalfVertical = std::tan(std::clamp(fovRadians * 0.5f, 0.05f, 1.45f));
    const float tanHalfShortSide = (std::min)(tanHalfVertical, tanHalfVertical * safeAspect);
    const float fraction =
        *spec.preset == VfxPreviewCameraPreset::GameplayTop ? kGameplayTopFrameFraction : kFramedPresetFrameFraction;
    const float radius = (std::max)(framing.radius, 0.05f);
    const float distance = (std::max)(radius / (fraction * tanHalfShortSide), nearZ + radius);
    farZ = (std::max)(farZ, distance + radius * 2.0f + 10.0f);
    camera.SetPerspective(fovRadians, safeAspect, nearZ, farZ);
    camera.SetLookAt(framing.center - forward * distance, framing.center);
    return camera;
}

nlohmann::json DescribeVfxPreviewCamera(const Camera3D& camera) {
    return {{"position", Vec3Json(camera.GetPosition())},
            {"target", Vec3Json(camera.GetTarget())},
            {"fovDegrees", camera.GetFovYRad() / kDegreesToRadians}};
}

} // namespace HIKARI::EDITOR

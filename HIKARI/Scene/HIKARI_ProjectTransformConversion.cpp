#include "Scene/HIKARI_ProjectTransformConversion.h"

#include <cmath>

namespace HIKARI::PROJECT::INTERNAL {

static bool IsFinite(GameProjectFloat3 value) noexcept {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

static double QuaternionLength(GameProjectQuaternion rotation) noexcept {
    return std::hypot(std::hypot(static_cast<double>(rotation.x), static_cast<double>(rotation.y)),
                      std::hypot(static_cast<double>(rotation.z), static_cast<double>(rotation.w)));
}

bool TryToRuntimeTransform(const GameProjectTransform& transform, Transform3D& outTransform) noexcept {
    outTransform = {};
    const double quaternionLength = QuaternionLength(transform.rotation);
    const bool fieldsValid = IsFinite(transform.position) && IsFinite(transform.scale) &&
                             std::isfinite(transform.rotation.x) && std::isfinite(transform.rotation.y) &&
                             std::isfinite(transform.rotation.z) && std::isfinite(transform.rotation.w) &&
                             std::isfinite(quaternionLength) && quaternionLength > 1.0e-8 &&
                             std::abs(transform.scale.x) > 1.0e-8f && std::abs(transform.scale.y) > 1.0e-8f &&
                             std::abs(transform.scale.z) > 1.0e-8f;
    if (!fieldsValid) {
        return false;
    }
    const double inverseLength = 1.0 / quaternionLength;
    Transform3D candidate{};
    candidate.position = {transform.position.x, transform.position.y, transform.position.z};
    candidate.rotation = {static_cast<float>(transform.rotation.x * inverseLength),
                          static_cast<float>(transform.rotation.y * inverseLength),
                          static_cast<float>(transform.rotation.z * inverseLength),
                          static_cast<float>(transform.rotation.w * inverseLength)};
    candidate.scale = {transform.scale.x, transform.scale.y, transform.scale.z};
    const MATH::Mat4 localMatrix = candidate.GetLocalMatrix();
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            if (!std::isfinite(localMatrix.m[column][row])) {
                return false;
            }
        }
    }
    outTransform = candidate;
    return true;
}

bool IsValidProjectTransform(const GameProjectTransform& transform) noexcept {
    Transform3D converted{};
    return TryToRuntimeTransform(transform, converted);
}

Transform3D ToRuntimeTransform(const GameProjectTransform& transform) noexcept {
    Transform3D result{};
    (void)TryToRuntimeTransform(transform, result);
    return result;
}

GameProjectTransform ToProjectTransform(const Transform3D& transform) noexcept {
    const GameProjectQuaternion sourceRotation{transform.rotation.x, transform.rotation.y, transform.rotation.z,
                                               transform.rotation.w};
    const double quaternionLength = QuaternionLength(sourceRotation);
    GameProjectQuaternion rotation{};
    if (std::isfinite(quaternionLength) && quaternionLength > 1.0e-8) {
        const double inverseLength = 1.0 / quaternionLength;
        rotation = {static_cast<float>(static_cast<double>(transform.rotation.x) * inverseLength),
                    static_cast<float>(static_cast<double>(transform.rotation.y) * inverseLength),
                    static_cast<float>(static_cast<double>(transform.rotation.z) * inverseLength),
                    static_cast<float>(static_cast<double>(transform.rotation.w) * inverseLength)};
    }
    return GameProjectTransform{{transform.position.x, transform.position.y, transform.position.z},
                                rotation,
                                {transform.scale.x, transform.scale.y, transform.scale.z}};
}

} // namespace HIKARI::PROJECT::INTERNAL

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "Core/Hashing/HIKARI_FnvHash.h"
#include "Core/Math/HIKARI_Math3D.h"

namespace HIKARI {

struct AnimationClipId {
    uint64_t value = 0u;

    bool IsValid() const noexcept { return value != 0u; }

    friend bool operator==(const AnimationClipId&, const AnimationClipId&) = default;
};

inline AnimationClipId MakeAnimationClipId(std::string_view clipName, size_t ordinal) noexcept {
    uint64_t hash = HASH::Fnv1aBytes(HASH::kFnv1a64OffsetBasis, clipName.data(), clipName.size());
    const unsigned char separator = 0xffu;
    hash = HASH::Fnv1aBytes(hash, &separator, sizeof(separator));
    for (size_t shift = 0u; shift < sizeof(size_t) * 8u; shift += 8u) {
        const unsigned char byte = static_cast<unsigned char>((ordinal >> shift) & 0xffu);
        hash = HASH::Fnv1aBytes(hash, &byte, sizeof(byte));
    }
    return {hash != 0u ? hash : 1u};
}

struct SkeletonJoint {
    std::string name{};
    int nodeIndex = -1;
    int parentJoint = -1;
    MATH::Mat4 inverseBindMatrix{};
};

// GPU 蒙皮で 1 つの面が使える関節の上限（関節の調色板の大きさ）。これを超える蒙皮は描画されてもバインド姿勢の
// まま動かないので、取り込みの時点で知らせる。
inline constexpr uint32_t kMaxSkinJointsPerSurface = 128u;

struct SkeletonAsset {
    std::string name{};
    int skeletonRootNode = -1;
    std::vector<SkeletonJoint> joints{};
};

// 摆動骨（VRM 1.0 の VRMC_springBone）。座標は節点の局所空間、方向と重力は世界空間（glTF と同じ +Y 上）。
enum class SpringBoneColliderShape : uint8_t {
    Sphere,
    Capsule,
};

struct SpringBoneCollider {
    int node = -1;
    SpringBoneColliderShape shape = SpringBoneColliderShape::Sphere;
    MATH::Vec3 offset{};
    float radius = 0.0f;
    // 胶囊のもう一端（節点の局所空間）。球では使わない。
    MATH::Vec3 tail{};
};

struct SpringBoneColliderGroup {
    std::string name{};
    std::vector<uint32_t> colliders{};
};

// 鎖の関節 1 つ。関節 i は関節 i + 1 を尾として回る（最後の関節は尾の位置だけを与える）。
struct SpringBoneJoint {
    int node = -1;
    float hitRadius = 0.0f;
    float stiffness = 1.0f;
    float gravityPower = 0.0f;
    MATH::Vec3 gravityDir{0.0f, -1.0f, 0.0f};
    float dragForce = 0.5f;
};

struct SpringBoneChain {
    std::string name{};
    std::vector<SpringBoneJoint> joints{};
    std::vector<uint32_t> colliderGroups{};
    // 揺れを計る空間の節点（-1 は世界空間）。この節点ごと動いても揺れない。
    int center = -1;
};

struct SpringBoneSetup {
    std::vector<SpringBoneCollider> colliders{};
    std::vector<SpringBoneColliderGroup> colliderGroups{};
    std::vector<SpringBoneChain> springs{};

    bool Empty() const noexcept { return springs.empty(); }
};

enum class AnimationTargetPath {
    Translation,
    Rotation,
    Scale,
    Weights,
};

enum class AnimationInterpolation {
    Step,
    Linear,
    CubicSpline,
};

//动画关键帧
template <class T>
struct AnimationKeyframe {
    float timeSec = 0.0f;
    T value{};
    T inTangent{};
    T outTangent{};
};
//动画通道
struct NodeAnimationChannel {
    int targetNode = -1;
    AnimationTargetPath path = AnimationTargetPath::Translation;
    AnimationInterpolation interpolation = AnimationInterpolation::Linear;
    std::vector<AnimationKeyframe<MATH::Vec3>> vec3Keys{};
    std::vector<AnimationKeyframe<MATH::Quat>> quatKeys{};
};

//动画剪辑
struct AnimationClip {
    std::string name{};
    float durationSec = 0.0f;
    std::vector<NodeAnimationChannel> channels{};
};

} // namespace HIKARI

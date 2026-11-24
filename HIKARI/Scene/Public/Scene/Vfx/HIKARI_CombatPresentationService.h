#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

#include "Core/Math/HIKARI_Math3D.h"
#include "Scene/HIKARI_RuntimeObjectHandle.h"

namespace HIKARI {
struct VfxPrewarmMaterial;
}

namespace HIKARI::VFX {

class VfxPlaybackService;
struct VfxProgram;

enum class CombatWorldEffectKind : uint8_t {
    LightImpact = 0,
    HeavyImpact = 1,
    SkillImpact = 2,
    PerfectGuardBurst = 3,
    DodgeAfterimage = 4,
    DangerTelegraph = 5,
    Count,
};

struct CombatWorldEffectRequest {
    RuntimeObjectHandle ownerObject{};
    uint64_t sourceId = 0u;
    MATH::Vec3 position{};
    MATH::Quat rotation = MATH::Quat::Identity();
    MATH::Vec3 scale{1.0f, 1.0f, 1.0f};
    MATH::Vec3 direction{0.0f, 1.0f, 0.0f};
    float uniformScale = 1.0f;
    float intensity = 1.0f;
    uint32_t randomSeed = 0u;
    CombatWorldEffectKind kind = CombatWorldEffectKind::LightImpact;
};

// 戦闘のワールド演出（内蔵プリセットの粒子）を再生する。
// 地面の予告・ワールドの障壁・武器の刀光は 2026-11-24 に廃止した（描画側が無く、画面には出ていなかった）。
class CombatPresentationService final {
public:
    CombatPresentationService();
    ~CombatPresentationService();

    bool Prewarm() noexcept;
    // Prewarm で作った全プリセットの材質の参照。描画側が登録済み VFX と同じ経路で、
    // 最初のフレームに貼図と材質を用意する。
    const std::vector<VfxPrewarmMaterial>& GetPrewarmMaterials() const noexcept { return prewarmMaterials_; }
    bool PlayWorldEffect(VfxPlaybackService& playback, const CombatWorldEffectRequest& request);

private:
    std::shared_ptr<const VfxProgram> ResolveProgram(CombatWorldEffectKind kind);

    std::array<std::shared_ptr<const VfxProgram>, static_cast<size_t>(CombatWorldEffectKind::Count)> programs_{};
    std::vector<VfxPrewarmMaterial> prewarmMaterials_{};
};

} // namespace HIKARI::VFX

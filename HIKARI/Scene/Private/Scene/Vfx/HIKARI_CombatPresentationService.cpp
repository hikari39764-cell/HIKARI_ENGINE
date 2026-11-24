#include "Scene/Vfx/HIKARI_CombatPresentationService.h"
#include "Core/Math/HIKARI_MathValidation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <string_view>
#include <utility>

#include "Assets/Vfx/Compiler/HIKARI_VfxCompiler.h"
#include "Assets/Vfx/HIKARI_VfxPrewarm.h"
#include "Assets/Vfx/HIKARI_VfxPresetRegistry.h"
#include "Scene/Vfx/HIKARI_VfxPlaybackService.h"
#include "Assets/Vfx/HIKARI_VfxProgram.h"

namespace HIKARI::VFX {
namespace {
using MATH::IsFinite;

bool ReservedEffectKind(CombatWorldEffectKind kind) noexcept {
    return static_cast<size_t>(kind) >= static_cast<size_t>(CombatWorldEffectKind::Count);
}

std::string_view PresetFor(CombatWorldEffectKind kind) noexcept {
    switch (kind) {
    case CombatWorldEffectKind::PerfectGuardBurst: return "shockwave";
    case CombatWorldEffectKind::DodgeAfterimage: return "sparks";
    case CombatWorldEffectKind::DangerTelegraph: return "shockwave";
    case CombatWorldEffectKind::SkillImpact: return "impact";
    case CombatWorldEffectKind::LightImpact:
    case CombatWorldEffectKind::HeavyImpact:
    default: return "impact";
    }
}

float EffectScale(CombatWorldEffectKind kind) noexcept {
    switch (kind) {
    case CombatWorldEffectKind::HeavyImpact: return 1.26f;
    case CombatWorldEffectKind::SkillImpact: return 1.48f;
    case CombatWorldEffectKind::PerfectGuardBurst: return 1.36f;
    case CombatWorldEffectKind::DodgeAfterimage: return 1.0f;
    case CombatWorldEffectKind::DangerTelegraph: return 1.0f;
    case CombatWorldEffectKind::LightImpact:
    default: return 0.92f;
    }
}
} // namespace

CombatPresentationService::CombatPresentationService() = default;
CombatPresentationService::~CombatPresentationService() = default;

std::shared_ptr<const VfxProgram> CombatPresentationService::ResolveProgram(CombatWorldEffectKind kind) {
    if (ReservedEffectKind(kind)) {
        return {};
    }
    const size_t index = static_cast<size_t>(kind);
    if (programs_[index]) {
        return programs_[index];
    }
    VfxAssetData asset = PRESETS::MakeVfxPresetAsset(PresetFor(kind));
    asset.loop = false; // 戦闘・エディターとも同じ編集可能なプリセットを使用する。
    VfxCompileResult result = CompileVfxAsset(asset);
    if (!result.success) {
        return {};
    }
    programs_[index] = std::make_shared<VfxProgram>(std::move(result.program));
    return programs_[index];
}

bool CombatPresentationService::Prewarm() noexcept {
    try {
        std::vector<VfxPrewarmMaterial> materials{};
        for (size_t index = 0u; index < static_cast<size_t>(CombatWorldEffectKind::Count); ++index) {
            const std::shared_ptr<const VfxProgram> program = ResolveProgram(static_cast<CombatWorldEffectKind>(index));
            if (!program) {
                return false;
            }
            std::vector<VfxPrewarmMaterial> collected = CollectVfxPrewarmMaterials(*program);
            materials.insert(materials.end(), std::make_move_iterator(collected.begin()),
                             std::make_move_iterator(collected.end()));
        }
        prewarmMaterials_ = std::move(materials);
        return true;
    } catch (...) {
        return false;
    }
}

bool CombatPresentationService::PlayWorldEffect(VfxPlaybackService& playback, const CombatWorldEffectRequest& request) {
    if (ReservedEffectKind(request.kind) || request.sourceId == 0u || !IsFinite(request.position) ||
        !IsFinite(request.rotation) || !IsFinite(request.scale) || !IsFinite(request.direction) ||
        !IsFinite(request.uniformScale) || !IsFinite(request.intensity) || request.uniformScale <= 0.0f ||
        request.intensity <= 0.0f) {
        return false;
    }
    const std::shared_ptr<const VfxProgram> program = ResolveProgram(request.kind);
    if (!program) {
        return false;
    }
    const float scale = std::clamp(request.uniformScale, 0.05f, 8.0f) * EffectScale(request.kind) *
                        std::sqrt(std::clamp(request.intensity, 0.05f, 4.0f));
    VfxPlayRequest play{};
    play.program = program;
    play.ownerObject = request.ownerObject;
    play.transform.position = request.position;
    play.transform.rotation = request.rotation;
    play.transform.scale = {request.scale.x * scale, request.scale.y * scale, request.scale.z * scale};
    play.loopOverride = false;
    play.randomSeed =
        request.randomSeed ^ static_cast<uint32_t>(request.sourceId) ^ static_cast<uint32_t>(request.sourceId >> 32u);
    return playback.PlayDetailed(play).IsAccepted();
}

} // namespace HIKARI::VFX

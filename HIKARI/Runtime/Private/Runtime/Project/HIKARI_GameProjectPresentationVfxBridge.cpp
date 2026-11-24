#include "Core/HIKARI_Logger.h"
#include "Core/HIKARI_TimeService.h"
#include "Core/Numeric/HIKARI_NonZero.h"
#include "HIKARI/Project/ActionViews.h"
#include "HIKARI/Project/WorldView.h"
#include "Runtime/Project/Internal/HIKARI_GameProjectAuthoringInternal.h"
#include "Runtime/Project/Internal/HIKARI_GameProjectWorldBridgeInternal.h"
#include "Runtime/Project/Internal/HIKARI_GameProjectActionValidation.h"
#include "Scene/HIKARI_RuntimeWorldServices.h"
#include "Runtime/Services/HIKARI_RuntimeServices.h"
#include "Scene/Vfx/HIKARI_ActionPostReactionService.h"
#include "Scene/Vfx/HIKARI_CombatAfterimageService.h"
#include "Scene/Vfx/HIKARI_CombatPresentationService.h"
#include "Scene/Vfx/HIKARI_VfxPlaybackService.h"
#include "Runtime/Presentation/HIKARI_GamePresentationService.h"
#include "Vfx/Post/HIKARI_PostSystem.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace HIKARI {
using namespace PROJECT::INTERNAL;
namespace {
// 2026-11-24 に廃止した演出の接口。受理だけして画面には出ていなかったので、今は常に false を返す。
// 警告は世界ごと・接口ごとに一度だけ Logger の Warn へ記録する（play.run と無頭運行の problems に出る）。
enum class RetiredPresentationApi : uint32_t {
    SubmitGroundTelegraph,
    SubmitWorldBarrier,
    SubmitActionCinematicGrade,
    SubmitActionBoostGrade,
    SubmitWeaponTrailProfiled,
    TriggerPerfectGuardWaveProfiled,
};

const char* ToRetiredApiName(RetiredPresentationApi api) noexcept {
    switch (api) {
    case RetiredPresentationApi::SubmitGroundTelegraph: return "SubmitGroundTelegraph";
    case RetiredPresentationApi::SubmitWorldBarrier: return "SubmitWorldBarrier";
    case RetiredPresentationApi::SubmitActionCinematicGrade: return "SubmitActionCinematicGrade";
    case RetiredPresentationApi::SubmitActionBoostGrade: return "SubmitActionBoostGrade";
    case RetiredPresentationApi::SubmitWeaponTrailProfiled: return "SubmitWeaponTrailProfiled";
    case RetiredPresentationApi::TriggerPerfectGuardWaveProfiled: return "TriggerPerfectGuardWaveProfiled";
    }
    return "Unknown";
}

constexpr size_t kRetiredWarningWorldCapacity = 16u;

struct RetiredWarningEntry {
    uint64_t worldIdentity = 0u;
    uint32_t reportedMask = 0u;
    bool used = false;
};

std::mutex gRetiredWarningMutex;
std::array<RetiredWarningEntry, kRetiredWarningWorldCapacity> gRetiredWarnings{};
size_t gRetiredWarningNext = 0u;

// 世界は作り直されるので、表は古い順に押し出す（押し出された世界が戻ることは無い）。
bool ReportRetiredApi(void* worldPointer, RetiredPresentationApi api) noexcept {
    try {
        const uint64_t identity =
            worldPointer != nullptr ? static_cast<World*>(worldPointer)->GetRuntimeIdentity() : 0u;
        const uint32_t bit = 1u << static_cast<uint32_t>(api);
        {
            std::lock_guard lock(gRetiredWarningMutex);
            RetiredWarningEntry* entry = nullptr;
            for (RetiredWarningEntry& candidate : gRetiredWarnings) {
                if (candidate.used && candidate.worldIdentity == identity) {
                    entry = &candidate;
                    break;
                }
            }
            if (entry == nullptr) {
                entry = &gRetiredWarnings[gRetiredWarningNext];
                gRetiredWarningNext = (gRetiredWarningNext + 1u) % gRetiredWarnings.size();
                *entry = {identity, 0u, true};
            }
            if ((entry->reportedMask & bit) != 0u) {
                return false;
            }
            entry->reportedMask |= bit;
        }
        HIKARI_LOG_WARN(std::string("[GameProjectVfx] PresentationVfxView::") + ToRetiredApiName(api) +
                        " 已下线，不出画面，返回 false");
    } catch (...) {
        // 警告は公開接口の結果を変えない。
    }
    return false;
}

bool ToCombatEffectKind(GameProjectCombatEffectType source, VFX::CombatWorldEffectKind& outKind) noexcept {
    switch (source) {
    case GameProjectCombatEffectType::LightImpact: outKind = VFX::CombatWorldEffectKind::LightImpact; return true;
    case GameProjectCombatEffectType::HeavyImpact: outKind = VFX::CombatWorldEffectKind::HeavyImpact; return true;
    case GameProjectCombatEffectType::SkillImpact: outKind = VFX::CombatWorldEffectKind::SkillImpact; return true;
    case GameProjectCombatEffectType::PerfectGuardBurst:
        outKind = VFX::CombatWorldEffectKind::PerfectGuardBurst;
        return true;
    case GameProjectCombatEffectType::DodgeAfterimage:
        outKind = VFX::CombatWorldEffectKind::DodgeAfterimage;
        return true;
    case GameProjectCombatEffectType::DangerTelegraph:
        outKind = VFX::CombatWorldEffectKind::DangerTelegraph;
        return true;
    default: return false;
    }
}
} // namespace

PresentationVfxView GameProjectSdkAccess::MakePresentationVfxView(World& world) noexcept {
    try {
        return PresentationVfxView(&world);
    } catch (...) {
        return {};
    }
}

PresentationVfxView WorldView::GetPresentationVfx() const noexcept {
    World* world = GameProjectSdkAccess::GetWorld(*this);
    return world != nullptr ? GameProjectSdkAccess::MakePresentationVfxView(*world) : PresentationVfxView{};
}

bool PresentationVfxView::PlayWorldEffect(const GameProjectCombatWorldEffectRequest& request) const noexcept {
    try {
        if (world_ == nullptr || request.sourceId == 0u || NUMERIC::AnyNonZero(request.reserved) ||
            !IsValidTransform(request.transform) || !IsFiniteNonZeroDirection(request.direction) ||
            !IsFinitePositive(request.scale) || !IsFinitePositive(request.intensity)) {
            return false;
        }

        World* world = static_cast<World*>(world_);
        const RuntimeObjectHandle owner = RuntimeObjectHandle::FromValue(request.ownerObjectHandle);
        if (!owner.IsValid() || world->FindObject(owner) == nullptr) {
            return false;
        }

        VFX::CombatWorldEffectKind kind{};
        if (!ToCombatEffectKind(request.effect, kind)) {
            return false;
        }
        VFX::CombatPresentationService* combat = world->Services().Find<VFX::CombatPresentationService>();
        VFX::VfxPlaybackService* playback = world->Services().Find<VFX::VfxPlaybackService>();
        if (combat == nullptr || playback == nullptr) {
            return false;
        }

        VFX::CombatWorldEffectRequest runtimeRequest{};
        runtimeRequest.ownerObject = owner;
        runtimeRequest.sourceId = request.sourceId;
        runtimeRequest.position = ToRuntime(request.transform.position);
        runtimeRequest.rotation = ToRuntime(request.transform.rotation);
        runtimeRequest.scale = ToRuntime(request.transform.scale);
        runtimeRequest.direction = ToRuntime(request.direction);
        runtimeRequest.uniformScale = request.scale;
        runtimeRequest.intensity = request.intensity;
        runtimeRequest.randomSeed = request.randomSeed;
        runtimeRequest.kind = kind;
        const bool particleAccepted = combat->PlayWorldEffect(*playback, runtimeRequest);
        if (kind != VFX::CombatWorldEffectKind::DodgeAfterimage) {
            return particleAccepted;
        }

        // DodgeAfterimage is a presentation intent, not a particle
        // implementation.  Particles provide only mist/droplets; the
        // engine-private service freezes the owner's current skinned pose
        // and ignores the old particle-box transform offset.
        VFX::CombatAfterimageService* afterimages = world->Services().Find<VFX::CombatAfterimageService>();
        if (afterimages == nullptr) {
            return false;
        }
        const uint64_t frameIndex = TIME::GetFrameContext().frameIndex;
        VFX::CombatAfterimageRequest afterimageRequest{};
        afterimageRequest.ownerObject = owner;
        afterimageRequest.sourceId = request.sourceId;
        afterimageRequest.sequence = static_cast<uint64_t>(request.randomSeed);
        afterimageRequest.randomSeed = request.randomSeed;
        afterimageRequest.frameIndex = frameIndex;
        afterimageRequest.intensity = request.intensity;
        afterimageRequest.uniformScale = request.scale;
        afterimageRequest.silhouetteCount = request.intensity >= 1.35f ? 5u : 4u;
        afterimageRequest.lifetimeUnscaledSeconds = std::clamp(0.24f + request.intensity * 0.055f, 0.22f, 0.36f);
        afterimageRequest.opacity = std::clamp(0.50f + request.intensity * 0.11f, 0.46f, 0.78f);
        afterimageRequest.color = {0.08f, 0.66f, 1.0f};
        const bool silhouetteAccepted = afterimages->Capture(*world, afterimageRequest);
        return particleAccepted && silhouetteAccepted;
    } catch (...) {
        return false;
    }
}

// 下の 6 つの接口（SubmitGroundTelegraph / SubmitWorldBarrier / SubmitActionCinematicGrade / SubmitActionBoostGrade /
// SubmitWeaponTrailProfiled / TriggerPerfectGuardWaveProfiled）は 2026-11-24 に廃止した。
// 描画側が無く画面には出ていなかったので、署名だけ残して常に false を返す。取り代わるのは新機能（刀光・画面効果の統合・エフェクトのデカール）。
bool PresentationVfxView::SubmitGroundTelegraph(const GameProjectGroundTelegraphRequest&) const noexcept {
    return ReportRetiredApi(world_, RetiredPresentationApi::SubmitGroundTelegraph);
}

bool PresentationVfxView::SubmitWorldBarrier(const GameProjectWorldBarrierRequest&) const noexcept {
    return ReportRetiredApi(world_, RetiredPresentationApi::SubmitWorldBarrier);
}

bool PresentationVfxView::SubmitPostProfileParameter(
    std::string_view effectId, const GameProjectPostProfileParameterRequest& request) const noexcept {
    try {
        if (!world_ || effectId.empty() || effectId.size() > 128u)
            return false;
        World* world = static_cast<World*>(world_);
        const auto* camera = world->Services().Find<GameplayCameraService>();
        if (!camera || !camera->IsRuntimeCameraActive())
            return false;
        const DirectX::XMFLOAT4 value{request.value.x, request.value.y, request.value.z, request.value.w};
        return POST::PostSystem::SubmitEffectParameter(effectId, request.parameterIndex, request.channelMask, value,
                                                       request.priority, request.sourceId);
    } catch (...) {
        return false;
    }
}

bool PresentationVfxView::SubmitActionPostProfile(std::string_view profileId,
                                                  const GameProjectActionPostFrameRequest& request) const noexcept {
    try {
        World* world = CurrentWorld(world_);
        if (!world)
            return false;
        const auto* play = world->Services().Find<RuntimePlayStateService>();
        const auto* camera = world->Services().Find<GameplayCameraService>();
        auto* reactions = world->Services().Find<VFX::ActionPostReactionService>();
        return play && play->IsActive() && !TIME::IsPaused() && camera && camera->IsRuntimeCameraActive() &&
               reactions && reactions->SubmitPostProfile(profileId, request, TIME::GetFrameContext().frameIndex);
    } catch (...) {
        return false;
    }
}

bool PresentationVfxView::ClearActionPost(uint64_t sourceId) const noexcept {
    try {
        World* world = CurrentWorld(world_);
        auto* reactions = world ? world->Services().Find<VFX::ActionPostReactionService>() : nullptr;
        return reactions && reactions->ClearPostProfile(sourceId, TIME::GetFrameContext().frameIndex);
    } catch (...) {
        return false;
    }
}

bool PresentationVfxView::SubmitActionCinematicGrade(const GameProjectActionCinematicGradeRequest&) const noexcept {
    return ReportRetiredApi(world_, RetiredPresentationApi::SubmitActionCinematicGrade);
}

bool PresentationVfxView::SubmitActionBoostGrade(const GameProjectActionBoostGradeRequest&) const noexcept {
    return ReportRetiredApi(world_, RetiredPresentationApi::SubmitActionBoostGrade);
}

bool PresentationVfxView::SubmitWeaponTrailProfiled(const GameProjectWeaponTrailProfiledRequest&) const noexcept {
    return ReportRetiredApi(world_, RetiredPresentationApi::SubmitWeaponTrailProfiled);
}

bool PresentationVfxView::TriggerPerfectGuardWaveProfiled(
    const GameProjectPerfectGuardWaveProfiledRequest&) const noexcept {
    return ReportRetiredApi(world_, RetiredPresentationApi::TriggerPerfectGuardWaveProfiled);
}
} // namespace HIKARI

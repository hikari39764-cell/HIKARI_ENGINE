#include "Vfx/Post/HIKARI_PostProcessingStage.h"
#include "RenderContracts/Asset/HIKARI_AssetRegistry.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>
#include <string_view>

#include "Core/HIKARI_TimeService.h"
#include "Core/HIKARI_Logger.h"
#include "Core/HIKARI_RateLimitedReport.h"
#include "Diagnostics/HIKARI_DebugLogBuffer.h"
#include "Gfx/HIKARI_GfxDebugConfig.h"
#include "Gfx/HIKARI_GpuFrameProfiler.h"
#include "Render3D/Color/HIKARI_ColorGradingBake.h"
#include "Render3D/Color/HIKARI_ViewExposure.h"
#include "Render3D/Lighting/HIKARI_VolumetricCloudStage.h"
#include "Render3D/Settings/HIKARI_RenderQualitySettings.h"
#include "RenderContracts/Shader/HIKARI_PostEffectShaderContract.h"
#include "RenderCore/Resources/Descriptors/HIKARI_FrameTransientDescriptors.h"
#include "Vfx/Post/HIKARI_CombatScreenDistortionComposite.h"
#include "Vfx/Post/HIKARI_PostEffect.h"
#include "Vfx/Post/HIKARI_PostQuadDrawer.h"

namespace HIKARI::POST {
namespace {
void LogCombatVfx(CORE::LogLevel level, const std::string& message) noexcept {
    try {
        CORE::Log(level, message);
    } catch (...) {
    }
}

// 泛光か柔光を頼まれたのにこのフレームは描けなかった時の警告（種類ごとに、最初はすぐ、その後は 2 秒に 1 回、
// 抑えた回数を添える）。
void ReportSkippedGlow(std::string_view label, const char* reason) noexcept {
    static CORE::RateLimitedReport bloomReport{};
    static CORE::RateLimitedReport diffusionReport{};
    CORE::RateLimitedReport& report = label == "diffusion" ? diffusionReport : bloomReport;
    uint32_t suppressed = 0u;
    if (!report.Allow(suppressed)) {
        return;
    }
    try {
        LogCombatVfx(CORE::LogLevel::Warn, "[PostProcessing] " + std::string(label) + " skipped this frame: " + reason +
                                               " (suppressed " + std::to_string(suppressed) + ")");
    } catch (...) {
    }
}

// 色調整の LUT があるのに、トーンマッピングの入力の記述子が取れずこのフレームは調整なしで描いた時の警告
// （最初はすぐ、その後は 2 秒に 1 回、抑えた回数を添える）。
void ReportSkippedColorGrading() noexcept {
    static CORE::RateLimitedReport report{};
    uint32_t suppressed = 0u;
    if (!report.Allow(suppressed)) {
        return;
    }
    try {
        const RENDER3D::FrameTransientDescriptorStats frame = RENDER3D::GetFrameTransientDescriptorStats();
        LogCombatVfx(CORE::LogLevel::Warn,
                     "[PostProcessing] color grading skipped this frame: tone mapping descriptors unavailable "
                     "(frame transient used " +
                         std::to_string(frame.used) + "/" + std::to_string(frame.capacityPerFrame) + " failedTotal " +
                         std::to_string(frame.failedTotal) + " blockedResets " +
                         std::to_string(frame.blockedResets) + ", suppressed " + std::to_string(suppressed) + ")");
    } catch (...) {
    }
}
} // namespace

void WriteToneMappingParameters(CommonParams& parameters, const ToneMappingSettings& settings, float residualExposure,
                                float radialCurvature, float radialStrength, uint32_t gradingLutSize) {
    const auto color = RENDER3D::COLOR::BuildDisplayColorFrame(
        settings.whiteBalanceTemperature, settings.whiteBalanceTint, settings.contrast, settings.saturation);
    parameters.user[0] = {static_cast<float>(settings.curve), residualExposure, (std::max)(0.01f, settings.gamma),
                          0.0f};
    parameters.user[1] = {color.whiteBalanceR, color.whiteBalanceG, color.whiteBalanceB, color.contrast};
    parameters.user[2] = {color.saturation, radialCurvature, radialStrength, static_cast<float>(gradingLutSize)};
}

void WriteFxaaParameters(CommonParams& parameters, int width, int height, const FxaaSettings& settings) {
    parameters.resolutionX = static_cast<float>((std::max)(1, width));
    parameters.resolutionY = static_cast<float>((std::max)(1, height));
    parameters.user[0] = {parameters.resolutionX, parameters.resolutionY, 1.0f / parameters.resolutionX,
                          1.0f / parameters.resolutionY};
    parameters.user[1] = {1.0f, settings.edgeThreshold, settings.edgeThresholdMin, settings.subpixelQuality};
}

PostProcessingStage::PostProcessingStage()
    : actionScreenDistortionComposite_(std::make_unique<CombatScreenDistortionComposite>()) {}
PostProcessingStage::~PostProcessingStage() = default;

void PostProcessingStage::UpdateContext(const GFX::Context& context) {
    if (context_.device != context.device || context_.deviceGeneration != context.deviceGeneration)
        ClearActionPostFrame();
    context_ = context;
    PostEffect::UpdateContext(context);
    preTemporalChain_.UpdateContext(context);
    globalChain_.UpdateContext(context);
    actionPostChain_.UpdateContext(context);
    sequenceChain_.UpdateContext(context);
    for (auto& level : bloomLevels_)
        level.UpdateContext(context);
    transitionChain_.UpdateContext(context);
    fxaaChain_.UpdateContext(context);
    actionScreenImpulseChain_.UpdateContext(context);
    if (!actionScreenDistortionComposite_) {
        actionScreenDistortionComposite_ = std::make_unique<CombatScreenDistortionComposite>();
    }
    actionScreenDistortionComposite_->UpdateContext(context);
    ldrTarget_.UpdateContext(context);
    temporalOutput_.UpdateContext(context);
    diffusionComposite_.UpdateContext(context);
    sunGlareTarget_.UpdateContext(context);
    automaticExposureMeter_.UpdateContext(context);
    preTemporalChain_.SetDebugName("PostProcessing.PreTemporal");
    globalChain_.SetDebugName("PostProcessing.Global");
    actionPostChain_.SetDebugName("PostProcessing.ProjectAction");
    sequenceChain_.SetDebugName("PostProcessing.Sequence");
    for (size_t i = 0; i < bloomLevels_.size(); ++i)
        bloomLevels_[i].SetDebugName("PostProcessing.Bloom." + std::to_string(i));
    transitionChain_.SetDebugName("PostProcessing.TransitionHDR");
    fxaaChain_.SetDebugName("PostProcessing.FXAA");
    actionScreenImpulseChain_.SetDebugName("PostProcessing.ActionScreenImpulse");
}

void PostProcessingStage::Shutdown() {
    ClearActionPostFrame();
    ClearGlobalEffects();
    ClearTransitionState();
    preTemporalChain_.Finalize();
    globalChain_.Finalize();
    sequenceChain_.Clear();
    sequenceChain_.Finalize();
    sequenceEffect_.reset();
    sequenceEffects_.clear();
    for (auto& level : bloomLevels_)
        level.Finalize();
    transitionChain_.Finalize();
    fxaaChain_.Finalize();
    actionScreenImpulseChain_.Finalize();
    for (BloomPassEffects* effects : {&bloomEffects_, &diffusionEffects_}) {
        effects->downsample.reset();
        effects->upsample.reset();
    }
    activeBloomDownsample_ = nullptr;
    diffusionCompositeEffect_.reset();
    diffusionComposite_.Finalize();
    actionScreenImpulseEffect_.reset();
    if (actionScreenDistortionComposite_) {
        actionScreenDistortionComposite_->Shutdown();
    }
    sunGlareEffect_.reset();
    toneMappingEffect_.reset();
    colorGradingLut_.Release(context_);
    fxaaEffect_.reset();
    ldrTarget_.Finalize();
    temporalOutput_.Finalize();
    sunGlareTarget_.Finalize();
    automaticExposureMeter_.Shutdown();
    bloomDebugStats_ = {};
    sunGlareFrame_ = {};
    sunGlareDebugStats_ = {};
    activeBloomLevelCount_ = 0;
    actionScreenImpulseProvider_.BeginFrame(0u);
    actionScreenImpulseProvider_.MutableDebugState() = {};
    actionCompositeFailureLogged_ = false;
    actionScreenRequestWasActive_ = false;
    dumpNextFrame_ = false;
}

void PostProcessingStage::UpdateCommonParams(float deltaTime, int width, int height) {
    commonParams_.resolutionX = static_cast<float>((std::max)(1, width));
    commonParams_.resolutionY = static_cast<float>((std::max)(1, height));
    commonParams_.deltaTime = deltaTime;
    elapsedTime_ += deltaTime;
    commonParams_.time = elapsedTime_;
    actionScreenImpulseProvider_.BeginFrame(TIME::GetFrameContext().frameIndex);
}

void PostProcessingStage::AdvanceExposure(float deltaTime, const RENDER3D::COLOR::ExposureIllumination& illumination,
                                          bool meterScene) {
    exposureState_ = automaticExposureMeter_.BeginFrame(exposureSettings_, illumination, deltaTime);
    meterScene_ = meterScene;
}

void PostProcessingStage::SetIntensity(float intensity) { commonParams_.intensity = intensity; }

void PostProcessingStage::SetCombo(float combo) { commonParams_.combo = combo; }

bool PostProcessingStage::SetGlobalEffects(std::span<const ResolvedPostLayer> layers, const AssetRegistry* registry) {
    // 資産の再読み込みで定義が差し替わった時は pass を作り直す。
    const uint64_t registryId = registry ? registry->GetInstanceId() : 0u;
    const uint64_t registryRevision = registry ? registry->GetRevision() : 0u;
    const bool sameRegistry =
        activeGlobalRegistryId_ == registryId && activeGlobalRegistryRevision_ == registryRevision;
    std::vector<ActiveGlobalLayer> next;
    next.reserve(layers.size());
    for (const ResolvedPostLayer& layer : layers) {
        if (layer.effectId.empty() || !layer.effect) {
            continue;
        }
        ActiveGlobalLayer active{layer.effectId, layer.effect, {}, layer.values};
        const auto reusable = sameRegistry ? std::find_if(activeGlobalLayers_.begin(), activeGlobalLayers_.end(),
                                                          [&](const ActiveGlobalLayer& candidate) {
                                                              return !candidate.passes.empty() &&
                                                                     candidate.effect == layer.effect &&
                                                                     candidate.effectId == layer.effectId;
                                                          })
                                           : activeGlobalLayers_.end();
        if (reusable != activeGlobalLayers_.end()) {
            active.passes = std::move(reusable->passes);
        } else if (!BuildPostEffectPasses(*layer.effect, registry, active.passes)) {
            continue;
        }
        next.push_back(std::move(active));
    }
    activeGlobalLayers_ = std::move(next);
    activeGlobalRegistryId_ = registryId;
    activeGlobalRegistryRevision_ = registryRevision;
    return !activeGlobalLayers_.empty();
}

RenderTarget2D* PostProcessingStage::ExecuteGlobalLayers(PostEffectPhase phase, RenderTarget2D* output,
                                                         QuadDrawer& quad, RenderTarget2D* sceneDepthOwner,
                                                         const RENDER3D::RenderTextureView* surfaceFeatureMask,
                                                         const RENDER3D::RenderTextureView* screenLayers) {
    auto& chain = phase == PostEffectPhase::PreTemporal ? preTemporalChain_ : globalChain_;
    for (const ActiveGlobalLayer& layer : activeGlobalLayers_) {
        chain.Clear();
        for (size_t index = 0; index < layer.passes.size(); ++index) {
            if (layer.effect->passes[index].phase == phase)
                chain.Add(layer.passes[index].get());
        }
        if (!chain.HasAny()) {
            continue;
        }
        const bool mask = layer.effect->requiresSurfaceFeatureMask;
        const bool depth = layer.effect->requiresSceneDepth;
        const bool layers = layer.effect->requiresScreenLayers;
        // 時間方向に均した深度があればそれを読む（ずらした描画の深度では、輪郭の線が毎フレーム跳ねる）。
        const bool stableDepth = depth && phase != PostEffectPhase::PreTemporal && displayStableSceneDepth_ != nullptr;
        const bool rawDepth = depth && !stableDepth;
        if ((mask && !surfaceFeatureMask) ||
            (rawDepth && (sceneDepthOwner == nullptr || !sceneDepthOwner->GetDepthResource() ||
                          !sceneDepthOwner->BeginDepthShaderRead()))) {
            continue;
        }
        CommonParams params = ResolveGlobalFrameParams(layer);
        params.resolutionX = static_cast<float>(output->GetWidth());
        params.resolutionY = static_cast<float>(output->GetHeight());
        params.displayToScene = RENDER3D::COLOR::MakeViewExposureConstants(exposureState_).z;
        params.displayGamma = toneMappingSettings_.gamma;
        output = chain.Execute(*output, quad, params, 0, 0, mask ? surfaceFeatureMask : nullptr,
                               stableDepth ? displayStableSceneDepth_
                                           : (rawDepth ? sceneDepthOwner->GetDepthResource() : nullptr),
                               layers ? screenLayers : nullptr, layers);
        if (rawDepth) {
            sceneDepthOwner->EndDepthShaderRead();
        }
    }
    chain.Clear();
    return output;
}

bool PostProcessingStage::RequiresSurfaceFeatureMask() const noexcept {
    return std::any_of(activeGlobalLayers_.begin(), activeGlobalLayers_.end(),
                       [](const ActiveGlobalLayer& layer) { return layer.effect->requiresSurfaceFeatureMask; });
}

bool PostProcessingStage::RequiresStableSceneDepth() const noexcept {
    return std::any_of(activeGlobalLayers_.begin(), activeGlobalLayers_.end(), [](const ActiveGlobalLayer& layer) {
        return layer.effect->requiresSceneDepth &&
               std::any_of(layer.effect->passes.begin(), layer.effect->passes.end(),
                           [](const PostEffectPass& pass) { return pass.phase != PostEffectPhase::PreTemporal; });
    });
}

bool PostProcessingStage::SubmitEffectParameter(std::string_view effectId, uint32_t index, uint32_t channelMask,
                                                const DirectX::XMFLOAT4& value, int32_t priority, uint64_t sourceId) {
    const bool active = std::any_of(activeGlobalLayers_.begin(), activeGlobalLayers_.end(),
                                    [effectId](const ActiveGlobalLayer& layer) { return layer.effectId == effectId; });
    if (effectId.empty() || !active || index >= kPostParameterSlotCount || channelMask == 0u ||
        (channelMask & ~15u) != 0u || sourceId == 0u)
        return false;
    const float values[]{value.x, value.y, value.z, value.w};
    for (uint32_t channel = 0; channel < 4u; ++channel)
        if ((channelMask & (1u << channel)) && !std::isfinite(values[channel]))
            return false;
    const auto frame = TIME::GetFrameContext().frameIndex;
    if (effectOverrideFrame_ != frame || effectOverrideId_ != effectId) {
        effectOverrides_ = {};
        effectOverrideFrame_ = frame;
        effectOverrideId_ = effectId;
    }
    for (uint32_t channel = 0; channel < 4u; ++channel) {
        if (!(channelMask & (1u << channel)))
            continue;
        auto& selected = effectOverrides_[index][channel];
        if (selected.sourceId == 0u || priority > selected.priority ||
            (priority == selected.priority && sourceId <= selected.sourceId))
            selected = {values[channel], priority, sourceId};
    }
    return true;
}

bool PostProcessingStage::FindParameterByKey(std::string_view key, std::string& outEffectId, uint32_t& outSlot,
                                             uint32_t& outChannel) const {
    if (key.empty())
        return false;
    const auto lower = [](std::string_view text) {
        std::string out(text);
        std::transform(out.begin(), out.end(), out.begin(),
                       [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
        return out;
    };
    const auto pick = [&](const ActiveGlobalLayer& layer, const VFX::ParamDesc& param) {
        outEffectId = layer.effectId;
        outSlot = param.ref.slot;
        outChannel = param.ref.channel & 3u;
        return outSlot < kPostParameterSlotCount;
    };
    // 1) 引数の名前そのまま。
    for (const ActiveGlobalLayer& layer : activeGlobalLayers_)
        if (layer.effect)
            if (const VFX::ParamDesc* param = FindPostParameter(*layer.effect, key))
                return pick(layer, *param);
    // 2) "前.後"：後が引数の名前に含まれ、前が引数の名前か効果の ID・名前に含まれる。
    const size_t dot = key.rfind('.');
    if (dot == std::string_view::npos || dot == 0u || dot + 1u >= key.size())
        return false;
    const std::string head = lower(key.substr(0, dot));
    const std::string tail = lower(key.substr(dot + 1u));
    for (const ActiveGlobalLayer& layer : activeGlobalLayers_) {
        if (!layer.effect)
            continue;
        const bool effectMatches = lower(layer.effectId).find(head) != std::string::npos ||
                                   lower(layer.effect->name).find(head) != std::string::npos;
        for (const VFX::ParamDesc& param : layer.effect->params) {
            const std::string name = lower(param.key);
            if (name.find(tail) != std::string::npos && (effectMatches || name.find(head) != std::string::npos))
                return pick(layer, param);
        }
    }
    return false;
}

CommonParams PostProcessingStage::ResolveGlobalFrameParams(const ActiveGlobalLayer& layer) const noexcept {
    CommonParams params = commonParams_;
    std::copy(layer.values.begin(), layer.values.end(), std::begin(params.user));
    if (effectOverrideFrame_ != TIME::GetFrameContext().frameIndex || effectOverrideId_ != layer.effectId)
        return params;
    for (size_t index = 0; index < effectOverrides_.size(); ++index) {
        auto& value = params.user[index];
        float* channels[]{&value.x, &value.y, &value.z, &value.w};
        for (size_t channel = 0; channel < 4; ++channel)
            if (effectOverrides_[index][channel].sourceId)
                *channels[channel] = effectOverrides_[index][channel].value;
    }
    return params;
}

void PostProcessingStage::GetRadialScreenWarp(float& curvature, float& strength) const noexcept {
    curvature = strength = 0.0f;
    // 画面の曲げは最初に曲げを宣言した層のパラメーターから読む。SDK の一時上書きも反映する。
    const auto layer = std::find_if(activeGlobalLayers_.begin(), activeGlobalLayers_.end(),
                                    [](const ActiveGlobalLayer& candidate) { return candidate.effect->screenWarp; });
    if (layer == activeGlobalLayers_.end())
        return;
    const CommonParams params = ResolveGlobalFrameParams(*layer);
    const PostScreenWarpBinding& warp = *layer->effect->screenWarp;
    const auto strengthValue = ReadPostParameter(*layer->effect, params.user, warp.strengthParam);
    const auto curvatureValue = ReadPostParameter(*layer->effect, params.user, warp.curvatureParam);
    if (!strengthValue || !curvatureValue)
        return;
    const float value = *strengthValue * params.intensity;
    if (!std::isfinite(*curvatureValue) || !std::isfinite(value))
        return;
    curvature = (std::max)(*curvatureValue, 0.0f);
    strength = std::clamp(value, 0.0f, 1.0f);
}

void PostProcessingStage::ClearGlobalEffects() {
    effectOverrides_ = {};
    effectOverrideId_.clear();
    effectOverrideFrame_ = (std::numeric_limits<uint64_t>::max)();
    activeGlobalRegistryId_ = activeGlobalRegistryRevision_ = 0u;
    preTemporalChain_.Clear();
    globalChain_.Clear();
    activeGlobalLayers_.clear();
}

BloomSettings PostProcessingStage::SanitizeBloomSettings(const BloomSettings& settings) const {
    BloomSettings result = settings;
    const BloomSettings defaults{};
    if (!std::isfinite(result.threshold)) {
        result.threshold = defaults.threshold;
    }
    if (!std::isfinite(result.intensity)) {
        result.intensity = defaults.intensity;
    }
    if (!std::isfinite(result.radius)) {
        result.radius = defaults.radius;
    }
    if (!std::isfinite(result.screenLayerScale)) {
        result.screenLayerScale = defaults.screenLayerScale;
    }
    result.threshold = std::clamp(result.threshold, 0.0f, 10.0f);
    result.intensity = std::clamp(result.intensity, 0.0f, 5.0f);
    result.radius = std::clamp(result.radius, 0.0f, 8.0f);
    result.screenLayerScale = std::clamp(result.screenLayerScale, 0.0f, 1.0f);
    result.downsampleCount =
        std::clamp<uint32_t>(result.downsampleCount, 1u, static_cast<uint32_t>(bloomLevels_.size()));
    return result;
}

void PostProcessingStage::SetBloomSettings(const BloomSettings& settings) {
    bloomSettings_ = SanitizeBloomSettings(settings);
}

void PostProcessingStage::SetDiffusionSettings(const BloomSettings& settings) {
    diffusionSettings_ = SanitizeBloomSettings(settings);
}

void PostProcessingStage::SetColorGrading(const ColorGradingSettings& settings,
                                          std::shared_ptr<const ASSETS::COLOR::ColorLutAsset> lut) {
    colorGradingLut_.SetSource(settings, std::move(lut));
}

void PostProcessingStage::SetToneMappingSettings(const ToneMappingSettings& settings) {
    toneMappingSettings_ = settings;
}

void PostProcessingStage::SetExposureSettings(const RENDER3D::COLOR::ExposureSettings& settings) {
    exposureSettings_ = settings;
}

void PostProcessingStage::SetFxaaSettings(const FxaaSettings& settings) {
    fxaaSettings_ = settings;
    fxaaSettings_.edgeThreshold = std::clamp(fxaaSettings_.edgeThreshold, 0.0312f, 0.333f);
    fxaaSettings_.edgeThresholdMin = std::clamp(fxaaSettings_.edgeThresholdMin, 0.0f, 0.0833f);
    fxaaSettings_.subpixelQuality = std::clamp(fxaaSettings_.subpixelQuality, 0.0f, 1.0f);
}

void PostProcessingStage::SetSunGlareFrame(const SunGlareFrame& frame) {
    const SunGlareFrame defaults{};
    const auto finiteOr = [](float value, float fallback) { return std::isfinite(value) ? value : fallback; };
    sunGlareFrame_ = frame;
    sunGlareFrame_.sunUvX = finiteOr(frame.sunUvX, defaults.sunUvX);
    sunGlareFrame_.sunUvY = finiteOr(frame.sunUvY, defaults.sunUvY);
    sunGlareFrame_.coreRadius = std::clamp(finiteOr(frame.coreRadius, defaults.coreRadius), 0.0005f, 0.25f);
    sunGlareFrame_.colorR = std::clamp(finiteOr(frame.colorR, defaults.colorR), 0.0f, 64.0f);
    sunGlareFrame_.colorG = std::clamp(finiteOr(frame.colorG, defaults.colorG), 0.0f, 64.0f);
    sunGlareFrame_.colorB = std::clamp(finiteOr(frame.colorB, defaults.colorB), 0.0f, 64.0f);
    sunGlareFrame_.intensity = std::clamp(finiteOr(frame.intensity, defaults.intensity), 0.0f, 64.0f);
    sunGlareFrame_.haloRadius =
        std::clamp(finiteOr(frame.haloRadius, defaults.haloRadius), sunGlareFrame_.coreRadius, 1.0f);
    sunGlareFrame_.haloFalloff = std::clamp(finiteOr(frame.haloFalloff, defaults.haloFalloff), 0.25f, 16.0f);
    sunGlareFrame_.streakIntensity = std::clamp(finiteOr(frame.streakIntensity, defaults.streakIntensity), 0.0f, 4.0f);
    sunGlareFrame_.streakLength = std::clamp(finiteOr(frame.streakLength, defaults.streakLength), 0.001f, 2.0f);
    sunGlareFrame_.occlusionRadius =
        std::clamp(finiteOr(frame.occlusionRadius, defaults.occlusionRadius), 0.001f, 0.25f);
    sunGlareFrame_.edgeFade = std::clamp(finiteOr(frame.edgeFade, defaults.edgeFade), 0.001f, 0.5f);
    sunGlareFrame_.maxRadiance = std::clamp(finiteOr(frame.maxRadiance, defaults.maxRadiance), 0.1f, 4096.0f);
    sunGlareFrame_.enabled =
        frame.enabled && sunGlareFrame_.intensity > 0.0f &&
        (sunGlareFrame_.colorR > 0.0f || sunGlareFrame_.colorG > 0.0f || sunGlareFrame_.colorB > 0.0f);
}

void PostProcessingStage::ClearSunGlareFrame() {
    sunGlareFrame_ = {};
    sunGlareDebugStats_ = {};
}

void PostProcessingStage::SetActionScreenDistortionMask(const PostProcessingStage::ActionScreenDistortionMask& mask) {
    actionScreenImpulseProvider_.SubmitMask(mask);
}

void PostProcessingStage::SetActionScreenDistortionAccent(
    const PostProcessingStage::ActionScreenDistortionAccent& accent) {
    actionScreenImpulseProvider_.SubmitAccent(accent);
}

void PostProcessingStage::SetTransitionState(const TransitionVisualState& state) {
    if (!state.active) {
        ClearTransitionState();
        return;
    }
    std::string profileId = state.profileId.empty() ? "noise_wipe" : state.profileId;
    if (activeTransitionProfileId_ != profileId || !transitionEffect_) {
        TransitionProfile profile{};
        bool profileReady = TransitionProfile::LoadById(profileId, profile);
        if (!profileReady) {
            profileId = "noise_wipe";
            profileReady = TransitionProfile::LoadById(profileId, profile);
        }
        std::unique_ptr<PostEffect> effect{};
        if (profileReady) {
            effect = std::make_unique<PostEffect>();
            profileReady = effect->LoadPixelShader({.programId = profile.programId, .entryId = profile.entryId});
        }
        if (profileReady) {
            activeTransitionProfile_ = std::move(profile);
            activeTransitionProfileId_ = profileId;
            transitionEffect_ = std::move(effect);
            transitionChain_.Clear();
            transitionChain_.Add(transitionEffect_.get());
        } else if (!transitionEffect_) {
            transitionActive_ = false;
            return;
        }
    }
    transitionActive_ = true;
    transitionParams_ = commonParams_;
    activeTransitionProfile_.ApplyToCommonParams(transitionParams_);
    transitionParams_.user[14] = {std::clamp(state.progress, 0.0f, 1.0f), state.isTransitionIn ? 1.0f : 0.0f, 0.0f,
                                  0.0f};
}

void PostProcessingStage::ClearTransitionState() {
    transitionActive_ = false;
    activeTransitionProfileId_.clear();
    activeTransitionProfile_ = TransitionProfile{};
    transitionChain_.Clear();
    transitionEffect_.reset();
    transitionParams_ = CommonParams{};
}

const FxaaSettings& PostProcessingStage::GetFxaaSettings() const { return fxaaSettings_; }

const BloomDebugStats& PostProcessingStage::GetBloomDebugStats() const { return bloomDebugStats_; }

const SunGlareDebugStats& PostProcessingStage::GetSunGlareDebugStats() const { return sunGlareDebugStats_; }

const ActionScreenImpulseProvider::DebugState& PostProcessingStage::GetActionScreenImpulseDebugState() const {
    return actionScreenImpulseProvider_.GetDebugState();
}

const RENDER3D::COLOR::ExposureFrameState& PostProcessingStage::GetExposureState() const { return exposureState_; }

const RENDER3D::COLOR::AutomaticExposureDebugState& PostProcessingStage::GetAutomaticExposureDebugState() const {
    return automaticExposureMeter_.GetDebugState();
}

void PostProcessingStage::RequestFrameDump() { dumpNextFrame_ = true; }

bool PostProcessingStage::EnsureToneMappingEffect() {
    if (toneMappingEffect_)
        return true;
    auto effect = std::make_unique<PostEffect>();
    if (!effect->LoadPixelShader({.programId = "HIKARI.EngineShader.Post_ToneMappingPS"})) {
        LogState("ToneMapping effect load failed");
        return false;
    }
    toneMappingEffect_ = std::move(effect);
    return true;
}

bool PostProcessingStage::EnsureFxaaEffect() {
    if (fxaaEffect_ && fxaaChain_.HasAny())
        return true;
    if (!fxaaEffect_) {
        auto effect = std::make_unique<PostEffect>();
        if (!effect->LoadPixelShader({.programId = "HIKARI.EngineShader.Post_FXAA"})) {
            LogState("FXAA effect load failed");
            return false;
        }
        fxaaEffect_ = std::move(effect);
    }
    fxaaChain_.Clear();
    fxaaChain_.Add(fxaaEffect_.get());
    return true;
}

bool PostProcessingStage::EnsureSunGlareEffect() {
    if (sunGlareEffect_)
        return true;
    auto effect = std::make_unique<PostEffect>();
    if (!effect->LoadPixelShader({.programId = "HIKARI.EngineShader.Post_SunGlarePS"})) {
        LogState("Sun glare effect load failed");
        return false;
    }
    sunGlareEffect_ = std::move(effect);
    return true;
}

bool PostProcessingStage::EnsureActionScreenImpulseEffect() {
    if (actionScreenImpulseEffect_ && actionScreenImpulseChain_.HasAny()) {
        return true;
    }
    if (!actionScreenImpulseEffect_) {
        auto effect = std::make_unique<PostEffect>();
        if (!effect->LoadPixelShader({.programId = "HIKARI.EngineShader.Post_ActionScreenImpulse"})) {
            LogState("Action screen impulse effect load failed");
            return false;
        }
        actionScreenImpulseEffect_ = std::move(effect);
    }
    actionScreenImpulseChain_.Clear();
    actionScreenImpulseChain_.Add(actionScreenImpulseEffect_.get());
    return true;
}

bool PostProcessingStage::EnsureBloomEffects(uint32_t levelCount, BloomPassEffects& effects) {
    if (!effects.downsample || !effects.upsample) {
        auto downsample = std::make_unique<PostEffect>();
        auto upsample = std::make_unique<PostEffect>();
        if (!downsample->LoadPixelShader({.programId = "HIKARI.EngineShader.Post_BloomDownsamplePS"}) ||
            !upsample->LoadPixelShader({.programId = "HIKARI.EngineShader.Post_BloomUpsamplePS"}))
            return false;
        effects.downsample = std::move(downsample);
        effects.upsample = std::move(upsample);
        activeBloomLevelCount_ = 0;
    }
    if (activeBloomLevelCount_ != levelCount || activeBloomDownsample_ != effects.downsample.get()) {
        // 全段が同じ縮小 shader を共有する。PostEffect は draw ごとの定数を保持する。
        for (uint32_t i = 0; i < bloomLevels_.size(); ++i) {
            bloomLevels_[i].Clear();
            if (i < levelCount)
                bloomLevels_[i].Add(effects.downsample.get());
        }
        activeBloomLevelCount_ = levelCount;
        activeBloomDownsample_ = effects.downsample.get();
    }
    return true;
}

RenderTarget2D* PostProcessingStage::ApplyGlow(RenderTarget2D& scene, QuadDrawer& quad,
                                               const RENDER3D::RenderTextureView* screenLayers, bool& bloomApplied,
                                               bool& diffusionApplied) {
    bloomApplied = false;
    diffusionApplied = false;
    float curvature = 0.0f;
    float strength = 0.0f;
    GetRadialScreenWarp(curvature, strength);
    // 泛光も柔光も、合成する前の同じ場面色から作る。段の目標は共用なので、柔光を先に作って別の目標へ
    // c + d / (1 + c) で合成し、泛光はその後に元の場面色から作って加算する。
    RenderTarget2D* output = &scene;
    RenderTarget2D* diffusion =
        ApplyBloom(scene, quad, diffusionSettings_, diffusionDebugStats_, diffusionEffects_, screenLayers);
    if (diffusion && diffusion->GetResource()) {
        if (RenderTarget2D* combined = CompositeDiffusion(scene, *diffusion, quad, curvature * strength)) {
            output = combined;
            diffusionApplied = true;
        } else {
            diffusionDebugStats_.failed = true;
        }
    } else if (!diffusionSettings_.enabled && diffusionComposite_.GetResource() && &scene != &diffusionComposite_) {
        // 柔光を切ったら合成の目標を返す（解放はフレームの退役を待つ）。
        diffusionComposite_.Finalize();
    }
    RenderTarget2D* bloom = ApplyBloom(scene, quad, bloomSettings_, bloomDebugStats_, bloomEffects_, screenLayers);
    if (bloom && bloom->GetResource()) {
        output->Rebind();
        if (quad.SetOutputFormat(output->GetFormat())) {
            quad.DrawBlended(bloom->GetSrvHeap(), bloom->GetSrvGpu(), BlendOption::Additive, curvature * strength);
            bloomApplied = true;
        }
        output->EndCapture();
    }
    return output;
}

RenderTarget2D* PostProcessingStage::CompositeDiffusion(RenderTarget2D& scene, RenderTarget2D& diffusion,
                                                        QuadDrawer& quad, float readabilityCurvature) {
    if (!scene.GetResource() || !diffusion.GetResource() || !context_.device || !context_.srvHeap ||
        !context_.deferredReleaseQueue || context_.currentFrameRetireFenceValue == 0u) {
        ReportSkippedGlow("diffusion", "graphics context or inputs unavailable");
        return nullptr;
    }
    if (&scene == &diffusionComposite_) {
        // 合成の目標を入力にすると、同じ貼り図を読みながら書くことになる。
        ReportSkippedGlow("diffusion", "input is the composite target");
        return nullptr;
    }
    if (!diffusionCompositeEffect_) {
        auto effect = std::make_unique<PostEffect>();
        if (!effect->LoadPixelShader({.programId = "HIKARI.EngineShader.Post_DiffusionCompositePS"})) {
            ReportSkippedGlow("diffusion", "composite shader unavailable");
            return nullptr;
        }
        diffusionCompositeEffect_ = std::move(effect);
    }
    diffusionComposite_.UpdateContext(context_);
    const bool invalid = !diffusionComposite_.GetResource() || diffusionComposite_.GetWidth() != scene.GetWidth() ||
                         diffusionComposite_.GetHeight() != scene.GetHeight() ||
                         diffusionComposite_.GetFormat() != scene.GetFormat() || diffusionComposite_.HasDepth();
    if (invalid) {
        diffusionComposite_.Finalize();
        diffusionComposite_.SetDebugName("PostProcessing.DiffusionComposite");
        if (!diffusionComposite_.Init(GFX::VIDEO_MEMORY::Owner::Post, scene.GetWidth(), scene.GetHeight(),
                                      scene.GetFormat(), false, {0, 0, 0, 0})) {
            ReportSkippedGlow("diffusion", "composite target allocation failed");
            return nullptr;
        }
    }
    // 場面色（t0）と柔光（t1）を一フレームだけの区画に並べる。補助の表（t1〜t3）の残りは t2 に柔光、t3 は空。
    const RENDER3D::FrameTransientDescriptorSpan inputs = RENDER3D::AllocateFrameTransientDescriptors(
        context_, 1u + ASSETS::SHADER::kPostEffectAuxiliaryTextureCount, RENDER3D::FrameTransientDescriptorUser::PostChain);
    if (!inputs) {
        ReportSkippedGlow("diffusion", "frame transient descriptors exhausted");
        return nullptr;
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Texture2D.MipLevels = 1u;
    view.Format = scene.GetFormat();
    context_.device->CreateShaderResourceView(scene.GetResource(), &view, inputs.Cpu(0u));
    view.Format = diffusion.GetFormat();
    context_.device->CreateShaderResourceView(diffusion.GetResource(), &view, inputs.Cpu(1u));
    context_.device->CreateShaderResourceView(diffusion.GetResource(), &view, inputs.Cpu(2u));
    context_.device->CreateShaderResourceView(nullptr, &view, inputs.Cpu(3u));
    diffusionComposite_.BeginCapture(0, 0, 0, 0);
    if (!quad.SetOutputFormat(diffusionComposite_.GetFormat())) {
        diffusionComposite_.EndCapture();
        ReportSkippedGlow("diffusion", "composite output format unsupported");
        return nullptr;
    }
    quad.SetInputTexture(context_.srvHeap, inputs.Gpu(0u), inputs.Gpu(1u));
    CommonParams params = commonParams_;
    params.user[0] = {readabilityCurvature, RENDER3D::COLOR::MakeViewExposureConstants(exposureState_).z, 0, 0};
    diffusionCompositeEffect_->ApplyCommonParams(params);
    const bool drawn = diffusionCompositeEffect_->BindAndDraw(quad);
    diffusionComposite_.EndCapture();
    if (!drawn) {
        ReportSkippedGlow("diffusion", "composite draw failed");
        return nullptr;
    }
    return &diffusionComposite_;
}

bool PostProcessingStage::EnsureLdrTarget(int width, int height, DXGI_FORMAT format) {
    if (width <= 0 || height <= 0 || format == DXGI_FORMAT_UNKNOWN)
        return false;
    ldrTarget_.UpdateContext(context_);
    const bool invalid = !ldrTarget_.GetResource() || ldrTarget_.GetWidth() != width ||
                         ldrTarget_.GetHeight() != height || ldrTarget_.GetFormat() != format || ldrTarget_.HasDepth();
    if (!invalid)
        return true;
    ldrTarget_.Finalize();
    ldrTarget_.SetDebugName("PostProcessing.ToneMappedLDR");
    return ldrTarget_.Init(GFX::VIDEO_MEMORY::Owner::Post, width, height, format, false, {0, 0, 0, 1});
}

bool PostProcessingStage::EnsureTemporalOutput(int width, int height, DXGI_FORMAT format) {
    if (width <= 0 || height <= 0 || format == DXGI_FORMAT_UNKNOWN)
        return false;
    temporalOutput_.UpdateContext(context_);
    const bool invalid = !temporalOutput_.GetResource() || temporalOutput_.GetWidth() != width ||
                         temporalOutput_.GetHeight() != height || temporalOutput_.GetFormat() != format ||
                         temporalOutput_.HasDepth();
    if (!invalid)
        return true;
    temporalOutput_.Finalize();
    temporalOutput_.SetDebugName("PostProcessing.TemporalOutput");
    return temporalOutput_.Init(GFX::VIDEO_MEMORY::Owner::Post, width, height, format, false, {0, 0, 0, 0});
}

bool PostProcessingStage::EnsureSunGlareTarget(int width, int height) {
    if (width <= 0 || height <= 0)
        return false;
    const int targetWidth = (std::max)((width + 3) / 4, 1);
    const int targetHeight = (std::max)((height + 3) / 4, 1);
    sunGlareTarget_.UpdateContext(context_);
    const bool invalid = !sunGlareTarget_.GetResource() || sunGlareTarget_.GetWidth() != targetWidth ||
                         sunGlareTarget_.GetHeight() != targetHeight ||
                         sunGlareTarget_.GetFormat() != DXGI_FORMAT_R16G16B16A16_FLOAT || sunGlareTarget_.HasDepth();
    if (!invalid)
        return true;
    sunGlareTarget_.Finalize();
    sunGlareTarget_.SetDebugName("PostProcessing.SunGlareQuarterRes");
    return sunGlareTarget_.Init(GFX::VIDEO_MEMORY::Owner::Post, targetWidth, targetHeight,
                                DXGI_FORMAT_R16G16B16A16_FLOAT, false, {0, 0, 0, 0});
}

bool PostProcessingStage::ApplySunGlare(RenderTarget2D& source, RenderTarget2D& sceneDepthOwner, QuadDrawer& quad) {
    sunGlareDebugStats_ = {};
    sunGlareDebugStats_.requested = sunGlareFrame_.enabled;
    sunGlareDebugStats_.sunUvX = sunGlareFrame_.sunUvX;
    sunGlareDebugStats_.sunUvY = sunGlareFrame_.sunUvY;
    sunGlareDebugStats_.intensity = sunGlareFrame_.intensity;
    if (!sunGlareFrame_.enabled || !source.GetResource() || !sceneDepthOwner.GetDepthResource() ||
        sceneDepthOwner.GetDepthSrvGpu().ptr == 0) {
        return false;
    }
    if (!EnsureSunGlareEffect() || !EnsureSunGlareTarget(source.GetWidth(), source.GetHeight())) {
        sunGlareDebugStats_.failed = true;
        return false;
    }

    sunGlareDebugStats_.textureWidth = sunGlareTarget_.GetWidth();
    sunGlareDebugStats_.textureHeight = sunGlareTarget_.GetHeight();
    if (!sceneDepthOwner.BeginDepthShaderRead()) {
        sunGlareDebugStats_.failed = true;
        return false;
    }

    sunGlareTarget_.BeginCapture(0, 0, 0, 0);
    bool rendered = quad.SetOutputFormat(sunGlareTarget_.GetFormat());
    if (rendered) {
        // 雲に隠れる割合は、このフレームに合成した雲の画を太陽の位置で読む。雲を描いていないフレームは深度を
        // 代わりに結び、shader は読まない。
        const D3D12_GPU_DESCRIPTOR_HANDLE cloudOpacity =
            RENDER3D::CLOUDS::GetCloudScreenOpacity(TIME::GetFrameContext().frameIndex);
        const bool cloudsReadable = cloudOpacity.ptr != 0 && sceneDepthOwner.GetSrvHeap() == context_.srvHeap;
        quad.SetInputTexture(sceneDepthOwner.GetSrvHeap(), sceneDepthOwner.GetDepthSrvGpu(),
                             cloudsReadable ? cloudOpacity : sceneDepthOwner.GetDepthSrvGpu());
        CommonParams parameters = commonParams_;
        parameters.resolutionX = static_cast<float>(sunGlareTarget_.GetWidth());
        parameters.resolutionY = static_cast<float>(sunGlareTarget_.GetHeight());
        // 光芒は表示参照の明るさ。前露出した HDR 目標へは P/E を掛けて足す。
        const float displayToScene = RENDER3D::COLOR::MakeViewExposureConstants(exposureState_).z;
        parameters.user[0] = {sunGlareFrame_.sunUvX, sunGlareFrame_.sunUvY, sunGlareFrame_.coreRadius,
                              sunGlareFrame_.intensity * displayToScene};
        parameters.user[1] = {sunGlareFrame_.colorR, sunGlareFrame_.colorG, sunGlareFrame_.colorB,
                              sunGlareFrame_.maxRadiance * displayToScene};
        parameters.user[2] = {sunGlareFrame_.haloRadius, sunGlareFrame_.haloFalloff, sunGlareFrame_.streakIntensity,
                              sunGlareFrame_.streakLength};
        parameters.user[3] = {sunGlareFrame_.occlusionRadius, sunGlareFrame_.edgeFade,
                              static_cast<float>(sceneDepthOwner.GetWidth()),
                              static_cast<float>(sceneDepthOwner.GetHeight())};
        parameters.user[4] = {sunGlareFrame_.shaftIntensity, sunGlareFrame_.shaftLength, sunGlareFrame_.shaftDecay,
                              sunGlareFrame_.ghostIntensity};
        parameters.user[5] = {cloudsReadable ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
        sunGlareEffect_->ApplyCommonParams(parameters);
        rendered = sunGlareEffect_->BindAndDraw(quad);
    }
    sunGlareTarget_.EndCapture();
    sceneDepthOwner.EndDepthShaderRead();
    if (!rendered) {
        sunGlareDebugStats_.failed = true;
        return false;
    }

    source.Rebind();
    if (!quad.SetOutputFormat(source.GetFormat())) {
        source.EndCapture();
        sunGlareDebugStats_.failed = true;
        return false;
    }
    quad.DrawBlended(sunGlareTarget_.GetSrvHeap(), sunGlareTarget_.GetSrvGpu(), BlendOption::Additive);
    source.EndCapture();
    sunGlareDebugStats_.active = true;
    sunGlareDebugStats_.initialized = true;
    return true;
}

RenderTarget2D* PostProcessingStage::NormalizeTemporalOutput(RenderTarget2D& source, uint32_t width, uint32_t height,
                                                             QuadDrawer& quad) {
    if (!EnsureTemporalOutput(static_cast<int>(width), static_cast<int>(height), source.GetFormat()))
        return nullptr;
    temporalOutput_.BeginCapture(0, 0, 0, 0);
    const bool ready = quad.SetOutputFormat(temporalOutput_.GetFormat());
    if (ready)
        quad.DrawFullscreen(source.GetSrvHeap(), source.GetSrvGpu());
    temporalOutput_.EndCapture();
    return ready ? &temporalOutput_ : nullptr;
}

RenderTarget2D* PostProcessingStage::ApplyBloom(RenderTarget2D& source, QuadDrawer& quad, const BloomSettings& settings,
                                                BloomDebugStats& stats, BloomPassEffects& effects,
                                                const RENDER3D::RenderTextureView* screenLayers) {
    stats = {};
    stats.enabled = settings.enabled;
    stats.threshold = settings.threshold;
    stats.intensity = settings.intensity;
    stats.radius = settings.radius;
    stats.downsampleCount =
        std::clamp<uint32_t>(settings.downsampleCount, 1u, static_cast<uint32_t>(bloomLevels_.size()));
    stats.textureWidth = source.GetWidth();
    stats.textureHeight = source.GetHeight();
    if (!source.GetResource() || !settings.enabled || settings.intensity <= 0.0f) {
        return nullptr;
    }
    if (!EnsureBloomEffects(stats.downsampleCount, effects)) {
        stats.failed = true;
        ReportSkippedGlow(effects.label, "shaders unavailable");
        return nullptr;
    }
    // 半解像度から 1/2 ずつ縮小し、小さい段から順にテントで広げて一つ上の段へ足し戻す。
    // 各段は同じ明るさを持つので、全段の和が intensity 倍になるよう先頭の段で段数で割る。
    const uint32_t count = stats.downsampleCount;
    // 閾値は露出後の明るさ。縮小 shader が場面色の空間へ P/E で戻す。
    const float displayToScene = RENDER3D::COLOR::MakeViewExposureConstants(exposureState_).z;
    std::array<RenderTarget2D*, std::tuple_size_v<decltype(bloomLevels_)>> outputs{};
    // 屏幕深度层 0 の画素を減らす時は、先頭の段に層を t3 で渡す（項目の後処理と同じ枠）。
    const bool layerScale = screenLayers != nullptr && screenLayers->IsSampleable() && settings.screenLayerScale < 1.0f;
    RenderTarget2D* input = &source;
    int width = (std::max)((source.GetWidth() + 1) / 2, 1);
    int height = (std::max)((source.GetHeight() + 1) / 2, 1);
    stats.textureWidth = width;
    stats.textureHeight = height;
    for (uint32_t i = 0; i < count; ++i) {
        CommonParams params = commonParams_;
        const bool masked = i == 0 && layerScale;
        params.user[0] = {settings.threshold, settings.intensity / float(count), i == 0 ? 1.0f : 0.0f,
                          std::clamp(settings.screenLayerScale, 0.0f, 1.0f)};
        params.user[1] = {1.0f / float(input->GetWidth()), 1.0f / float(input->GetHeight()), displayToScene,
                          masked ? 1.0f : 0.0f};
        params.user[2] = {i == 0 && settings.thresholdMask ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
        outputs[i] = bloomLevels_[i].Execute(*input, quad, params, width, height, nullptr, nullptr,
                                             masked ? screenLayers : nullptr);
        if (outputs[i] == nullptr || outputs[i] == input || !outputs[i]->GetResource()) {
            stats.failed = true;
            ReportSkippedGlow(effects.label, "downsample level failed");
            return nullptr;
        }
        input = outputs[i];
        width = (std::max)((width + 1) / 2, 1);
        height = (std::max)((height + 1) / 2, 1);
    }
    for (uint32_t i = count - 1; i > 0; --i) {
        CommonParams params = commonParams_;
        params.user[0] = {settings.radius, 0, 0, 0};
        params.user[1] = {1.0f / float(outputs[i]->GetWidth()), 1.0f / float(outputs[i]->GetHeight()), 0, 0};
        outputs[i - 1]->Rebind();
        if (!quad.SetOutputFormat(outputs[i - 1]->GetFormat())) {
            outputs[i - 1]->EndCapture();
            stats.failed = true;
            ReportSkippedGlow(effects.label, "upsample output format unsupported");
            return nullptr;
        }
        quad.SetInputTexture(outputs[i]->GetSrvHeap(), outputs[i]->GetSrvGpu());
        effects.upsample->ApplyCommonParams(params);
        const bool drawn = effects.upsample->BindAndDraw(quad, true);
        outputs[i - 1]->EndCapture();
        if (!drawn) {
            stats.failed = true;
            ReportSkippedGlow(effects.label, "upsample draw failed");
            return nullptr;
        }
    }
    stats.initialized = true;
    stats.passCount = 2u * count - 1u;
    return outputs[0];
}

RenderTarget2D* PostProcessingStage::ApplyActionScreenImpulse(RenderTarget2D& source, QuadDrawer& quad) {
    auto& debug = actionScreenImpulseProvider_.MutableDebugState();
    const uint64_t absoluteFrame = TIME::GetFrameContext().frameIndex;
    debug.frameIndex = absoluteFrame;
    debug.gfxFrameSlot = context_.frameIndex;
    debug.requested = actionScreenImpulseProvider_.IsCurrent(absoluteFrame);
    debug.submitFrameIndex = actionScreenImpulseProvider_.GetFrameIndex();
    const auto& mask = actionScreenImpulseProvider_.GetMask();
    debug.maskProvided = mask.texture.resource != nullptr;
    const auto& accent = actionScreenImpulseProvider_.GetAccent();
    debug.accentProvided = accent.texture.resource != nullptr;
    // 演出の調色は廃止した。着色器の定数の配置は残し、重みには常に 0 を渡す。
    const ActionScreenImpulseProvider::CinematicGrade cinematicGrade{};
    const bool maskForFrame = mask.IsValid(absoluteFrame);
    const bool accentForFrame = accent.IsValid(absoluteFrame);
    debug.maskCompatible = maskForFrame && source.GetResource() != nullptr;
    debug.accentCompatible = accentForFrame && source.GetResource() != nullptr;
    if (!debug.requested || source.GetResource() == nullptr) {
        debug.bypassed = true;
        if (!debug.requested) {
            actionScreenRequestWasActive_ = false;
            actionCompositeFailureLogged_ = false;
        }
        return &source;
    }
    debug.providerReady = true;

    CommonParams params = commonParams_;
    actionScreenImpulseProvider_.ApplyParams(params);

    // This pass is deliberately separate from the one-SRV general post
    // chain: it binds scene+t1 mask+t2 accent in a frame-local heap and
    // therefore supports the same-path trail layers.
    if (actionScreenDistortionComposite_) {
        RenderTarget2D* compositeOutput = nullptr;
        bool maskApplied = false;
        bool accentApplied = false;
        if (actionScreenDistortionComposite_->Execute(
                source, debug.maskCompatible ? &mask : nullptr, debug.accentCompatible ? &accent : nullptr,
                cinematicGrade, params, absoluteFrame, compositeOutput, maskApplied, accentApplied)) {
            debug.pipelineReady = true;
            debug.executed =
                compositeOutput != nullptr && compositeOutput != &source && compositeOutput->GetResource() != nullptr;
            debug.maskApplied = maskApplied;
            debug.accentApplied = accentApplied;
            debug.composited = debug.executed;
            if (debug.composited) {
                if (!actionScreenRequestWasActive_) {
                    std::ostringstream stream;
                    stream << "[CombatVfx][ScreenDistortion] composited"
                           << " mask=" << debug.maskApplied << " accent=" << debug.accentApplied
                           << " frame=" << absoluteFrame;
                    LogCombatVfx(CORE::LogLevel::Info, stream.str());
                }
                actionScreenRequestWasActive_ = true;
                actionCompositeFailureLogged_ = false;
                return compositeOutput;
            }
            debug.failed = true;
        }
    }

    // A one-SRV fallback keeps the pass alive if the optional two-texture
    // path cannot initialize (for example while a device is being
    // recreated). It intentionally cannot reproduce the mask.
    if (debug.maskCompatible && !actionCompositeFailureLogged_) {
        LogCombatVfx(CORE::LogLevel::Warn, "[CombatVfx][ScreenDistortion] dedicated composite failed; "
                                           "trail mask cannot use the guard-only fallback");
        actionCompositeFailureLogged_ = true;
    }
    if (!EnsureActionScreenImpulseEffect()) {
        debug.failed = true;
        return &source;
    }
    debug.pipelineReady = true;

    RenderTarget2D* output = actionScreenImpulseChain_.Execute(source, quad, params);
    debug.executed = output != nullptr && output != &source && output->GetResource() != nullptr;
    debug.maskApplied = false;
    debug.composited = debug.executed;
    if (!debug.composited) {
        debug.failed = true;
        return &source;
    }
    if (!actionScreenRequestWasActive_) {
        std::ostringstream stream;
        stream << "[CombatVfx][ScreenDistortion] guard fallback composited"
               << " frame=" << absoluteFrame;
        LogCombatVfx(CORE::LogLevel::Info, stream.str());
    }
    actionScreenRequestWasActive_ = true;
    return output;
}

RenderTarget2D* PostProcessingStage::ApplyFxaa(RenderTarget2D& source, QuadDrawer& quad) {
    if (!source.GetResource() || !EnsureFxaaEffect())
        return nullptr;
    CommonParams parameters = commonParams_;
    WriteFxaaParameters(parameters, source.GetWidth(), source.GetHeight(), fxaaSettings_);
    return fxaaChain_.Execute(source, quad, parameters);
}

RenderTarget2D* PostProcessingStage::ResolvePreTemporal(RenderTarget2D& source, QuadDrawer& quad,
                                                        RenderTarget2D& sceneDepthOwner,
                                                        const RENDER3D::RenderTextureView* surfaceFeatureMask,
                                                        MATH::Vec2 rasterJitterPixels,
                                                        const RENDER3D::RenderTextureView* screenLayers) {
    // 前のビューの補助深度は使わず、色と同じ jitter の現フレーム深度で線を作る。
    displayStableSceneDepth_ = nullptr;
    // 測光は描線を加える前の HDR を読む。線の濃さが自動露出へ戻る循環を作らない。
    if (meterScene_)
        (void)automaticExposureMeter_.QueueMeasurement(source, exposureState_.preExposure,
                                                       TIME::GetFrameContext().frameIndex);
    commonParams_.rasterJitterX = rasterJitterPixels.x;
    commonParams_.rasterJitterY = rasterJitterPixels.y;
    auto* output = ExecuteGlobalLayers(PostEffectPhase::PreTemporal, &source, quad, &sceneDepthOwner,
                                       surfaceFeatureMask, screenLayers);
    commonParams_.rasterJitterX = commonParams_.rasterJitterY = 0.0f;
    return output;
}

RenderTarget2D* PostProcessingStage::ResolveHdr(RenderTarget2D& source, QuadDrawer& quad, bool debugOutput,
                                                const char* temporalBackend, bool lightingEnabled,
                                                RenderTarget2D* sceneDepthOwner,
                                                const RENDER3D::RenderTextureView* surfaceFeatureMask,
                                                RenderTarget2D* preservedVfx, ID3D12Resource* stableSceneDepth,
                                                const RENDER3D::RenderTextureView* screenLayers) {
    RenderTarget2D* output = &source;
    commonParams_.resolutionX = static_cast<float>((std::max)(1, output->GetWidth()));
    commonParams_.resolutionY = static_cast<float>((std::max)(1, output->GetHeight()));
    if (!debugOutput && sceneDepthOwner != nullptr) {
        (void)ApplySunGlare(*output, *sceneDepthOwner, quad);
    } else {
        sunGlareDebugStats_ = {};
        sunGlareDebugStats_.requested = sunGlareFrame_.enabled;
    }
    displaySceneDepthOwner_ = debugOutput ? nullptr : sceneDepthOwner;
    displaySurfaceFeatureMask_ = debugOutput ? nullptr : surfaceFeatureMask;
    displayStableSceneDepth_ = debugOutput ? nullptr : stableSceneDepth;
    displayScreenLayers_ = !debugOutput && screenLayers ? *screenLayers : RENDER3D::RenderTextureView{};
    if (!debugOutput) {
        output = ExecuteGlobalLayers(PostEffectPhase::Scene, output, quad, sceneDepthOwner, surfaceFeatureMask,
                                     screenLayers);
    }
    if (!debugOutput) {
        // Scene-linear PMA (including additive RGB with zero coverage) enters once,
        // after metering/artistic Global Post and before sequence/action/bloom/output.
        if (preservedVfx && preservedVfx->GetResource()) {
            if (!quad.SetOutputFormat(output->GetFormat()))
                return nullptr;
            output->Rebind();
            quad.DrawBlended(preservedVfx->GetSrvHeap(), preservedVfx->GetSrvGpu(), BlendOption::PremultipliedAlpha, 0);
            output->EndCapture();
        }
        output = ApplySequenceEffects(*output, quad);
        // This is deliberately after temporal/global HDR processing and
        // after exposure measurement, but before bloom so the bright ring
        // and flash participate in the same bloom extraction as scene HDR.
        output = ApplyActionScreenImpulse(*output, quad);
        output = ApplyActionPost(*output, quad, surfaceFeatureMask, screenLayers);
    } else {
        auto& actionDebug = actionScreenImpulseProvider_.MutableDebugState();
        const uint64_t absoluteFrame = TIME::GetFrameContext().frameIndex;
        actionDebug.frameIndex = absoluteFrame;
        actionDebug.gfxFrameSlot = context_.frameIndex;
        actionDebug.requested = actionScreenImpulseProvider_.IsCurrent(absoluteFrame);
        actionDebug.bypassed = actionDebug.requested;
    }
    GFX::GPU_PROFILE::ScopedGpuTimer bloomTimer(context_.cmdList, GFX::GPU_PROFILE::Pass::PostBloom);
    bool bloomApplied = false;
    bool diffusionApplied = false;
    if (!debugOutput) {
        output = ApplyGlow(*output, quad, screenLayers, bloomApplied, diffusionApplied);
    }
    // Scene transitions operate in scene-linear HDR. The single LDR resolve below
    // remains the owner of exposure, tone curve, and display transfer.
    if (!debugOutput && transitionActive_ && transitionEffect_) {
        transitionParams_.resolutionX = static_cast<float>((std::max)(1, output->GetWidth()));
        transitionParams_.resolutionY = static_cast<float>((std::max)(1, output->GetHeight()));
        output = transitionChain_.Execute(*output, quad, transitionParams_);
    }
    if (dumpNextFrame_ || GFX::GetGfxDebugConfig().verbosePostLog) {
        const auto& quality = RENDER3D::GetRenderQualitySettings();
        HIKARI_LOG_INFO(std::string("[PostProcessing][HDR] global=") + std::to_string(activeGlobalLayers_.size()) +
                        " bloom=" + (bloomApplied ? "on" : "off") + " diffusion=" + (diffusionApplied ? "on" : "off") +
                        " temporal=" + (temporalBackend ? temporalBackend : "off") +
                        " sunGlare=" + (sunGlareDebugStats_.active ? "on" : "off") +
                        " fxaa=" + (RENDER3D::IsFxaaAntiAliasingMode(quality.antiAliasingMode) ? "on" : "off") +
                        " lighting=" + (lightingEnabled ? "on" : "off"));
    }
    return output;
}

RenderTarget2D* PostProcessingStage::ResolveDebugLdr(RenderTarget2D& source, DXGI_FORMAT outputFormat,
                                                     QuadDrawer& quad) {
    if (!EnsureLdrTarget(source.GetWidth(), source.GetHeight(), outputFormat)) {
        return nullptr;
    }

    ldrTarget_.BeginCapture(0.0f, 0.0f, 0.0f, 1.0f);
    const bool ready = quad.SetOutputFormat(ldrTarget_.GetFormat());
    if (ready) {
        quad.DrawFullscreen(source.GetSrvHeap(), source.GetSrvGpu());
    }
    ldrTarget_.EndCapture();
    return ready ? &ldrTarget_ : nullptr;
}

RenderTarget2D* PostProcessingStage::ResolveHdrPreview(RenderTarget2D& source, QuadDrawer& quad,
                                                       const RENDER3D::RenderTextureView* screenLayers) {
    commonParams_.resolutionX = static_cast<float>((std::max)(1, source.GetWidth()));
    commonParams_.resolutionY = static_cast<float>((std::max)(1, source.GetHeight()));
    RenderTarget2D* output = ApplySequenceEffects(source, quad);
    bool bloomApplied = false;
    bool diffusionApplied = false;
    return ApplyGlow(*output, quad, screenLayers, bloomApplied, diffusionApplied);
}

RenderTarget2D* PostProcessingStage::ResolveLdr(RenderTarget2D& source, DXGI_FORMAT outputFormat, QuadDrawer& quad,
                                                ID3D12Resource* sceneDepth, RenderTarget2D* lightTarget) {
    if (!EnsureLdrTarget(source.GetWidth(), source.GetHeight(), outputFormat))
        return nullptr;
    if (!EnsureToneMappingEffect())
        return nullptr;
    ldrTarget_.BeginCapture(0, 0, 0, 1);
    if (!quad.SetOutputFormat(ldrTarget_.GetFormat())) {
        ldrTarget_.EndCapture();
        return nullptr;
    }
    ID3D12Resource* gradingLut = colorGradingLut_.Prepare(context_, toneMappingSettings_.gamma);
    const ToneMappingInputs inputs(context_, quad, source, gradingLut, sceneDepth);
    if (!inputs) {
        quad.SetInputTexture(source.GetSrvHeap(), source.GetSrvGpu());
        if (gradingLut != nullptr) {
            ReportSkippedColorGrading();
        }
    }
    CommonParams parameters = commonParams_;
    float radialCurvature = 0.0f;
    float radialStrength = 0.0f;
    GetRadialScreenWarp(radialCurvature, radialStrength);
    WriteToneMappingParameters(parameters, toneMappingSettings_, RENDER3D::COLOR::ResidualExposure(exposureState_),
                               radialCurvature, radialStrength,
                               inputs && gradingLut ? RENDER3D::COLOR::kColorGradingLutSize : 0u);
    toneMappingEffect_->ApplyCommonParams(parameters);
    if (!toneMappingEffect_->BindAndDraw(quad)) {
        ldrTarget_.EndCapture();
        return nullptr;
    }
    if (lightTarget && lightTarget->GetResource()) {
        quad.DrawBlended(lightTarget->GetSrvHeap(), lightTarget->GetSrvGpu(), BlendOption::Multiply);
    }
    ldrTarget_.EndCapture();
    RenderTarget2D* output = &ldrTarget_;
    const auto& quality = RENDER3D::GetRenderQualitySettings();
    if (RENDER3D::IsFxaaAntiAliasingMode(quality.antiAliasingMode)) {
        RenderTarget2D* fxaa = ApplyFxaa(*output, quad);
        if (fxaa && fxaa->GetResource())
            output = fxaa;
    }
    // 表示の色の層は FXAA の後に通し、画素や網点の縁を均さない。HDR の層の一時目標はもう読まれないので共有する。
    output = ExecuteGlobalLayers(PostEffectPhase::Display, output, quad, displaySceneDepthOwner_,
                                 displaySurfaceFeatureMask_,
                                 displayScreenLayers_.IsSampleable() ? &displayScreenLayers_ : nullptr);
    displaySceneDepthOwner_ = nullptr;
    displaySurfaceFeatureMask_ = nullptr;
    displayStableSceneDepth_ = nullptr;
    displayScreenLayers_ = {};
    if (dumpNextFrame_ || GFX::GetGfxDebugConfig().verbosePostLog) {
        LogState(dumpNextFrame_ ? "Requested frame dump" : "Verbose post log");
        dumpNextFrame_ = false;
    }
    return output;
}

std::string PostProcessingStage::DumpState() const {
    std::ostringstream stream;
    stream << "[PostProcessingStage] global=" << activeGlobalLayers_.size() << " bloom=" << bloomSettings_.enabled
           << " bloomPasses=" << bloomDebugStats_.passCount << " sunGlare=" << sunGlareDebugStats_.active
           << " sunGlareRequested=" << sunGlareDebugStats_.requested
           << " actionScreenImpulse=" << actionScreenImpulseProvider_.GetDebugState().composited
           << " actionScreenImpulseRequested=" << actionScreenImpulseProvider_.GetDebugState().requested
           << " actionScreenImpulseSubmitFrame=" << actionScreenImpulseProvider_.GetDebugState().submitFrameIndex
           << " actionScreenImpulseGfxSlot=" << actionScreenImpulseProvider_.GetDebugState().gfxFrameSlot
           << " actionScreenImpulseMask=" << actionScreenImpulseProvider_.GetDebugState().maskApplied
           << " actionScreenImpulseMaskProvided=" << actionScreenImpulseProvider_.GetDebugState().maskProvided
           << " actionScreenImpulseMaskCompatible=" << actionScreenImpulseProvider_.GetDebugState().maskCompatible
           << " actionScreenImpulseFailed=" << actionScreenImpulseProvider_.GetDebugState().failed
           << " actionScreenImpulseBypassed=" << actionScreenImpulseProvider_.GetDebugState().bypassed
           << " toneCurve=" << static_cast<int>(toneMappingSettings_.curve)
           << " exposureMode=" << TEXT::EnumToName(RENDER3D::COLOR::kExposureModeNames, exposureState_.mode)
           << " exposure=" << exposureState_.exposure << " exposureTarget=" << exposureState_.targetExposure
           << " meteredLuminance=" << exposureState_.meteredLuminance
           << " meteringValid=" << exposureState_.meteringValid << " preExposure=" << exposureState_.preExposure
           << " transition=" << transitionActive_ << "\n  " << ldrTarget_.DumpState() << "\n  "
           << temporalOutput_.DumpState() << "\n  " << sunGlareTarget_.DumpState() << "\n  "
           << preTemporalChain_.DumpState() << "\n  " << globalChain_.DumpState() << "\n  "
           << bloomLevels_[0].DumpState() << "\n  " << transitionChain_.DumpState() << "\n  " << fxaaChain_.DumpState();
    return stream.str();
}

void PostProcessingStage::LogState(const char* reason) const {
    DEBUGLOG::PushRenderError(std::string("[PostProcessingStage][DUMP] reason=") + (reason ? reason : "") + "\n" +
                              DumpState());
}

} // namespace HIKARI::POST

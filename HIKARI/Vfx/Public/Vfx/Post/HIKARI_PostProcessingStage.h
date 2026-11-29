#pragma once
#include <span>
#include "Vfx/Post/HIKARI_ScreenEffectSample.h"

#include <cstdint>
#include <array>
#include <limits>
#include <string_view>
#include <memory>
#include <string>
#include <vector>

#include <DirectXMath.h>

#include "Gfx/HIKARI_GfxContext.h"
#include "RenderCore/Targets/HIKARI_RenderTarget2D.h"
#include "Render3D/Color/HIKARI_AutomaticExposure.h"
#include "Render3D/Color/HIKARI_ExposureState.h"
#include "Render3D/Lighting/HIKARI_SceneEnvironment.h"
#include "Core/Math/HIKARI_Math3D.h"
#include "Vfx/Transition/HIKARI_TransitionVisualState.h"
#include "Vfx/Post/HIKARI_ActionScreenImpulseProvider.h"
#include "Vfx/Post/HIKARI_ColorGradingLut.h"
#include "Vfx/Post/HIKARI_PostChain.h"
#include "Vfx/Post/HIKARI_PostCommon.h"
#include "Vfx/Post/HIKARI_PostProcessingTypes.h"
#include "Vfx/Post/HIKARI_PostTypes.h"
#include "Vfx/Transition/HIKARI_TransitionProfile.h"

namespace HIKARI {
class AssetRegistry;
} // namespace HIKARI
namespace HIKARI::POST {

class PostEffect;
class QuadDrawer;
class CombatScreenDistortionComposite;

class PostProcessingStage {
public:
    PostProcessingStage();
    ~PostProcessingStage();

    void UpdateContext(const GFX::Context& context);
    void Shutdown();
    void UpdateCommonParams(float deltaTime, int width, int height);
    // フレームの露出を一度だけ進める（P と P_prev が決まる）。HDR へ書く前に呼ぶ。illumination は場面を照らす光の量。
    // meterScene が false のフレームは主ビューの画面を測らない。
    void AdvanceExposure(float deltaTime, const RENDER3D::COLOR::ExposureIllumination& illumination, bool meterScene);
    void SetIntensity(float intensity);
    void SetSequenceEffects(std::span<const SEQUENCER::ScreenEffectSample> effects);
    void SetCombo(float combo);

    // 全体後処理の層を並びの順に重ねる。同じ効果の層は前のフレームの pass を引き継ぐ。
    bool SetGlobalEffects(std::span<const ResolvedPostLayer> layers, const AssetRegistry* registry = nullptr);
    bool RequiresSurfaceFeatureMask() const noexcept;
    // 時間方向に均した深度を読む層（深度を要り、解決の後の段に pass を持つ）があるか。
    bool RequiresStableSceneDepth() const noexcept;
    bool SubmitEffectParameter(std::string_view effectId, uint32_t index, uint32_t channelMask,
                               const DirectX::XMFLOAT4& value, int32_t priority, uint64_t sourceId);
    // 今効いている全体の層から引数を名前で探す。"chromaticPixels" のような引数の名前そのままか、"chroma.pixels" のように
    // 「効果か引数の名前の一部.引数の名前の一部」（大文字小文字を問わない）。
    bool FindParameterByKey(std::string_view key, std::string& outEffectId, uint32_t& outSlot,
                            uint32_t& outChannel) const;
    void ClearGlobalEffects();
    bool SetActionPostFrame(uint64_t worldId, uint64_t frameIndex, std::string_view effectId,
                            std::shared_ptr<const PostEffectDefinition> effect, const PostParameterBlock& values,
                            const AssetRegistry& registry);
    void ClearActionPostFrame(uint64_t worldId = 0u);
    void SetActionPostView(uint64_t worldId, bool primaryGameView) noexcept;
    bool RequiresActionSurfaceFeatureMask() const noexcept;
    void GetRadialScreenWarp(float& curvature, float& strength) const noexcept;
    void SetBloomSettings(const BloomSettings& settings);
    // 柔光（泛光と同じ場面色から作る、低い閾値で広い二つ目の泛光。項目は泛光と同じ）。主の視点の HDR 解決だけが描く。
    void SetDiffusionSettings(const BloomSettings& settings);
    void SetToneMappingSettings(const ToneMappingSettings& settings);
    void SetColorGrading(const ColorGradingSettings& settings, std::shared_ptr<const ASSETS::COLOR::ColorLutAsset> lut);
    ID3D12Resource* GetColorGradingLut() const noexcept { return colorGradingLut_.GetCurrent(); }
    void SetExposureSettings(const RENDER3D::COLOR::ExposureSettings& settings);
    void SetFxaaSettings(const FxaaSettings& settings);
    void SetSunGlareFrame(const SunGlareFrame& frame);
    void ClearSunGlareFrame();
    // Optional frame-local mask for weapon trails/impact accents.  The
    // composite copies this SRV into its own descriptor heap and never
    // retains the caller's resource beyond the current HDR resolve.
    using ActionScreenDistortionMask = ActionScreenImpulseProvider::Mask;
    void SetActionScreenDistortionMask(const ActionScreenDistortionMask& mask);
    // Frame-local scene-linear HDR accent emitted by the same weapon
    // path geometry as the distortion mask.
    using ActionScreenDistortionAccent = ActionScreenImpulseProvider::Mask;
    void SetActionScreenDistortionAccent(const ActionScreenDistortionAccent& accent);
    void SetTransitionState(const TransitionVisualState& state);
    void ClearTransitionState();

    const FxaaSettings& GetFxaaSettings() const;
    const BloomDebugStats& GetBloomDebugStats() const;
    const BloomDebugStats& GetDiffusionDebugStats() const { return diffusionDebugStats_; }
    const SunGlareDebugStats& GetSunGlareDebugStats() const;
    const ActionScreenImpulseProvider::DebugState& GetActionScreenImpulseDebugState() const;
    const RENDER3D::COLOR::ExposureFrameState& GetExposureState() const;
    // SetExposureSettings が最後に受けた露出補正（測光の状態 GetExposureState には、この補正が既に入っている）。
    float GetExposureCompensationEv() const noexcept { return exposureSettings_.compensationEv; }
    // 測光を持たない用途（ツールのプレビュー）が、描画に使ったビューの露出を渡す。
    void SetExposureFrame(const RENDER3D::COLOR::ExposureFrameState& state) noexcept { exposureState_ = state; }
    const RENDER3D::COLOR::AutomaticExposureDebugState& GetAutomaticExposureDebugState() const;
    void RequestFrameDump();

    RenderTarget2D* NormalizeTemporalOutput(RenderTarget2D& source, uint32_t width, uint32_t height, QuadDrawer& quad);
    // 現フレームの jitter と深度を保ったまま、DLSS/TAA の入力色に幾何の線を含める。
    RenderTarget2D* ResolvePreTemporal(RenderTarget2D& source, QuadDrawer& quad, RenderTarget2D& sceneDepthOwner,
                                       const RENDER3D::RenderTextureView* surfaceFeatureMask = nullptr,
                                       MATH::Vec2 rasterJitterPixels = {},
                                       const RENDER3D::RenderTextureView* screenLayers = nullptr);
    // stableSceneDepth は時間方向に均した出力の解像度の深度（R32_FLOAT）。あれば深度を読む全体の層はこちらを読む。
    // screenLayers は着色の類の屏幕深度层（この視点が本帧に書いたもの。泛光の screenLayerScale が層 0 の画素の泛光を減らし、
    // inputs に ScreenLayers を宣言した全体の層が t3 で読む）。
    RenderTarget2D* ResolveHdr(RenderTarget2D& source, QuadDrawer& quad, bool debugOutput, const char* temporalBackend,
                               bool lightingEnabled, RenderTarget2D* sceneDepthOwner,
                               const RENDER3D::RenderTextureView* surfaceFeatureMask = nullptr,
                               RenderTarget2D* preservedVfx = nullptr, ID3D12Resource* stableSceneDepth = nullptr,
                               const RENDER3D::RenderTextureView* screenLayers = nullptr);
    // ツールプレビュー用の HDR 解決：この段に渡された演出の画面効果（SetSequenceEffects）を掛け、柔光と bloom を合成する。
    // 本編と同じ pass を同じ順序で使い、ゲーム状態に紐づく後処理（画面衝撃・自動露出計測・サングレア・遷移・全体後処理の層）
    // は引き込まない。同じ入力なら同じ結果になる。戻り値は結果の入った目標（source か、この段の一時目標）。
    // screenLayers はその視点の屏幕深度层（泛光の screenLayerScale が使う。無い視点は nullptr）。
    RenderTarget2D* ResolveHdrPreview(RenderTarget2D& source, QuadDrawer& quad,
                                      const RENDER3D::RenderTextureView* screenLayers = nullptr);
    RenderTarget2D* ResolveDebugLdr(RenderTarget2D& source, DXGI_FORMAT outputFormat, QuadDrawer& quad);
    RenderTarget2D* ResolveLdr(RenderTarget2D& source, DXGI_FORMAT outputFormat, QuadDrawer& quad,
                               ID3D12Resource* sceneDepth, RenderTarget2D* lightTarget);

    std::string DumpState() const;

private:
    struct ActiveGlobalLayer {
        std::string effectId;
        std::shared_ptr<const PostEffectDefinition> effect;
        std::vector<std::unique_ptr<PostEffect>> passes;
        PostParameterBlock values{};
    };
    // phase の層を並びの順に通す。特性マスクや深度を要る層は、それが無いフレームには飛ばす。屏幕深度层を要る層は
    // 層が無いビュー（工具の預覧、主でない視点）でも通し、着色器は 0（面が無い）を読む。
    RenderTarget2D* ExecuteGlobalLayers(PostEffectPhase phase, RenderTarget2D* output, QuadDrawer& quad,
                                        RenderTarget2D* sceneDepthOwner,
                                        const RENDER3D::RenderTextureView* surfaceFeatureMask,
                                        const RENDER3D::RenderTextureView* screenLayers);
    // 層のパラメーターに、このフレームの SDK の一時上書き（同じ効果の層すべて）を重ねる。
    CommonParams ResolveGlobalFrameParams(const ActiveGlobalLayer& layer) const noexcept;
    bool IsActionPostCurrent() const noexcept;
    RenderTarget2D* ApplyActionPost(RenderTarget2D& source, QuadDrawer& quad,
                                    const RENDER3D::RenderTextureView* surfaceFeatureMask,
                                    const RENDER3D::RenderTextureView* screenLayers);
    struct EffectChannelOverride {
        float value = 0.f;
        int32_t priority = 0;
        uint64_t sourceId = 0u;
    };
    std::array<std::array<EffectChannelOverride, 4>, kPostParameterSlotCount> effectOverrides_{};
    uint64_t effectOverrideFrame_ = (std::numeric_limits<uint64_t>::max)();
    std::string effectOverrideId_;
    bool EnsureToneMappingEffect();
    bool EnsureFxaaEffect();
    // 縮小・拡大の効果は泛光と柔光で別（PostEffect の draw ごとの定数は一帧に効果ごと 32 回まで）。
    struct BloomPassEffects {
        std::unique_ptr<PostEffect> downsample{};
        std::unique_ptr<PostEffect> upsample{};
        // 描けなかった時の警告に出す名前。
        const char* label = "bloom";
    };
    bool EnsureBloomEffects(uint32_t levelCount, BloomPassEffects& effects);
    bool EnsureSunGlareEffect();
    bool EnsureActionScreenImpulseEffect();
    bool EnsureSunGlareTarget(int width, int height);
    bool EnsureLdrTarget(int width, int height, DXGI_FORMAT format);
    bool EnsureTemporalOutput(int width, int height, DXGI_FORMAT format);
    bool ApplySunGlare(RenderTarget2D& source, RenderTarget2D& sceneDepthOwner, QuadDrawer& quad);
    RenderTarget2D* ApplyActionScreenImpulse(RenderTarget2D& source, QuadDrawer& quad);
    // settings の泛光の金字塔を作って一番上の段を返す（段の目標は泛光と柔光で共用：返した段を使い終えてから次を呼ぶ）。
    RenderTarget2D* ApplyBloom(RenderTarget2D& source, QuadDrawer& quad, const BloomSettings& settings,
                               BloomDebugStats& stats, BloomPassEffects& effects,
                               const RENDER3D::RenderTextureView* screenLayers = nullptr);
    BloomSettings SanitizeBloomSettings(const BloomSettings& settings) const;
    // 柔光と泛光を scene から作って合成し、結果の目標を返す（柔光を合成したら diffusionComposite_、無ければ scene に
    // 泛光を加算）。主の視点の HDR 解決とツールの預覧が同じ手順を使う。screenLayers はその視点の層（無ければ nullptr）。
    RenderTarget2D* ApplyGlow(RenderTarget2D& scene, QuadDrawer& quad, const RENDER3D::RenderTextureView* screenLayers,
                              bool& bloomApplied, bool& diffusionApplied);
    // 柔光を場面色へ合成した色を diffusionComposite_ に書いて返す（場面色は読むだけ）。失敗したら nullptr。
    RenderTarget2D* CompositeDiffusion(RenderTarget2D& scene, RenderTarget2D& diffusion, QuadDrawer& quad,
                                       float readabilityCurvature);
    RenderTarget2D* ApplyFxaa(RenderTarget2D& source, QuadDrawer& quad);
    void LogState(const char* reason) const;

    GFX::Context context_{};
    PostChain actionPostChain_{};
    std::vector<std::unique_ptr<PostEffect>> actionPostPasses_{};
    std::shared_ptr<const PostEffectDefinition> actionPostEffect_{};
    std::string actionPostEffectId_;
    PostParameterBlock actionPostValues_{};
    const AssetRegistry* actionPostRegistry_ = nullptr;
    uint64_t actionPostRegistryId_ = 0u;
    uint64_t actionPostRegistryRevision_ = 0u;
    uint64_t actionPostWorld_ = 0u;
    uint64_t actionPostViewWorld_ = 0u;
    uint64_t actionPostFrame_ = (std::numeric_limits<uint64_t>::max)();
    uint64_t actionPostDeviceGeneration_ = 0u;
    // 解決前と解決後は大きさが違う。別々に保持し、毎フレームの目標の作り直しを防ぐ。
    PostChain preTemporalChain_{};
    PostChain globalChain_{};
    // Bloom のピラミッドの各段（縮小した結果を段ごとに持つ）。
    std::array<PostChain, 6> bloomLevels_{};
    RenderTarget2D* ApplySequenceEffects(RenderTarget2D& source, QuadDrawer& quad);
    PostChain sequenceChain_{};
    std::unique_ptr<PostEffect> sequenceEffect_{};
    std::vector<SEQUENCER::ScreenEffectSample> sequenceEffects_;
    uint64_t sequenceEffectsFrame_ = 0;
    PostChain transitionChain_{};
    PostChain fxaaChain_{};
    PostChain actionScreenImpulseChain_{};
    RenderTarget2D ldrTarget_{};
    RenderTarget2D temporalOutput_{};
    RenderTarget2D sunGlareTarget_{};
    CommonParams commonParams_{};
    float elapsedTime_ = 0.0f;

    std::vector<ActiveGlobalLayer> activeGlobalLayers_{};
    // Display の層が読む、このフレームの HDR 解決で渡された深度と特性マスク。ResolveLdr が使って消す。
    RenderTarget2D* displaySceneDepthOwner_ = nullptr;
    // 同じく、時間方向に均した深度（無ければ displaySceneDepthOwner_ の深度を読む）。
    ID3D12Resource* displayStableSceneDepth_ = nullptr;
    const RENDER3D::RenderTextureView* displaySurfaceFeatureMask_ = nullptr;
    // 同じく屏幕深度层（呼び出し側の一時の view なので写しを持つ。読めない時は既定値のまま）。
    RENDER3D::RenderTextureView displayScreenLayers_{};
    uint64_t activeGlobalRegistryId_ = 0u;
    uint64_t activeGlobalRegistryRevision_ = 0u;
    BloomPassEffects bloomEffects_{};
    BloomPassEffects diffusionEffects_{{}, {}, "diffusion"};
    // いま段の鎖に載っている縮小の効果（泛光と柔光で入れ替える）。
    PostEffect* activeBloomDownsample_ = nullptr;
    std::unique_ptr<PostEffect> diffusionCompositeEffect_{};
    RenderTarget2D diffusionComposite_{};
    BloomSettings bloomSettings_{};
    BloomSettings diffusionSettings_{false, 0.45f, 0.48f, 1.0f, 6u, 0.25f, true};
    ToneMappingSettings toneMappingSettings_{};
    RENDER3D::COLOR::ExposureSettings exposureSettings_{};
    RENDER3D::COLOR::AutomaticExposureMeter automaticExposureMeter_{};
    RENDER3D::COLOR::ExposureFrameState exposureState_{};
    bool meterScene_ = true;
    FxaaSettings fxaaSettings_{};
    BloomDebugStats bloomDebugStats_{};
    BloomDebugStats diffusionDebugStats_{};
    SunGlareFrame sunGlareFrame_{};
    SunGlareDebugStats sunGlareDebugStats_{};
    uint32_t activeBloomLevelCount_ = 0;
    std::unique_ptr<PostEffect> sunGlareEffect_{};
    std::unique_ptr<PostEffect> toneMappingEffect_{};
    ColorGradingLut colorGradingLut_{};
    std::unique_ptr<PostEffect> fxaaEffect_{};
    std::unique_ptr<PostEffect> actionScreenImpulseEffect_{};
    ActionScreenImpulseProvider actionScreenImpulseProvider_{};
    std::unique_ptr<CombatScreenDistortionComposite> actionScreenDistortionComposite_{};
    bool actionCompositeFailureLogged_ = false;
    bool actionScreenRequestWasActive_ = false;
    bool dumpNextFrame_ = false;
    bool transitionActive_ = false;
    std::string activeTransitionProfileId_{};
    TransitionProfile activeTransitionProfile_{};
    std::unique_ptr<PostEffect> transitionEffect_{};
    CommonParams transitionParams_{};
};

} // namespace HIKARI::POST

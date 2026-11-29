#include "Runtime/SceneSession/HIKARI_BuiltInRuntimeFeatures.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "HIKARI/Project/ActionViews.h"
#include "HIKARI/Project/FrameContext.h"
#include "HIKARI/Project/GameFlowViews.h"
#include "HIKARI/Project/PropertyFields.h"
#include "HIKARI/Project/RuntimeFeature.h"
#include "Runtime/Project/HIKARI_GameProjectBridgeAccess.h"
#include "Scene/Components/HIKARI_IComponent.h"
#include "Scene/Features/HIKARI_RuntimeFeatureContextAccess.h"
#include "Scene/HIKARI_ComponentRegistry.h"
#include "Scene/HIKARI_ComponentSystemPolicy.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_ISystem.h"
#include "Scene/HIKARI_SystemTypeRegistry.h"
#include "Scene/HIKARI_World.h"

// UI ボタン・入力アクション・画面領域から Scene Flow の切替要求を出す組み込み Feature。
// 切り替えの要求は場面の切り替えの窓口（SceneFlowView。Runtime の SceneTransitionBus）を通すので Runtime に置く。
// 保存の形・検査器は PropertyFields の宣言一つ（DescribeTriggerFields）で決める。
namespace HIKARI {
namespace {

constexpr std::string_view kFeatureId = "HIKARI.SceneFlow";
constexpr std::string_view kComponentType = "HIKARI.SceneFlow.Trigger";
constexpr std::string_view kSystemId = "HIKARI.SceneFlow.TriggerSystem";
constexpr int kSystemExecutionOrder = 80;

bool IsCanonicalAssetGuid(std::string_view value) noexcept {
    return value.size() == 32u && std::ranges::all_of(value, [](char character) {
               return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f') ||
                      (character >= 'A' && character <= 'F');
           });
}

// 場面に保存する作者値。
struct SceneSwitchTriggerSettings {
    std::string targetSceneGuid{};
    std::string targetSpawnPointId{};
    std::string actionId{"Gameplay.Interact"};
    std::string transitionProfileId{"noise_wipe"};
    float pointerMinimumX = 0.0f;
    float pointerMinimumY = 0.0f;
    float pointerMaximumX = 1.0f;
    float pointerMaximumY = 1.0f;
    float cooldownSeconds = 0.5f;
    bool enabled = true;
    bool actionEnabled = true;
    bool pointerRegionEnabled = false;
    bool useTransition = true;
    bool oneShotPerWorld = true;
};

void NormalizePointerRegion(SceneSwitchTriggerSettings& settings) noexcept {
    if (settings.pointerMinimumX > settings.pointerMaximumX) {
        std::swap(settings.pointerMinimumX, settings.pointerMaximumX);
    }
    if (settings.pointerMinimumY > settings.pointerMaximumY) {
        std::swap(settings.pointerMinimumY, settings.pointerMaximumY);
    }
}

// 読込・保存・検査器が同じ宣言を通る。
void DescribeTriggerFields(PropertyFields& fields, SceneSwitchTriggerSettings& settings) {
    if (!fields.Section("Scene Switch Trigger", true)) {
        return;
    }
    fields.Bool("enabled", "Enabled", settings.enabled);
    fields.Asset("targetSceneGuid", "Target Scene", GameProjectAssetKind::Scene, settings.targetSceneGuid);
    fields.Text("targetSpawnPointId", "Target Spawn Point", settings.targetSpawnPointId);
    fields.Bool("actionEnabled", "Input Action Trigger", settings.actionEnabled);
    if (settings.actionEnabled || !fields.IsInspecting()) {
        fields.InputAction("actionId", "Input Action", GameProjectInputValueType::Button, settings.actionId);
    }
    fields.Bool("pointerRegionEnabled", "Pointer Region Trigger", settings.pointerRegionEnabled);
    if (settings.pointerRegionEnabled || !fields.IsInspecting()) {
        fields.Float("pointerMinimumX", "Pointer Region Min X", settings.pointerMinimumX, 0.0f, 1.0f, 0.01f);
        fields.Float("pointerMinimumY", "Pointer Region Min Y", settings.pointerMinimumY, 0.0f, 1.0f, 0.01f);
        fields.Float("pointerMaximumX", "Pointer Region Max X", settings.pointerMaximumX, 0.0f, 1.0f, 0.01f);
        fields.Float("pointerMaximumY", "Pointer Region Max Y", settings.pointerMaximumY, 0.0f, 1.0f, 0.01f);
        fields.Note("Pointer regions use normalized top-left coordinates and require UI/Free cursor mode. "
                    "The owning UI should call InputView::SetUiInteractionActive(1).");
    }
    fields.Bool("useTransition", "Use Transition", settings.useTransition);
    if (settings.useTransition || !fields.IsInspecting()) {
        fields.Text("transitionProfileId", "Transition Profile", settings.transitionProfileId);
    }
    fields.Bool("oneShotPerWorld", "One Accepted Request Per World", settings.oneShotPerWorld);
    fields.Float("cooldownSeconds", "Cooldown Seconds", settings.cooldownSeconds, 0.0f, 30.0f, 0.05f);
    NormalizePointerRegion(settings);
    if (!IsCanonicalAssetGuid(settings.targetSceneGuid)) {
        fields.Note("Assign a valid Scene asset before Play.");
    }
    if (!settings.actionEnabled && !settings.pointerRegionEnabled) {
        fields.Note("Enable at least one trigger source.");
    }
    fields.Note("One-shot and cooldown begin when the transition request is accepted; they do not imply that "
                "loading later succeeded.");
}

class SceneSwitchTriggerComponent final : public IComponent {
public:
    std::string_view GetTypeName() const override { return kComponentType; }

    void Serialize(nlohmann::json& out) const override {
        out = nlohmann::json::object();
        SceneSwitchTriggerSettings saved = settings_;
        PropertyFields fields = PROJECT::MakeGamePropertyFields(PropertyFieldsMode::Save, nullptr, &out, nullptr, false);
        DescribeTriggerFields(fields, saved);
    }

    // 保存値に無い項目は今の値のまま。読み直すと動いている間の状態（受付待ち・使用済み・待ち時間）は戻る。
    void Deserialize(const nlohmann::json& in) override {
        PropertyFields fields = PROJECT::MakeGamePropertyFields(PropertyFieldsMode::Load, &in, nullptr, nullptr, false);
        DescribeTriggerFields(fields, settings_);
        pending_ = false;
        consumed_ = false;
        cooldownRemaining_ = 0.0f;
    }

    void BuildInspector(IInspectorBuilder& builder) override {
        PropertyFields fields =
            PROJECT::MakeGamePropertyFields(PropertyFieldsMode::Inspect, nullptr, nullptr, &builder, false);
        DescribeTriggerFields(fields, settings_);
    }

    const SceneSwitchTriggerSettings& Settings() const noexcept { return settings_; }
    bool CanRequest() const noexcept { return settings_.enabled && !consumed_ && cooldownRemaining_ <= 0.0f; }
    bool HasPendingRequest() const noexcept { return pending_; }
    void SetPendingRequest() noexcept { pending_ = true; }
    void ClearPendingRequest() noexcept { pending_ = false; }
    void MarkRequestAccepted() noexcept {
        pending_ = false;
        cooldownRemaining_ = settings_.cooldownSeconds;
        consumed_ = settings_.oneShotPerWorld;
    }
    void AdvanceCooldown(float unscaledDeltaSeconds) noexcept {
        if (std::isfinite(unscaledDeltaSeconds) && unscaledDeltaSeconds > 0.0f && cooldownRemaining_ > 0.0f) {
            cooldownRemaining_ = std::max(0.0f, cooldownRemaining_ - unscaledDeltaSeconds);
        }
    }
    bool ContainsPointer(float x, float y) const noexcept {
        return std::isfinite(x) && std::isfinite(y) && x >= settings_.pointerMinimumX &&
               x <= settings_.pointerMaximumX && y >= settings_.pointerMinimumY && y <= settings_.pointerMaximumY;
    }

private:
    SceneSwitchTriggerSettings settings_{};
    float cooldownRemaining_ = 0.0f;
    bool pending_ = false;
    bool consumed_ = false;
};

// 場面にこの部品があれば予定表に入る（部品→系统の規則、実行順 80）。
class SceneSwitchTriggerSystem final : public ISystem {
public:
    std::string_view GetName() const override { return kSystemId; }

    void OnWorldDetached(World&) override {
        pointerInitialized_ = false;
        previousPrimaryDown_ = false;
    }

    void Update(World& world, const FrameContext& frame) override {
        const WorldView view = PROJECT::MakeGameWorldView(world);
        if (!view.GetRuntimeSession().IsPlayActive()) {
            pointerInitialized_ = false;
            previousPrimaryDown_ = false;
            return;
        }
        const InputView input = view.GetInput();
        const SceneFlowView sceneFlow = view.GetSceneFlow();
        if (!sceneFlow.IsValid()) {
            return;
        }

        GameProjectPointerState pointer{};
        const bool pointerValid = input.IsValid() && input.GetPointerState(pointer) && pointer.valid != 0u;
        bool primaryPressed = false;
        if (pointerValid) {
            primaryPressed = pointerInitialized_ && pointer.primaryDown != 0u && !previousPrimaryDown_;
            previousPrimaryDown_ = pointer.primaryDown != 0u;
            pointerInitialized_ = true;
        } else {
            pointerInitialized_ = false;
            previousPrimaryDown_ = false;
        }

        const float unscaledDeltaSeconds =
            std::isfinite(frame.unscaledDt) ? std::clamp(frame.unscaledDt, 0.0f, 1.0f) : 0.0f;
        (void)world.ForEachObjectWith<SceneSwitchTriggerComponent>(
            [&](GameObject&, SceneSwitchTriggerComponent& trigger) {
                trigger.AdvanceCooldown(unscaledDeltaSeconds);
                if (!trigger.CanRequest()) {
                    return;
                }
                const SceneSwitchTriggerSettings& settings = trigger.Settings();
                GameProjectInputActionState action{};
                const bool actionPressed = settings.actionEnabled && input.IsValid() && !settings.actionId.empty() &&
                                           input.GetAction(settings.actionId, action) &&
                                           action.valueType == GameProjectInputValueType::Button &&
                                           action.pressed != 0u;
                const bool pointerPressed = settings.pointerRegionEnabled && pointerValid && primaryPressed &&
                                            trigger.ContainsPointer(pointer.normalizedX, pointer.normalizedY);
                if (actionPressed || pointerPressed) {
                    trigger.SetPendingRequest();
                }
                if (!trigger.HasPendingRequest() || sceneFlow.IsTransitioning()) {
                    return;
                }
                if (!IsCanonicalAssetGuid(settings.targetSceneGuid)) {
                    trigger.ClearPendingRequest();
                    return;
                }
                if (sceneFlow.RequestScene(settings.targetSceneGuid, settings.targetSpawnPointId,
                                           settings.transitionProfileId, 0u, settings.useTransition ? 1u : 0u)) {
                    trigger.MarkRequestAccepted();
                } else {
                    // Busy was checked above. A remaining rejection is a
                    // permanent request/configuration error for this edge.
                    trigger.ClearPendingRequest();
                }
            });
    }

private:
    bool pointerInitialized_ = false;
    bool previousPrimaryDown_ = false;
};

class SceneFlowRuntimeFeature final : public IRuntimeFeature {
public:
    std::string_view GetFeatureId() const noexcept override { return kFeatureId; }
    std::string_view GetDisplayName() const noexcept override { return "Scene Flow"; }
    std::string_view GetDescription() const noexcept override {
        return "UI button, input and pointer triggers over the engine Scene Flow request gate.";
    }
    bool Register(RuntimeFeatureContext& context) override {
        ComponentTypeInfo trigger{};
        trigger.typeName = std::string(kComponentType);
        trigger.factory = []() -> std::unique_ptr<IComponent> {
            return IComponent::Create<SceneSwitchTriggerComponent>();
        };
        trigger.allowMultiple = true;
        trigger.initializeDefaults = [](const SceneObjectData&, nlohmann::json& properties) {
            const SceneSwitchTriggerComponent defaults{};
            defaults.Serialize(properties);
        };
        trigger.presentation = ComponentTypePresentation{
            "Scene Switch Trigger", "Scene Flow", "Requests a Scene by UI button, action or normalized pointer region.",
            std::string(kFeatureId)};

        bool success = RuntimeFeatureContextAccess::Components(context).Register(std::move(trigger));
        success = RuntimeFeatureContextAccess::Systems(context).Register(
                      SystemTypeInfo{std::string(kSystemId),
                                     [](const nlohmann::json&) -> std::unique_ptr<ISystem> {
                                         return std::make_unique<SceneSwitchTriggerSystem>();
                                     },
                                     "Scene Switch Trigger", std::string(kFeatureId)}) &&
                  success;
        success = RuntimeFeatureContextAccess::Policy(context).Register(ComponentSystemRule{
                      std::string(kComponentType), std::string(kSystemId), kSystemExecutionOrder}) &&
                  success;
        return success;
    }
};

} // namespace

std::unique_ptr<IRuntimeFeature> CreateSceneFlowRuntimeFeature() { return std::make_unique<SceneFlowRuntimeFeature>(); }

} // namespace HIKARI

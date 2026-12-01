#include "HIKARI/Project/ComponentViews.h"
#include "Core/Numeric/HIKARI_NonZero.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

#include "HIKARI/Project/WorldView.h"
#include "Assets/Models/HIKARI_ModelManager.h"
#include "Render3D/Core/HIKARI_Material.h"
#include "Render3D/Material/HIKARI_MaterialRuntimeBuilder.h"
#include "Render3D/Material/Program/HIKARI_MaterialParameterProjection.h"
#include "RenderContracts/Asset/HIKARI_AssetRegistry.h"
#include "RenderContracts/Asset/HIKARI_AssetTypes.h"
#include "RenderContracts/Model/HIKARI_ModelAsset.h"
#include "RenderContracts/Model/Policies/HIKARI_ModelMaterialPolicy.h"
#include "Runtime/Project/Internal/HIKARI_GameProjectActionValidation.h"
#include "Runtime/Project/Internal/HIKARI_GameProjectComponentAccess.h"
#include "Runtime/Project/Internal/HIKARI_GameProjectFixedText.h"
#include "Scene/Animation/HIKARI_AnimationPoseService.h"
#include "Scene/Components/HIKARI_ProceduralMeshComponent.h"
#include "Scene/Components/Lighting/HIKARI_LightComponent.h"
#include "Scene/Components/Rendering/Decal/HIKARI_DecalComponent.h"
#include "Scene/Components/Rendering/Model/HIKARI_ModelComponent.h"
#include "Scene/Components/Rendering/WorldSprite/HIKARI_WorldSpriteComponent.h"
#include "Scene/Components/Rendering/WorldText/HIKARI_WorldTextComponent.h"
#include "Scene/HIKARI_RuntimeWorldServices.h"
#include "Scene/HIKARI_SceneRuntimeBuilder.h"

namespace HIKARI {

using Code = GameProjectWorldResultCode;
using PROJECT::INTERNAL::IsFinite;
using PROJECT::INTERNAL::MutateComponent;
using PROJECT::INTERNAL::ReadComponent;

namespace {

GameProjectLightType ToProjectLightType(RENDER3D::LIGHTING::SceneLightType type) noexcept {
    switch (type) {
    case RENDER3D::LIGHTING::SceneLightType::Spot: return GameProjectLightType::Spot;
    case RENDER3D::LIGHTING::SceneLightType::Tube: return GameProjectLightType::Tube;
    case RENDER3D::LIGHTING::SceneLightType::Rect: return GameProjectLightType::Rect;
    case RENDER3D::LIGHTING::SceneLightType::Point: break;
    }
    return GameProjectLightType::Point;
}

// 制作時の上書きが無い槽に、取り込んだ材質の写しを作る（写さない時の描画と同じ見た目。貼り図はモデルから継承）。
std::unique_ptr<Material> BuildImportedMaterialCopy(const ModelAsset& asset, uint32_t materialIndex) {
    auto copy = std::make_unique<Material>();
    if (!MaterialRuntimeBuilder{}.BuildModelMaterialCopy(
            asset, materialIndex, RENDER3D::MATERIAL::GetRuntimeMaterialProgramRegistry(), *copy)) {
        return nullptr;
    }
    return copy;
}

bool IsValidNodeName(std::string_view nodeName) noexcept {
    return !nodeName.empty() && nodeName.size() <= kGameProjectModelNodeNameMaximumBytes;
}

} // namespace

static_assert(static_cast<uint32_t>(GameProjectWorldSpriteFacingMode::FixedYAxis) ==
              static_cast<uint8_t>(WorldSpriteComponent::FacingMode::FixedYAxis));
static_assert(static_cast<uint32_t>(GameProjectWorldSpriteAlphaMode::Blend) ==
              static_cast<uint8_t>(WorldSpriteComponent::AlphaMode::Blend));

LightView ObjectView::GetLight() const noexcept { return LightView(handle_); }
DecalView ObjectView::GetDecal() const noexcept { return DecalView(handle_); }
ModelView ObjectView::GetModel() const noexcept { return ModelView(handle_); }
WorldSpriteView ObjectView::GetWorldSprite() const noexcept { return WorldSpriteView(handle_); }
WorldTextView ObjectView::GetWorldText() const noexcept { return WorldTextView(handle_); }

// ---- Light ----

bool LightView::TryGetState(GameProjectLightState& outState) const noexcept {
    const uint32_t bytes = outState.structSize;
    const uint32_t version = outState.version;
    if (version != kGameProjectLightStateVersion || bytes != kGameProjectLightStateV4Size) {
        return false;
    }
    GameProjectLightState snapshot{};
    snapshot.structSize = bytes;
    snapshot.version = version;
    // 失敗時も一貫した空の値を返す。
    std::memcpy(&outState, &snapshot, bytes);
    return ReadComponent<LightComponent>(object_, [&](const LightComponent& light) {
        const MATH::Vec3& color = light.GetColor();
        snapshot.type = ToProjectLightType(light.GetLightType());
        snapshot.enabled = light.IsEnabled() ? 1u : 0u;
        snapshot.color = {color.x, color.y, color.z};
        snapshot.intensity = light.GetIntensity();
        snapshot.range = light.GetRange();
        snapshot.innerConeAngleDegrees = light.GetInnerConeAngleDegrees();
        snapshot.outerConeAngleDegrees = light.GetOuterConeAngleDegrees();
        snapshot.angularFalloff = light.GetAngularFalloff();
        snapshot.priority = light.GetPriority();
        snapshot.stateRevision = light.GetStateRevision();
        snapshot.sourceRadius = light.GetSourceRadius();
        snapshot.castsShadows = light.CastsShadows() ? 1u : 0u;
        const LightSettings& settings = light.GetSettings();
        snapshot.length = settings.length;
        snapshot.height = settings.height;
        PROJECT::DETAIL::WriteAssetGuidText(settings.iesProfile, snapshot.iesProfileAssetGuid);
        PROJECT::DETAIL::WriteAssetGuidText(settings.cookie, snapshot.cookieAssetGuid);
        std::memcpy(&outState, &snapshot, bytes);
        return true;
    });
}

GameProjectWorldResult LightView::ApplyPatch(const GameProjectLightPatch& patch) const noexcept {
    return MutateComponent<LightComponent>(object_, [&](LightComponent& light) {
        using Field = GameProjectLightPatchField;
        using RENDER3D::LIGHTING::SceneLightType;
        const uint32_t mask = patch.fieldMask;
        const auto Selected = [mask](Field field) { return (mask & GameProjectLightPatchFields(field)) != 0u; };
        std::string iesProfile;
        std::string cookie;
        if (patch.structSize != kGameProjectLightPatchV3Size || patch.version != kGameProjectLightPatchVersion ||
            mask == 0u || (mask & ~kGameProjectLightPatchKnownFields) != 0u || NUMERIC::AnyNonZero(patch.reserved0) ||
            patch.reserved1 != 0u || patch.reserved2 != 0u || NUMERIC::AnyNonZero(patch.reserved3) ||
            (Selected(Field::Enabled) && patch.enabled > 1u) || (Selected(Field::Color) && !IsFinite(patch.color)) ||
            (Selected(Field::Intensity) && !std::isfinite(patch.intensity)) ||
            (Selected(Field::Range) && !std::isfinite(patch.range)) ||
            (Selected(Field::SpotCone) &&
             (!std::isfinite(patch.innerConeAngleDegrees) || !std::isfinite(patch.outerConeAngleDegrees))) ||
            (Selected(Field::AngularFalloff) && !std::isfinite(patch.angularFalloff)) ||
            (Selected(Field::CastShadows) && patch.castsShadows > 1u) ||
            (Selected(Field::SourceRadius) && !std::isfinite(patch.sourceRadius)) ||
            (Selected(Field::AreaExtent) && (!std::isfinite(patch.length) || !std::isfinite(patch.height))) ||
            (Selected(Field::IesProfile) &&
             !PROJECT::DETAIL::ReadAssetGuidText(patch.iesProfileAssetGuid, iesProfile)) ||
            (Selected(Field::Cookie) && !PROJECT::DETAIL::ReadAssetGuidText(patch.cookieAssetGuid, cookie))) {
            return Code::InvalidRequest;
        }
        const SceneLightType type = light.GetLightType();
        const bool spot = type == SceneLightType::Spot;
        const bool area = type == SceneLightType::Tube || type == SceneLightType::Rect;
        if (((Selected(Field::SpotCone) || Selected(Field::AngularFalloff) || Selected(Field::Cookie)) && !spot) ||
            (Selected(Field::AreaExtent) && !area) || (Selected(Field::IesProfile) && area)) {
            return Code::Unsupported;
        }
        // 範囲への丸めと円錐角の順序は作者値と同じ NormalizeLightSettings が行う。
        LightSettings next = light.GetSettings();
        if (Selected(Field::Enabled)) {
            next.enabled = patch.enabled != 0u;
        }
        if (Selected(Field::Color)) {
            next.color = {patch.color.x, patch.color.y, patch.color.z};
        }
        if (Selected(Field::Intensity)) {
            SetLightBrightness(next, patch.intensity);
        }
        if (Selected(Field::Range)) {
            next.range = patch.range;
        }
        if (Selected(Field::SpotCone)) {
            next.innerConeAngleDegrees = patch.innerConeAngleDegrees;
            next.outerConeAngleDegrees = patch.outerConeAngleDegrees;
        }
        if (Selected(Field::AngularFalloff)) {
            next.angularFalloff = patch.angularFalloff;
        }
        if (Selected(Field::CastShadows)) {
            next.castsShadows = patch.castsShadows != 0u;
        }
        if (Selected(Field::SourceRadius)) {
            next.sourceRadius = patch.sourceRadius;
        }
        if (Selected(Field::AreaExtent)) {
            next.length = patch.length;
            next.height = patch.height;
        }
        if (Selected(Field::IesProfile)) {
            next.iesProfile = std::move(iesProfile);
        }
        if (Selected(Field::Cookie)) {
            next.cookie = std::move(cookie);
        }
        light.SetSettings(std::move(next));
        return Code::Success;
    });
}

// ---- Decal ----

bool DecalView::TryGetState(GameProjectDecalState& outState) const noexcept {
    if (outState.version != kGameProjectDecalStateVersion || outState.structSize != kGameProjectDecalStateV1Size) {
        return false;
    }
    outState = GameProjectDecalState{};
    return ReadComponent<DecalComponent>(object_, [&](const DecalComponent& decal) {
        const RENDER3D::DECAL::DecalSettings& settings = decal.GetSettings();
        GameProjectDecalState state{};
        state.enabled = settings.enabled ? 1u : 0u;
        state.size = {settings.size.x, settings.size.y, settings.size.z};
        state.color = {settings.color.x, settings.color.y, settings.color.z};
        state.opacity = settings.opacity;
        state.colorWeight = settings.colorWeight;
        state.normalWeight = settings.normalWeight;
        state.materialWeight = settings.materialWeight;
        state.roughness = settings.roughness;
        state.metallic = settings.metallic;
        state.angleFadeDegrees = settings.angleFadeDegrees;
        state.sortOrder = settings.sortOrder;
        PROJECT::DETAIL::WriteAssetGuidText(settings.baseColorTexture, state.baseColorTextureAssetGuid);
        PROJECT::DETAIL::WriteAssetGuidText(settings.normalTexture, state.normalTextureAssetGuid);
        outState = state;
        return true;
    });
}

GameProjectWorldResult DecalView::ApplyPatch(const GameProjectDecalPatch& patch) const noexcept {
    return MutateComponent<DecalComponent>(object_, [&](DecalComponent& decal) {
        using Field = GameProjectDecalPatchField;
        const uint32_t mask = patch.fieldMask;
        const auto Selected = [mask](Field field) { return (mask & GameProjectDecalPatchFields(field)) != 0u; };
        std::string baseColorTexture;
        std::string normalTexture;
        if (patch.structSize != kGameProjectDecalPatchV1Size || patch.version != kGameProjectDecalPatchVersion ||
            mask == 0u || (mask & ~kGameProjectDecalPatchKnownFields) != 0u || NUMERIC::AnyNonZero(patch.reserved0) ||
            NUMERIC::AnyNonZero(patch.reserved1) || (Selected(Field::Enabled) && patch.enabled > 1u) ||
            (Selected(Field::Size) && !IsFinite(patch.size)) || (Selected(Field::Color) && !IsFinite(patch.color)) ||
            (Selected(Field::Opacity) && !std::isfinite(patch.opacity)) ||
            (Selected(Field::Weights) && (!std::isfinite(patch.colorWeight) || !std::isfinite(patch.normalWeight) ||
                                          !std::isfinite(patch.materialWeight))) ||
            (Selected(Field::Material) && (!std::isfinite(patch.roughness) || !std::isfinite(patch.metallic))) ||
            (Selected(Field::AngleFade) && !std::isfinite(patch.angleFadeDegrees)) ||
            (Selected(Field::BaseColorTexture) &&
             !PROJECT::DETAIL::ReadAssetGuidText(patch.baseColorTextureAssetGuid, baseColorTexture)) ||
            (Selected(Field::NormalTexture) &&
             !PROJECT::DETAIL::ReadAssetGuidText(patch.normalTextureAssetGuid, normalTexture))) {
            return Code::InvalidRequest;
        }
        // 範囲への丸めは作者値と同じ NormalizeDecalSettings が行う。
        RENDER3D::DECAL::DecalSettings next = decal.GetSettings();
        if (Selected(Field::Enabled)) {
            next.enabled = patch.enabled != 0u;
        }
        if (Selected(Field::Size)) {
            next.size = {patch.size.x, patch.size.y, patch.size.z};
        }
        if (Selected(Field::BaseColorTexture)) {
            next.baseColorTexture = std::move(baseColorTexture);
        }
        if (Selected(Field::NormalTexture)) {
            next.normalTexture = std::move(normalTexture);
        }
        if (Selected(Field::Color)) {
            next.color = {patch.color.x, patch.color.y, patch.color.z};
        }
        if (Selected(Field::Opacity)) {
            next.opacity = patch.opacity;
        }
        if (Selected(Field::Weights)) {
            next.colorWeight = patch.colorWeight;
            next.normalWeight = patch.normalWeight;
            next.materialWeight = patch.materialWeight;
        }
        if (Selected(Field::Material)) {
            next.roughness = patch.roughness;
            next.metallic = patch.metallic;
        }
        if (Selected(Field::AngleFade)) {
            next.angleFadeDegrees = patch.angleFadeDegrees;
        }
        if (Selected(Field::SortOrder)) {
            next.sortOrder = patch.sortOrder;
        }
        decal.SetSettings(next);
        return Code::Success;
    });
}

// ---- Model ----

bool ModelView::TryGetAppearance(GameProjectModelAppearance& outAppearance) const noexcept {
    outAppearance = {};
    return ReadComponent<ModelComponent>(object_, [&](const ModelComponent& model) {
        const std::string& asset = model.GetAssetId();
        const std::string& material = model.GetMaterialSetAssetGuid().value;
        if (asset.size() >= sizeof(outAppearance.assetId) ||
            material.size() >= sizeof(outAppearance.materialSetAssetGuid)) {
            return false;
        }
        std::copy(asset.begin(), asset.end(), outAppearance.assetId);
        std::copy(material.begin(), material.end(), outAppearance.materialSetAssetGuid);
        return true;
    });
}

GameProjectWorldResult ModelView::ApplyAppearance(const GameProjectModelAppearance& appearance) const noexcept {
    return MutateComponent<ModelComponent>(object_, [&](ModelComponent& model) {
        const auto* assetEnd = std::find(std::begin(appearance.assetId), std::end(appearance.assetId), '\0');
        const auto* materialEnd =
            std::find(std::begin(appearance.materialSetAssetGuid), std::end(appearance.materialSetAssetGuid), '\0');
        if (appearance.structSize != sizeof(appearance) || appearance.version != 1 ||
            assetEnd == std::end(appearance.assetId) || assetEnd == appearance.assetId ||
            materialEnd == std::end(appearance.materialSetAssetGuid)) {
            return Code::InvalidRequest;
        }
        const std::string asset(appearance.assetId, assetEnd);
        const AssetGuid materialSet{std::string(appearance.materialSetAssetGuid, materialEnd)};
        GameObject* owner = model.GetOwner();
        // 形を自分で作る物体は、網格も材質も ProceduralMeshComponent が決める。
        if (owner == nullptr || owner->GetComponent<ProceduralMeshComponent>() != nullptr) {
            return Code::Unsupported;
        }
        const bool assetChanged = model.GetAssetId() != asset;
        // 同じ ID でも、読めていない模型は結び直す（読み込みに失敗した後で、ファイルが直った時）。
        const bool bindAsset = assetChanged || model.GetModelAsset() == nullptr;
        // 空 = 材質集を名指ししない。模型を替えた時は模型の既定の材質集、替えない時は名指しを外すだけ
        // （名指しの無い今の状態：既定の材質集・取り込んだ材質のどちらでも、そのまま）。
        const bool materialSetChanged =
            materialSet.IsValid()
                ? (!model.HasAuthoredMaterialSetSelection() || model.GetMaterialSetAssetGuid() != materialSet)
                : (assetChanged || model.GetMaterialSetAssetGuid().IsValid());
        if (!bindAsset && !materialSetChanged) {
            return Code::Success;
        }
        World* world = World::ResolveRuntimeWorld(object_.world.value);
        const RuntimeAssetContextService* assets =
            world != nullptr ? world->Services().Find<RuntimeAssetContextService>() : nullptr;
        if (assets == nullptr || assets->assetRegistry == nullptr || assets->modelManager == nullptr) {
            return Code::Unsupported;
        }
        // 変える前に全部確かめる（失敗した時は何も変えない）。材質集はその模型のものだけ使える。模型を読むのは
        // 材質集を確かめた後。
        if (materialSet.IsValid()) {
            const auto* binding = assets->assetRegistry->FindAs<ModelMaterialBindingAssetDescriptor>(materialSet);
            if (binding == nullptr || binding->data.modelAssetGuid.value != asset) {
                return Code::InvalidAsset;
            }
        }
        ModelAsset* modelAsset = model.GetModelAsset();
        if (bindAsset) {
            // もう読んである模型はそのまま使う（ほかの物体と共有している資産を、ここで読み直さない）。
            modelAsset = assets->modelManager->FindAsset(asset);
            if (modelAsset == nullptr || modelAsset->GetState() != ModelAsset::State::Loaded) {
                modelAsset = ResolveModelAssetNow(*assets->modelManager, *assets->assetRegistry, asset);
            }
            if (modelAsset == nullptr || modelAsset->GetState() != ModelAsset::State::Loaded) {
                return Code::InvalidAsset;
            }
        }
        if (assetChanged) {
            // 前の模型の番号・名前で指していた実行時の状態（材質の書き込み・節点の表示・鎖の調整）はここで消える。
            model.SetAssetId(asset);
        }
        if (bindAsset) {
            model.SetModelAsset(modelAsset);
            // 前の模型の姿勢を残さない（節点の並びが違う）。動画の系が次の更新で新しい模型の姿勢を出す
            // （止めてある Animator も、姿勢が無ければ一度だけ求める）。
            if (ANIMATION::AnimationPoseService* poses = world->Services().Find<ANIMATION::AnimationPoseService>()) {
                poses->Remove(owner->GetRuntimeHandle());
            }
        }
        if (materialSet.IsValid()) {
            model.SetMaterialSetAssetGuid(materialSet);
        } else if (materialSetChanged) {
            model.UseModelDefaultMaterials();
        }
        // 場面に置いた模型と同じ経路で材質を作り直す（同じ模型で材質集だけ替えた時は、実行時の書き込みも書き直す）。
        SceneRuntimeBuilder{}.FinalizeRuntimeObjectAssets(*owner, *assets->assetRegistry);
        owner->MarkRenderStateDirty();
        return Code::Success;
    });
}

GameProjectWorldResult ModelView::SetMaterialColorOverride(uint32_t materialIndex, GameProjectFloat3 baseColor,
                                                           float opacity, GameProjectFloat3 emissiveColor,
                                                           float emissiveStrength) const noexcept {
    return MutateComponent<ModelComponent>(object_, [&](ModelComponent& model) {
        if (!IsFinite(baseColor) || !std::isfinite(opacity) || !IsFinite(emissiveColor) ||
            !std::isfinite(emissiveStrength)) {
            return Code::InvalidRequest;
        }
        const ModelAsset* asset = model.GetModelAsset();
        if (asset == nullptr) {
            return Code::Unsupported;
        }
        if (materialIndex >= asset->materials.size()) {
            return Code::InvalidRequest;
        }
        std::unique_ptr<Material> copy{};
        if (model.GetRuntimeMaterialOverride(materialIndex) == nullptr) {
            copy = BuildImportedMaterialCopy(*asset, materialIndex);
            if (copy == nullptr) {
                return Code::MutationRejected;
            }
        }
        Material* material = model.BeginRuntimeMaterialColorOverride(materialIndex, std::move(copy));
        if (material == nullptr) {
            return Code::MutationRejected;
        }
        // 材質の変更は ModelComponent が受け取り、描画の同期へ届ける。
        const auto Color = [](float value) { return std::clamp(value, 0.0f, 64.0f); };
        material->SetBaseColor(
            {Color(baseColor.x), Color(baseColor.y), Color(baseColor.z), std::clamp(opacity, 0.0f, 1.0f)});
        material->SetEmissiveFactor({Color(emissiveColor.x), Color(emissiveColor.y), Color(emissiveColor.z)});
        material->SetEmissiveStrength(std::clamp(emissiveStrength, 0.0f, 64.0f));
        // ここで渡す発光は画面基準（1 = 露出後の白）。昼でも夜でも同じ明るさに光る。発光は特性の印がある材質だけが
        // 描く（発光の無い取り込み材質は印が無い）。印は描き分けの鍵に入るので、戻す時も元が光らない材質では外さない
        // （ModelComponent::ClearRuntimeMaterialColorOverride）。
        constexpr uint32_t kOverrideEmissive = MATERIAL_FEATURES::Emissive | MATERIAL_FEATURES::ScreenRelativeEmissive;
        if ((material->GetFeatureBits() & kOverrideEmissive) != kOverrideEmissive) {
            material->SetFeatureBits(material->GetFeatureBits() | kOverrideEmissive);
        }
        return Code::Success;
    });
}

bool ModelView::TryFindMaterialIndex(std::string_view materialName, uint32_t& outMaterialIndex) const noexcept {
    return ReadComponent<ModelComponent>(object_, [&](const ModelComponent& model) {
        const ModelAsset* asset = model.GetModelAsset();
        if (asset == nullptr) {
            return false;
        }
        for (uint32_t index = 0u; index < asset->materials.size(); ++index) {
            if (asset->materials[index].name == materialName) {
                outMaterialIndex = index;
                return true;
            }
        }
        return false;
    });
}

bool ModelView::TryGetNodeRestPosition(std::string_view nodeName, GameProjectFloat3& outPosition) const noexcept {
    return ReadComponent<ModelComponent>(object_, [&](const ModelComponent& model) {
        const ModelAsset* asset = model.GetModelAsset();
        if (asset == nullptr) {
            return false;
        }
        const auto node = std::find_if(asset->nodes.begin(), asset->nodes.end(),
                                       [&](const ModelNode& candidate) { return candidate.name == nodeName; });
        if (node == asset->nodes.end()) {
            return false;
        }
        const int nodeIndex = static_cast<int>(node - asset->nodes.begin());
        // 蒙皮の関節は逆バインド行列（頂点と同じ空間）を正にする。
        for (const SkeletonAsset& skin : asset->skins) {
            for (const SkeletonJoint& joint : skin.joints) {
                if (joint.nodeIndex == nodeIndex) {
                    const MATH::Vec3 position = MATH::TransformPoint(MATH::Inverse(joint.inverseBindMatrix), {});
                    outPosition = {position.x, position.y, position.z};
                    return true;
                }
            }
        }
        MATH::Mat4 world = MATH::Mat4::Identity();
        for (int index = nodeIndex; index >= 0 && static_cast<size_t>(index) < asset->nodes.size();
             index = asset->nodes[static_cast<size_t>(index)].parent) {
            const ModelNode& current = asset->nodes[static_cast<size_t>(index)];
            const MATH::Mat4 local =
                current.hasLocalMatrix ? current.localMatrix
                                       : MATH::Mat4::TRS(current.localTransform.position,
                                                         current.localTransform.rotation, current.localTransform.scale);
            world = local * world;
        }
        const MATH::Vec3 position = MATH::TransformPoint(world, {});
        outPosition = {position.x, position.y, position.z};
        return true;
    });
}

bool ModelView::TryGetMaterialColor(uint32_t materialIndex, GameProjectModelMaterialColor& outColor) const noexcept {
    if (outColor.structSize != sizeof(GameProjectModelMaterialColor) || outColor.version != 1u) {
        return false;
    }
    GameProjectModelMaterialColor snapshot{};
    outColor = snapshot;
    return ReadComponent<ModelComponent>(object_, [&](const ModelComponent& model) {
        const ModelAsset* asset = model.GetModelAsset();
        if (asset == nullptr || materialIndex >= asset->materials.size()) {
            return false;
        }
        MATH::Vec4 base{};
        MATH::Vec3 emissive{};
        if (const Material* material = model.GetRuntimeMaterialOverride(materialIndex)) {
            base = material->GetBaseColor();
            emissive = material->GetEmissiveFactor();
            snapshot.emissiveStrength = material->GetEmissiveStrength();
            snapshot.emissiveRelativeToScreen =
                (material->GetFeatureBits() & MATERIAL_FEATURES::ScreenRelativeEmissive) != 0u ? 1u : 0u;
        } else {
            const MaterialAsset& imported = asset->materials[materialIndex];
            base = imported.baseColorFactor;
            emissive = imported.emissiveFactor;
            snapshot.emissiveStrength = imported.emissiveStrength;
        }
        snapshot.baseColor = {base.x, base.y, base.z};
        snapshot.opacity = base.w;
        snapshot.emissiveColor = {emissive.x, emissive.y, emissive.z};
        outColor = snapshot;
        return true;
    });
}

GameProjectWorldResult ModelView::ClearMaterialColorOverride(uint32_t materialIndex) const noexcept {
    return MutateComponent<ModelComponent>(object_, [materialIndex](ModelComponent& model) {
        const ModelAsset* asset = model.GetModelAsset();
        if (asset == nullptr) {
            return Code::Unsupported;
        }
        if (materialIndex >= asset->materials.size()) {
            return Code::InvalidRequest;
        }
        model.ClearRuntimeMaterialColorOverride(materialIndex);
        return Code::Success;
    });
}

GameProjectWorldResult ModelView::SetMaterialParameter(uint32_t materialIndex, std::string_view parameterId,
                                                       GameProjectFloat4 value) const noexcept {
    return MutateComponent<ModelComponent>(object_, [&](ModelComponent& model) {
        if (parameterId.empty() || !std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z) ||
            !std::isfinite(value.w)) {
            return Code::InvalidRequest;
        }
        const ModelAsset* asset = model.GetModelAsset();
        if (asset == nullptr) {
            return Code::Unsupported;
        }
        if (materialIndex >= asset->materials.size()) {
            return Code::InvalidRequest;
        }
        // 取り込んだ材質の写しは材質程序の引数を持たないので、写しを作らずに断る。
        Material* material = model.GetRuntimeMaterialOverride(materialIndex);
        if (material == nullptr || material->GetMaterialParameterProjection() == nullptr) {
            return Code::Unsupported;
        }
        std::string error{};
        const MATH::Vec4 numeric{value.x, value.y, value.z, value.w};
        if (!RENDER3D::MATERIAL::SetMaterialProgramParameter(*material, parameterId, numeric, error)) {
            return Code::InvalidRequest;
        }
        // 材質を作り直した時に書き直せるよう、書いた値を模型に残す。
        model.RecordRuntimeMaterialWrite({materialIndex, std::string(parameterId), false, numeric, {}});
        return Code::Success;
    });
}

GameProjectWorldResult ModelView::SetMaterialTexture(uint32_t materialIndex, std::string_view resourceId,
                                                     std::string_view textureAssetGuid) const noexcept {
    return MutateComponent<ModelComponent>(object_, [&](ModelComponent& model) {
        if (resourceId.empty() || textureAssetGuid.empty()) {
            return Code::InvalidRequest;
        }
        const ModelAsset* asset = model.GetModelAsset();
        const World* world = World::ResolveRuntimeWorld(object_.world.value);
        const RuntimeAssetContextService* assets =
            world != nullptr ? world->Services().Find<RuntimeAssetContextService>() : nullptr;
        if (asset == nullptr || assets == nullptr || assets->assetRegistry == nullptr) {
            return Code::Unsupported;
        }
        const AssetGuid texture{std::string(textureAssetGuid)};
        if (materialIndex >= asset->materials.size() ||
            assets->assetRegistry->FindAs<TextureAssetDescriptor>(texture) == nullptr) {
            return Code::InvalidRequest;
        }
        if (model.GetRuntimeMaterialOverride(materialIndex) == nullptr) {
            std::unique_ptr<Material> copy = BuildImportedMaterialCopy(*asset, materialIndex);
            if (copy == nullptr) {
                return Code::MutationRejected;
            }
            model.SetRuntimeMaterialOverride(materialIndex, std::move(copy));
        }
        Material* material = model.GetRuntimeMaterialOverride(materialIndex);
        std::string error{};
        if (material == nullptr || !MaterialRuntimeBuilder{}.SetMaterialTexture(*material, resourceId, texture,
                                                                                *assets->assetRegistry, error)) {
            return Code::InvalidRequest;
        }
        model.RecordRuntimeMaterialWrite({materialIndex, std::string(resourceId), true, {}, texture});
        return Code::Success;
    });
}

size_t ModelView::CopyImportExtension(std::string_view extensionName, GameProjectModelImportExtensionPart part,
                                      char* buffer, size_t capacity) const noexcept {
    size_t length = 0u;
    (void)ReadComponent<ModelComponent>(object_, [&](const ModelComponent& model) {
        const ModelAsset* asset = model.GetModelAsset();
        if (asset == nullptr) {
            return false;
        }
        const auto found =
            std::find_if(asset->importExtensions.begin(), asset->importExtensions.end(),
                         [&](const ModelImportExtension& extension) { return extension.name == extensionName; });
        if (found == asset->importExtensions.end()) {
            return false;
        }
        const std::string& text =
            part == GameProjectModelImportExtensionPart::ModuleData ? found->moduleData : found->json;
        length = text.size();
        if (buffer != nullptr && capacity >= length) {
            std::memcpy(buffer, text.data(), length);
        }
        return true;
    });
    return length;
}

GameProjectWorldResult ModelView::SetNodeVisibility(std::string_view nodeName, bool visible,
                                                    GameProjectModelNodeVisibilityScope scope) const noexcept {
    return MutateComponent<ModelComponent>(object_, [&](ModelComponent& model) {
        if (!IsValidNodeName(nodeName) || scope >= GameProjectModelNodeVisibilityScope::Count) {
            return Code::InvalidRequest;
        }
        return model.SetRuntimeNodeVisibilityOverride(nodeName, visible,
                                                      scope == GameProjectModelNodeVisibilityScope::NodeAndDescendants)
                   ? Code::Success
                   : Code::MutationRejected;
    });
}

GameProjectWorldResult ModelView::ClearNodeVisibility(std::string_view nodeName) const noexcept {
    return MutateComponent<ModelComponent>(object_, [&](ModelComponent& model) {
        if (!IsValidNodeName(nodeName)) {
            return Code::InvalidRequest;
        }
        (void)model.ClearRuntimeNodeVisibilityOverride(nodeName);
        return Code::Success;
    });
}

GameProjectWorldResult ModelView::ClearAllNodeVisibility() const noexcept {
    return MutateComponent<ModelComponent>(object_, [](ModelComponent& model) {
        model.ClearRuntimeNodeVisibilityOverrides();
        return Code::Success;
    });
}

GameProjectWorldResult ModelView::SetExpressionWeight(std::string_view expressionName, float weight) const noexcept {
    return MutateComponent<ModelComponent>(object_, [&](ModelComponent& model) {
        const ModelAsset* asset = model.GetModelAsset();
        if (asset == nullptr) {
            return Code::Unsupported;
        }
        const bool known =
            std::any_of(asset->expressions.begin(), asset->expressions.end(),
                        [&](const ModelExpression& expression) { return expression.name == expressionName; });
        return known && model.SetRuntimeMorphWeight(MorphWeightSettingKind::Expression, expressionName, weight)
                   ? Code::Success
                   : Code::InvalidRequest;
    });
}

GameProjectWorldResult ModelView::SetMorphTargetWeight(std::string_view targetName, float weight) const noexcept {
    return MutateComponent<ModelComponent>(object_, [&](ModelComponent& model) {
        const ModelAsset* asset = model.GetModelAsset();
        if (asset == nullptr) {
            return Code::Unsupported;
        }
        const bool known = std::any_of(asset->meshes.begin(), asset->meshes.end(), [&](const MeshAsset& mesh) {
            return std::find(mesh.morphTargetNames.begin(), mesh.morphTargetNames.end(), targetName) !=
                   mesh.morphTargetNames.end();
        });
        return known && model.SetRuntimeMorphWeight(MorphWeightSettingKind::Target, targetName, weight)
                   ? Code::Success
                   : Code::InvalidRequest;
    });
}

GameProjectWorldResult ModelView::ClearMorphWeights() const noexcept {
    return MutateComponent<ModelComponent>(object_, [](ModelComponent& model) {
        model.ClearRuntimeMorphWeights();
        return Code::Success;
    });
}

namespace {
bool HasSpringChain(const ModelAsset& asset, std::string_view name) {
    return std::any_of(asset.springBones.springs.begin(), asset.springBones.springs.end(),
                       [name](const SpringBoneChain& chain) { return chain.name == name; });
}
} // namespace

GameProjectWorldResult ModelView::SetSpringChain(std::string_view chainName, bool enabled, float stiffnessScale,
                                                 float dragScale, float gravityScale) const noexcept {
    return MutateComponent<ModelComponent>(object_, [&](ModelComponent& model) {
        const ModelAsset* asset = model.GetModelAsset();
        if (asset == nullptr) {
            return Code::Unsupported;
        }
        SpringChainSetting setting{std::string(chainName), enabled, stiffnessScale, dragScale, gravityScale};
        return HasSpringChain(*asset, chainName) && model.SetRuntimeSpringChain(setting) ? Code::Success
                                                                                         : Code::InvalidRequest;
    });
}

bool ModelView::TryGetSpringChain(std::string_view chainName, bool& outEnabled, float& outStiffnessScale,
                                  float& outDragScale, float& outGravityScale) const noexcept {
    return ReadComponent<ModelComponent>(object_, [&](const ModelComponent& model) {
        const ModelAsset* asset = model.GetModelAsset();
        if (asset == nullptr || !HasSpringChain(*asset, chainName)) {
            return false;
        }
        const SpringChainSetting setting = model.ResolveSpringChain(chainName);
        outEnabled = setting.enabled;
        outStiffnessScale = setting.stiffnessScale;
        outDragScale = setting.dragScale;
        outGravityScale = setting.gravityScale;
        return true;
    });
}

GameProjectWorldResult ModelView::ClearSpringChains() const noexcept {
    return MutateComponent<ModelComponent>(object_, [](ModelComponent& model) {
        model.ClearRuntimeSpringChains();
        return Code::Success;
    });
}

GameProjectWorldResult ModelView::ResetSpringBones() const noexcept {
    return MutateComponent<ModelComponent>(object_, [](ModelComponent& model) {
        model.RequestSpringBoneReset();
        return Code::Success;
    });
}

GameProjectWorldResult ModelView::SetPostGroupMask(uint32_t mask) const noexcept {
    return MutateComponent<ModelComponent>(object_, [mask](ModelComponent& model) {
        return model.SetRuntimePostGroupMask(mask) ? Code::Success : Code::InvalidRequest;
    });
}

GameProjectWorldResult ModelView::ClearPostGroupMask() const noexcept {
    return MutateComponent<ModelComponent>(object_, [](ModelComponent& model) {
        model.ClearRuntimePostGroupMask();
        return Code::Success;
    });
}

// ---- WorldSprite ----

bool WorldSpriteView::TryGetState(GameProjectWorldSpriteState& outState) const noexcept {
    outState = {};
    return ReadComponent<WorldSpriteComponent>(object_, [&](const WorldSpriteComponent& sprite) {
        const MATH::Vec2& size = sprite.GetSize();
        const MATH::Vec3& tint = sprite.GetTint();
        const MATH::Vec2 pivot = sprite.GetEffectivePivot();
        outState.stateRevision = sprite.GetStateRevision();
        outState.size = {size.x, size.y};
        outState.tint = {tint.x, tint.y, tint.z};
        outState.opacity = sprite.GetOpacity();
        outState.pivot = {pivot.x, pivot.y};
        outState.alphaCutoff = sprite.GetAlphaCutoff();
        outState.transparentSortPriority = sprite.GetTransparentSortPriority();
        outState.facing = static_cast<GameProjectWorldSpriteFacingMode>(sprite.GetFacingMode());
        outState.alphaMode = static_cast<GameProjectWorldSpriteAlphaMode>(sprite.GetAlphaMode());
        outState.visible = sprite.IsVisible() ? 1u : 0u;
        outState.preserveAspect = sprite.GetPreserveAspect() ? 1u : 0u;
        outState.flipX = sprite.GetFlipX() ? 1u : 0u;
        return true;
    });
}

GameProjectWorldResult WorldSpriteView::SetTexture(std::string_view textureAssetGuid) const noexcept {
    return MutateComponent<WorldSpriteComponent>(object_, [&](WorldSpriteComponent& sprite) {
        if (textureAssetGuid.size() > 128u || textureAssetGuid.find('\0') != std::string_view::npos) {
            return Code::InvalidRequest;
        }
        sprite.SetTextureAssetGuid(AssetGuid{std::string(textureAssetGuid)});
        return Code::Success;
    });
}

GameProjectWorldResult WorldSpriteView::ApplyPatch(const GameProjectWorldSpritePatch& patch) const noexcept {
    return MutateComponent<WorldSpriteComponent>(object_, [&](WorldSpriteComponent& sprite) {
        const uint32_t mask = patch.fieldMask;
        const auto Selected = [mask](GameProjectWorldSpritePatchField field) noexcept {
            return (mask & GameProjectWorldSpritePatchFields(field)) != 0u;
        };
        if (patch.structSize != kGameProjectWorldSpritePatchV1Size ||
            patch.version != kGameProjectWorldSpritePatchVersion || mask == 0u ||
            (mask & ~kGameProjectWorldSpritePatchKnownFields) != 0u || patch.reserved0 != 0u ||
            NUMERIC::AnyNonZero(patch.reserved1) ||
            (Selected(GameProjectWorldSpritePatchField::Visible) && patch.visible > 1u) ||
            (Selected(GameProjectWorldSpritePatchField::PreserveAspect) && patch.preserveAspect > 1u) ||
            (Selected(GameProjectWorldSpritePatchField::Facing) &&
             patch.facing >= GameProjectWorldSpriteFacingMode::Count) ||
            (Selected(GameProjectWorldSpritePatchField::AlphaMode) &&
             patch.alphaMode >= GameProjectWorldSpriteAlphaMode::Count) ||
            (Selected(GameProjectWorldSpritePatchField::FlipX) && patch.flipX > 1u) ||
            (Selected(GameProjectWorldSpritePatchField::Size) &&
             (!std::isfinite(patch.size.x) || !std::isfinite(patch.size.y))) ||
            (Selected(GameProjectWorldSpritePatchField::Tint) && !IsFinite(patch.tint)) ||
            (Selected(GameProjectWorldSpritePatchField::Opacity) && !std::isfinite(patch.opacity)) ||
            (Selected(GameProjectWorldSpritePatchField::Pivot) &&
             (!std::isfinite(patch.pivot.x) || !std::isfinite(patch.pivot.y))) ||
            (Selected(GameProjectWorldSpritePatchField::AlphaCutoff) && !std::isfinite(patch.alphaCutoff))) {
            return Code::InvalidRequest;
        }
        if (sprite.IsCanvasSourceOnly() && Selected(GameProjectWorldSpritePatchField::FlipX)) {
            return Code::Unsupported;
        }
        WorldSpriteComponent::RuntimeState next = sprite.GetRuntimeState();
        if (Selected(GameProjectWorldSpritePatchField::Visible)) {
            next.visible = patch.visible != 0u;
        }
        if (Selected(GameProjectWorldSpritePatchField::FlipX)) {
            next.flipX = patch.flipX != 0u;
        }
        if (Selected(GameProjectWorldSpritePatchField::Size)) {
            next.size = {patch.size.x, patch.size.y};
            next.sizeExplicit = true;
        }
        if (Selected(GameProjectWorldSpritePatchField::PreserveAspect)) {
            next.preserveAspect = patch.preserveAspect != 0u;
        }
        if (Selected(GameProjectWorldSpritePatchField::Facing)) {
            next.facing = static_cast<WorldSpriteComponent::FacingMode>(patch.facing);
        }
        if (Selected(GameProjectWorldSpritePatchField::Tint)) {
            next.tint = {patch.tint.x, patch.tint.y, patch.tint.z};
        }
        if (Selected(GameProjectWorldSpritePatchField::Opacity)) {
            next.opacity = patch.opacity;
        }
        if (Selected(GameProjectWorldSpritePatchField::Pivot)) {
            next.pivot = {patch.pivot.x, patch.pivot.y};
            next.pivotExplicit = true;
        }
        if (Selected(GameProjectWorldSpritePatchField::AlphaMode)) {
            next.alphaMode = static_cast<WorldSpriteComponent::AlphaMode>(patch.alphaMode);
        }
        if (Selected(GameProjectWorldSpritePatchField::AlphaCutoff)) {
            next.alphaCutoff = patch.alphaCutoff;
        }
        if (Selected(GameProjectWorldSpritePatchField::TransparentSortPriority)) {
            next.transparentSortPriority = patch.transparentSortPriority;
        }
        (void)sprite.ApplyRuntimeState(next);
        return Code::Success;
    });
}

// ---- WorldText ----

bool WorldTextView::TryGetState(GameProjectWorldTextState& outState) const noexcept {
    outState = {};
    return ReadComponent<WorldTextComponent>(object_, [&](const WorldTextComponent& text) {
        const auto color = text.GetColor();
        const auto outline = text.GetOutlineColor();
        const auto size = text.GetLayoutSize();
        outState.color = {color.x, color.y, color.z};
        outState.outlineColor = {outline.x, outline.y, outline.z};
        outState.layoutSize = {size.x, size.y};
        outState.fontHeight = text.GetFontHeight();
        outState.outlineWidth = text.GetOutlineWidth();
        outState.opacity = text.GetOpacity();
        outState.revealAmount = text.GetRevealAmount();
        outState.visible = text.IsVisible() ? 1u : 0u;
        return true;
    });
}

GameProjectWorldResult WorldTextView::ApplyPatch(const GameProjectWorldTextPatch& patch) const noexcept {
    return MutateComponent<WorldTextComponent>(object_, [&](WorldTextComponent& text) {
        const auto& v = patch.values;
        using F = GameProjectWorldTextPatchField;
        const auto has = [&](F field) { return (patch.fieldMask & GameProjectWorldTextPatchFields(field)) != 0u; };
        if (patch.structSize != sizeof(patch) || patch.version != 1u || patch.reserved || v.structSize != sizeof(v) ||
            v.version != 1u || v.reserved || !patch.fieldMask ||
            (patch.fieldMask & ~kGameProjectWorldTextPatchKnownFields) || (has(F::Visible) && v.visible > 1u) ||
            (has(F::Color) && !IsFinite(v.color)) || (has(F::OutlineColor) && !IsFinite(v.outlineColor)) ||
            (has(F::Opacity) && !std::isfinite(v.opacity)) ||
            (has(F::RevealAmount) && !std::isfinite(v.revealAmount)) ||
            (has(F::OutlineWidth) && !std::isfinite(v.outlineWidth)) ||
            (has(F::FontHeight) && (!std::isfinite(v.fontHeight) || v.fontHeight <= 0.0f)) ||
            (has(F::LayoutSize) && (!std::isfinite(v.layoutSize.x) || !std::isfinite(v.layoutSize.y) ||
                                    v.layoutSize.x <= 0.0f || v.layoutSize.y <= 0.0f))) {
            return Code::InvalidRequest;
        }
        if (has(F::Visible)) {
            text.SetVisible(v.visible != 0u);
        }
        if (has(F::Color)) {
            text.SetColor({v.color.x, v.color.y, v.color.z});
        }
        if (has(F::OutlineColor)) {
            text.SetOutlineColor({v.outlineColor.x, v.outlineColor.y, v.outlineColor.z});
        }
        if (has(F::OutlineWidth)) {
            text.SetOutlineWidth(v.outlineWidth);
        }
        if (has(F::Opacity)) {
            text.SetOpacity(v.opacity);
        }
        if (has(F::RevealAmount)) {
            text.SetRevealAmount(v.revealAmount);
        }
        if (has(F::LayoutSize)) {
            text.SetLayoutSize({v.layoutSize.x, v.layoutSize.y});
        }
        if (has(F::FontHeight)) {
            text.SetFontHeight(v.fontHeight);
        }
        return Code::Success;
    });
}

GameProjectWorldResult WorldTextView::SetContent(std::string_view value,
                                                 std::string_view fontAssetPath) const noexcept {
    return MutateComponent<WorldTextComponent>(object_, [&](WorldTextComponent& text) {
        if (value.size() > kGameProjectWorldTextMaximumBytes || fontAssetPath.size() > 4096u ||
            value.find('\0') != std::string_view::npos || fontAssetPath.find('\0') != std::string_view::npos) {
            return Code::InvalidRequest;
        }
        if (text.GetText() == value && (fontAssetPath.empty() || text.GetFontAssetPath() == fontAssetPath)) {
            return Code::Success;
        }
        // 文字列確保が失敗しても一部だけ更新しない。
        std::string content(value);
        std::string font(fontAssetPath);
        text.SetText(std::move(content));
        if (!font.empty()) {
            text.SetFontAssetPath(std::move(font));
        }
        return Code::Success;
    });
}

} // namespace HIKARI

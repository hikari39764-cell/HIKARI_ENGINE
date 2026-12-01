#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Core/HIKARI_AssetGuid.h"
#include "RenderContracts/Asset/HIKARI_AssetTypeEnum.h"
#include "RenderContracts/Model/HIKARI_ModelAssetTypes.h"
#include "RenderContracts/Model/HIKARI_ModelMorphWeights.h"
#include "Core/Serialization/Json/HIKARI_JsonFields.h"
#include "Core/Text/HIKARI_EnumNames.h"
#include "Render3D/Core/HIKARI_Material.h"
#include "Scene/Components/HIKARI_IComponent.h"
#include "Scene/Geometry/HIKARI_GeometryFitProvider.h"

namespace HIKARI {

struct AuthoringFieldDescriptor;

class ModelAsset;

enum class ModelRenderDebugMode {
    Normal,
    WireOverlay,
    WireOnly,
    BoundsOnly,
};

inline constexpr TEXT::EnumName<ModelRenderDebugMode> kModelRenderDebugModeNames[] = {
    {ModelRenderDebugMode::Normal, "Normal"},
    {ModelRenderDebugMode::WireOverlay, "WireOverlay"},
    {ModelRenderDebugMode::WireOnly, "WireOnly"},
    {ModelRenderDebugMode::BoundsOnly, "BoundsOnly"},
};

// 作者値（シーン文書の properties と同じ形）のうち、項目表（kModelFields）で宣言できる項目。材質セットの選択
// （materialSetAssetGuid。項目の有無が「作者が選んだか」を表す）と材質の上書き（materialOverrides）は、モデルの材質
// スロットごとに決まるので、部件が読み書きし、検査器が欄を出す。
struct ModelSettings {
    std::string assetId{};
    bool visible = true;
    bool castShadow = true;
    bool receiveShadow = true;
    bool renderStatic = false;
    bool includeInLightingBake = true;
    // 最上位ビットは実行時専用（SetRuntimePostGroupMask）なので保存しない。
    uint32_t postGroupMask = 0;
    ModelRenderDebugMode debugRenderMode = ModelRenderDebugMode::Normal;
    uint32_t wireColor = 0x00FFAAFF;
    uint32_t maxWireLines = 20000;
    bool wirePerPrimitiveColor = true;
};

// wireColor（パックした RGBA）の編集欄（kModelFields の Draw）。色として編集し、アルファは保つ。
bool DrawModelWireColor(IInspectorBuilder& builder, const AuthoringFieldDescriptor& field, uint32_t& value,
                        const ModelSettings& owner);

inline constexpr auto kModelFields = [](auto&& field) {
    using S = ModelSettings;
    using namespace JSONFIELDS;
    constexpr auto wired = [](const S& s) { return s.debugRenderMode != ModelRenderDebugMode::Normal; };
    constexpr auto lined = [](const S& s) {
        return s.debugRenderMode == ModelRenderDebugMode::WireOverlay ||
               s.debugRenderMode == ModelRenderDebugMode::WireOnly;
    };
    field("assetId", &S::assetId, Label{"Model Asset"}, Help{"Model asset GUID assigned to this component."},
          AssetRef{AssetType::Model}, Common{});
    field("visible", &S::visible, Label{"Visible"}, Help{"Controls whether the model is submitted for rendering."},
          Common{});
    field("castShadow", &S::castShadow, Label{"Cast Shadow"}, Help{"Controls whether the model casts shadows."},
          Common{});
    field("receiveShadow", &S::receiveShadow, Label{"Receive Shadow"},
          Help{"Controls whether the model receives shadows."}, Common{});
    field("renderStatic", &S::renderStatic, Label{"Render Static"},
          Help{"Marks the render surface as static authoring data."}, Common{});
    field("includeInLightingBake", &S::includeInLightingBake, Label{"Include In Lighting Bake"},
          Help{"Includes the model surface in authored lighting bakes. Surface GI needs a unique UV1 inside 0-1; if it "
               "is invalid, the Probe / Sky fallback stays active."},
          Common{});
    field("postGroupMask", &S::postGroupMask, Label{"Post Group Mask"}, Help{"Post-process group bit mask."});

    constexpr const char* kDebug = "Debug Display";
    field("debugRenderMode", &S::debugRenderMode, kModelRenderDebugModeNames, Label{"Render Debug Mode"},
          Help{"Draw the model normally, with a wireframe overlay, as wireframe only, or as its bounding box."},
          Group{kDebug});
    field("wireColor", &S::wireColor, Label{"Wire Color"}, Draw{&DrawModelWireColor}, Show{wired}, Group{kDebug});
    field("maxWireLines", &S::maxWireLines, Range{1.0, 2147483647.0}, Label{"Max Wire Lines"},
          Help{"Line budget for this model; lines beyond it are skipped."}, Show{lined}, Group{kDebug});
    field("wirePerPrimitiveColor", &S::wirePerPrimitiveColor, Label{"Color Per Primitive"},
          Help{"Give each mesh primitive its own wire colour instead of Wire Color."}, Show{lined}, Group{kDebug});
};

// 最上位ビットを落とし、範囲へ丸める。
ModelSettings NormalizeModelSettings(ModelSettings settings);

struct ModelMaterialOverrideSlot {
    MaterialSlotId slotId{};
    AssetGuid materialAssetGuid{};
};

// 実行時の色の上書き（ゲームコードの受けた攻撃の発光など）を始める前の色。解くとこの色へ戻す。
struct RuntimeMaterialColor {
    MATH::Vec4 baseColor{1.0f, 1.0f, 1.0f, 1.0f};
    MATH::Vec3 emissiveFactor{};
    float emissiveStrength = 1.0f;
    uint32_t featureBits = 0u;
};

struct RuntimeMaterialOverrideSlot {
    uint32_t materialIndex = 0;
    std::unique_ptr<Material> material{};
    std::optional<RuntimeMaterialColor> colorBeforeOverride{};
};

// 項目コードが実行時の材質に書いた引数・貼り図（ModelView::SetMaterialParameter / SetMaterialTexture）。
// 材質を作り直すと実行時の上書きは新しい材質に替わるので、運行時の層がこれを新しい材質へ書き直す
// （書いた部件は自分の設定が変わるまで書き直さない）。模型を替えた時に消す。
struct RuntimeMaterialWrite {
    uint32_t materialIndex = 0;
    // 引数 id か資源 id。
    std::string id{};
    bool texture = false;
    MATH::Vec4 value{};
    AssetGuid textureGuid{};
};

struct RuntimeModelNodeVisibilityOverride {
    std::string nodeName{};
    bool visible = true;
    bool includeDescendants = true;
};

// 摆動骨の鎖 1 つの調整（模型の鎖の名前で指す）。作者が場面に保存する分と、実行時に項目コードが重ねる分がある。
// 倍率は鎖の全ての関節の刚度・阻力・重力に掛ける。
struct SpringChainSetting {
    std::string name;
    bool enabled = true;
    float stiffnessScale = 1.0f;
    float dragScale = 1.0f;
    float gravityScale = 1.0f;

    friend bool operator==(const SpringChainSetting&, const SpringChainSetting&) = default;
};

class ModelComponent final : public IComponent, public IGeometryFitProvider {
public:
    ~ModelComponent() override;

    std::string_view GetTypeName() const override { return "ModelComponent"; }

    void SetModelAsset(ModelAsset* asset);
    ModelAsset* GetModelAsset();
    const ModelAsset* GetModelAsset() const;

    void SetVisible(bool visible);
    bool IsVisible() const;
    bool GetCastShadow() const;
    bool GetReceiveShadow() const;
    void SetRenderStatic(bool enabled);
    bool IsRenderStatic() const;
    void SetIncludeInLightingBake(bool enabled);
    bool GetIncludeInLightingBake() const;
    ModelRenderDebugMode GetRenderDebugMode() const;
    uint32_t GetWireColor() const;
    uint32_t GetMaxWireLines() const;
    bool GetWirePerPrimitiveColor() const;

#if defined(HIKARI_WITH_EDITOR)
    void BuildInspector(IInspectorBuilder& builder) override;
#endif
    void Serialize(nlohmann::json& out) const override;
    void Deserialize(const nlohmann::json& in) override;
    bool QueryGeometryFit(GeometryFitDesc& outFit) const noexcept override;

    const std::string& GetAssetId() const;
    void SetAssetId(std::string assetId);

    const AssetGuid& GetMaterialSetAssetGuid() const noexcept;
    bool HasAuthoredMaterialSetSelection() const noexcept;
    void SetMaterialSetAssetGuid(AssetGuid materialSetGuid);
    // 材質集を選んでいない状態へ戻す（模型に付いた既定の材質集を使う。場面に置いたばかりの模型と同じ）。
    void UseModelDefaultMaterials();
    void UseImportedModelMaterials();
    void ClearMaterialSetAssetGuid();

    uint32_t GetPostGroupMask() const;
    bool SetRuntimePostGroupMask(uint32_t mask);
    void ClearRuntimePostGroupMask();

    const std::vector<ModelMaterialOverrideSlot>& GetMaterialOverrides() const;
    void SetMaterialOverride(MaterialSlotId slotId, AssetGuid materialGuid);
    void ClearMaterialOverride(MaterialSlotId slotId);
    Material* GetRuntimeMaterialOverride(uint32_t slotIndex);
    const Material* GetRuntimeMaterialOverride(uint32_t slotIndex) const;
    void SetRuntimeMaterialOverride(uint32_t slotIndex, std::unique_ptr<Material> material);
    void ClearRuntimeMaterialOverride(uint32_t slotIndex);
    void ClearRuntimeMaterialOverride(MaterialSlotId slotId);
    void ClearRuntimeMaterialOverrides();
    const std::vector<RuntimeMaterialOverrideSlot>& GetRuntimeMaterialOverrides() const noexcept;
    // 同じ槽・同じ id・同じ種類の書き込みは最後の値だけ残す。
    void RecordRuntimeMaterialWrite(RuntimeMaterialWrite write);
    const std::vector<RuntimeMaterialWrite>& GetRuntimeMaterialWrites() const noexcept;
    // 色の上書きを始め、変える材質を返す。上書きの無い槽は copy（取り込んだ材質の写し）で始める。copy も無ければ null。
    // 写しは解いた後も残す（同じ見た目の写しを付け外しするたびに描画の経路を組み直さない）。
    Material* BeginRuntimeMaterialColorOverride(uint32_t slotIndex, std::unique_ptr<Material> copy);
    // 色の上書きを始める前の色へ戻す。上書きしていなければ何もしない。
    void ClearRuntimeMaterialColorOverride(uint32_t slotIndex);
    bool SetRuntimeNodeVisibilityOverride(std::string_view nodeName, bool visible, bool includeDescendants);
    bool ClearRuntimeNodeVisibilityOverride(std::string_view nodeName);
    void ClearRuntimeNodeVisibilityOverrides();
    const std::vector<RuntimeModelNodeVisibilityOverride>& GetRuntimeNodeVisibilityOverrides() const noexcept;
    // Resolves the stored exact-name overrides against one concrete model
    // snapshot. Empty means all nodes are visible.
    std::vector<uint8_t> ResolveRuntimeNodeVisibilityMask(const ModelAsset& model) const;

    // 作者が場面に保存する形態目標の設定（表情か形態目標の名前と重み）。同じ種類・名前は置き換える。名前が空・長すぎる、
    // 重みが有限でない時は false で何もしない。
    const std::vector<MorphWeightSetting>& GetMorphWeights() const noexcept;
    bool SetMorphWeight(MorphWeightSettingKind kind, std::string_view name, float weight);
    void ClearMorphWeights();
    // 実行時だけ重ねる設定（Scene 文書は変えない）。作者の設定と同じ種類・名前なら実行時が勝つ。
    bool SetRuntimeMorphWeight(MorphWeightSettingKind kind, std::string_view name, float weight);
    void ClearRuntimeMorphWeights();
    // 作者と実行時の設定を model に当てた最終の重み。設定が無ければ nullptr（描画は網格の既定の重み）。
    std::shared_ptr<const ModelMorphWeights> ResolveMorphWeights(const ModelAsset& model) const;

    // 摆動骨の鎖の調整。名前が空・長すぎる、倍率が 0〜16 の有限でない時は false で何もしない。
    const std::vector<SpringChainSetting>& GetSpringChains() const noexcept;
    bool SetSpringChain(const SpringChainSetting& setting);
    bool SetRuntimeSpringChain(const SpringChainSetting& setting);
    void ClearRuntimeSpringChains();
    // 鎖の実効の設定（実行時 → 作者 → 既定の順に探す）。
    SpringChainSetting ResolveSpringChain(std::string_view name) const;
    // 揺れを今の姿勢から始め直す（瞬間移動の後など）。動画の系はこの番号が変わったら尾を作り直す。
    void RequestSpringBoneReset() noexcept;
    uint64_t GetSpringBoneResetRevision() const noexcept;

private:
#if defined(HIKARI_WITH_EDITOR)
    void BuildMorphWeightInspector(IInspectorBuilder& builder);
    void BuildSpringBoneInspector(IInspectorBuilder& builder);
#endif

    ModelAsset* asset_ = nullptr;
    ModelSettings settings_{};
    std::optional<uint32_t> runtimePostGroupMask_{};
    AssetGuid materialSetAssetGuid_{};
    bool materialSetSelectionAuthored_ = false;
    std::vector<ModelMaterialOverrideSlot> materialOverrides_{};
    std::vector<RuntimeMaterialOverrideSlot> runtimeMaterialOverrides_{};
    std::vector<RuntimeMaterialWrite> runtimeMaterialWrites_{};
    std::vector<RuntimeModelNodeVisibilityOverride> runtimeNodeVisibilityOverrides_{};
    std::vector<MorphWeightSetting> morphWeights_{};
    std::vector<MorphWeightSetting> runtimeMorphWeights_{};
    // 設定が変わるたびに進む。解いた重みは（模型、模型の世代、この値）が同じ間だけ使い回す。
    uint64_t morphWeightRevision_ = 1u;
    mutable std::shared_ptr<const ModelMorphWeights> resolvedMorphWeights_{};
    mutable const ModelAsset* resolvedMorphModel_ = nullptr;
    mutable uint64_t resolvedMorphModelRevision_ = 0u;
    mutable uint64_t resolvedMorphWeightRevision_ = 0u;
    std::vector<SpringChainSetting> springChains_{};
    std::vector<SpringChainSetting> runtimeSpringChains_{};
    uint64_t springBoneResetRevision_ = 0u;
};

} // namespace HIKARI

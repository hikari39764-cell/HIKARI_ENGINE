#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Assets/HIKARI_AssetDatabase.h"
#include "Core/HIKARI_AssetGuid.h"
#include "RenderContracts/Asset/HIKARI_AssetRegistry.h"
#include "RenderContracts/Asset/HIKARI_AssetTypes.h"
#include "Render3D/Core/HIKARI_Camera3D.h"
#include "Assets/Models/HIKARI_ModelManager.h"
#include "Render3D/Core/HIKARI_RenderView.h"
#include "Render3D/Debug/HIKARI_DebugCameraController3D.h"
#include "Render3D/Lighting/HIKARI_SceneEnvironment.h"
#include "Render3D/Lighting/HIKARI_SkyManager.h"
#include "Scene/Binding/HIKARI_RuntimeBindingStore.h"
#include "Scene/Camera/HIKARI_ViewpointCamera.h"
#include "Scene/Debug/HIKARI_ComponentGizmoRenderer.h"
#include "Scene/Debug/HIKARI_ViewportDebugState.h"
#include "Scene/Environment/HIKARI_EnvironmentRuntime.h"
#include "Scene/Features/HIKARI_RuntimeFeatureCatalog.h"
#include "Scene/HIKARI_CameraDirector.h"
#include "Scene/Sequencer/Runtime/HIKARI_SequencePlaybackTypes.h"
#include "Scene/HIKARI_ComponentRegistry.h"
#include "Scene/HIKARI_ComponentSystemPolicy.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneRenderHook.h"
#include "Runtime/SceneSession/HIKARI_IScene.h"
#include "Scene/HIKARI_SceneDocument.h"
#include "Scene/HIKARI_SceneRuntimeBuilder.h"
#include "Scene/HIKARI_SystemScheduler.h"
#include "Scene/HIKARI_SystemTypeRegistry.h"
#include "Scene/HIKARI_World.h"
#include "Scene/Features/HIKARI_RuntimeExtension.h"
#include "Scene/Sequencer/Runtime/HIKARI_SequencePlaybackService.h"

namespace HIKARI {

class DocumentSceneAssetBindings;
struct DocumentSceneState;
namespace INPUT {
class InputService;
}
namespace RENDERSTYLE {
class RenderStyleAssetStore;
}

struct MaterialAssetData;
struct PbrMaterialAssetData;

struct InstalledModuleStatus;

class DocumentSceneBase : public IScene {
public:
    explicit DocumentSceneBase(std::string sceneId);
    ~DocumentSceneBase() override;

    void OnEnter() override;
    void OnExit() override;
    void Update(float dt) override;
    void Render() override;

    const std::string& GetSceneId() const override;
    const std::string& GetScenePath() const;
    const std::string& GetSceneLoadError() const noexcept;
    uint64_t GetSceneDocumentRevision() const noexcept;

    World& GetWorld();
    const World& GetWorld() const;

    SceneDocument& GetSceneDocument();
    const SceneDocument& GetSceneDocument() const;

    // このフレームの描画入力（環境プロファイル + 時刻・天気）。シーン文書の環境は参照だけを持つ。
    SceneEnvironment& GetSceneEnvironment();
    const SceneEnvironment& GetSceneEnvironment() const;
    // 主ビューが今使っている露出の EV100（補正込み）。自動露出は直近の測光の結果、手動は設定から。
    float GetCurrentExposureEv100() const;
    ENVIRONMENT::EnvironmentRuntime& GetEnvironmentRuntime() noexcept;
    // 編集中の時刻の流れ（実時間 1 秒あたりの秒数）。天気の遷移・風・雲は編集中も常に実時間で進む。
    void SetEnvironmentPreviewTimeScale(double timeScale) noexcept;
    ENVIRONMENT::EnvironmentAssetStore& GetEnvironmentAssets() noexcept;
    RENDERSTYLE::RenderStyleAssetStore& GetRenderStyleAssets() noexcept;
    // シーンの依存（空の資産は解決済みの環境プロファイルから）。
    SceneDependencySet CollectRuntimeDependencies() const;
    AssetDatabase& GetAssetDatabase();
    const AssetDatabase& GetAssetDatabase() const;
    AssetRegistry& GetAssetRegistry();
    const AssetRegistry& GetAssetRegistry() const;
    BINDING::RuntimeBindingStore& GetRuntimeBindingStore() noexcept;
    const BINDING::RuntimeBindingStore& GetRuntimeBindingStore() const noexcept;
    bool ReloadRuntimeBindingCatalog(std::string& outMessage);
    ModelManager& GetModelManager();
    SkyManager& GetSkyManager();
    ComponentRegistry& GetComponentRegistry();
    const ComponentSystemPolicy& GetComponentSystemPolicy() const noexcept;
    const SystemTypeRegistry& GetSystemTypeRegistry() const noexcept;
    const SystemScheduler& GetSystemScheduler() const noexcept;
    const RuntimeFeatureCatalog& GetRuntimeFeatureCatalog() const noexcept;
    bool AddBorrowedRuntimeExtension(IRuntimeExtension& extension);
    // 項目に入れたモジュールの読み込み結果（持ち主は起動側）と、そのモジュールが登録した Feature。
    void SetInstalledModules(const std::vector<InstalledModuleStatus>* modules) noexcept;
    std::span<const InstalledModuleStatus> GetInstalledModules() const noexcept;
    std::vector<std::string> GetRuntimeExtensionFeatures(std::string_view extensionId) const;
    bool IsRuntimeFeatureActive(std::string_view featureId) const noexcept;
    std::vector<SceneSystemData> CreateProjectDefaultSceneSystems() const;
    bool ReloadRuntimeFeaturesFromProjectSettings();
    // 項目モジュールの DLL を差し替える前に、DLL の code を指す物を全部外す：会話を止め、システムと物体（項目の部品は
    // DLL が確保した物）を壊し、部品・システム・Mass・結び付け・Feature の登記を空にする。Play 中は断る。
    // 文書はそのまま（部品の編集した値は文書が持つ）。差し替えた後に ReloadRuntimeFeaturesFromProjectSettings で作り直す。
    bool ReleaseRuntimeForModuleReload();
    SceneRuntimeBuilder& GetRuntimeBuilder();
    const SceneRuntimeBuilder& GetRuntimeBuilder() const;

    Camera3D& GetCamera();
    const Camera3D& GetCamera() const;
    CameraDirector& GetCameraDirector();
    const CameraDirector& GetCameraDirector() const;
    const RENDER3D::ResolvedCameraFrame& GetResolvedCameraFrame() const;
    DebugCameraController3D& GetDebugCamera();
    // 主ビューへ渡す相机だけを指定機位に置き換える（play.run の指定機位）。ゲームの相机・場面の相机・監听・ゲームへ渡す主ビューの
    // 快照・流体の観測者は変えない。Play の間だけ受け付け、nullopt でゲームの相机に戻す。revision は呼び出し側が変更のたびに増やす。
    void SetViewCameraOverride(std::optional<CAMERA::ViewCameraOverride> value);

    bool& GetEnvironmentLightingEnabled();
    bool ReloadAssets();
    bool ReloadSceneDocument();
    bool RebuildRuntimeWorld(bool reconfigureWorldServices = false, bool assetSnapshotAlreadyRefreshed = false,
                             bool* outOldWorldDetached = nullptr);
    // document のオブジェクトの追加・削除・変更を runtime world へ差分反映する（変更分は作り直す）。
    // Play 中、未構築の World、資産記述子の再読込や新しいシステムの導入が必要な場合は
    // RebuildRuntimeWorld で全体を作り直す。changes は反映済みの document に対する差分であること。
    bool ApplyRuntimeObjectChanges(const SceneObjectChanges& changes);
    bool ApplySystemRuntimeChanges();
    bool ApplyCameraRuntimeChanges();
    bool SetGameDefaultCamera(SceneObjectId cameraObjectId);
    void ClearGameDefaultCamera();
    bool BeginEditorCameraPreview(SceneObjectId cameraObjectId, const CameraBlendDesc& blend = {},
                                  bool forceRestart = false);
    void EndEditorCameraPreview();
    bool IsEditorCameraPreviewActive() const;
    SceneObjectId GetEditorCameraPreviewObjectId() const;
    bool TryResolveCameraObjectView(SceneObjectId cameraObjectId, float aspect, Camera3D& outCamera) const;
    bool ApplyCameraObjectPose(SceneObjectId cameraObjectId, const MATH::Vec3& position, const MATH::Quat& rotation,
                               bool markDirty = true);
    bool SnapCameraObjectToEditorView(SceneObjectId cameraObjectId);
    // sourceAsset は編集中の演出の資産（ゲームのプロジェクトがプレビュー中の演出を見分ける）。
    bool PreviewSequence(const CinematicSequence& sequence, const AssetGuid& sourceAsset,
                         const SEQUENCER::SequenceBindingContext& bindings,
                         const SEQUENCER::SequenceEvaluationContext& context, bool contentChanged);
    void EndSequencePreview();
    // 入口は新しい実行 World の Scene entry として一度だけ配送する。作者文書へは保存しない。
    bool BeginRuntimePlay(std::string_view spawnPointId = {}, uint64_t entryUserData = 0);
    bool EndRuntimePlay();
    bool IsRuntimePlayActive() const;
    // rescanAssets が false（Play 中・書き出したゲームの場面の切り替え）なら資産の全走査をせず、今の資産の一覧で開く。
    // 新しい場面が要る資産の記述が無い・古い時だけ世界の作り直しが読み直す。Database が知らない場面は全走査してから開く。
    bool OpenSceneAssetNow(const AssetGuid& sceneGuid, bool rescanAssets = true);
    bool OpenStartupSceneAsset();
    bool CreateTransientEmptySceneDocument();
    bool HasUnsavedSceneChanges() const;
    void SetUnsavedSceneChanges(bool dirty);
    bool ApplyDocumentEnvironmentRuntimeChanges();
    bool RefreshLightingRuntime();
    // 環境の実行時状態を文書の参照と初期状態から作り直す。
    void ResetEnvironmentRuntime();
    // 環境プロファイル（編集中の下書きを含む）を引き直す。時刻と天気の進行は保ち、空の資源が変わった時だけ読み直す。
    bool RefreshEnvironmentProfile();
    bool RefreshTextureRuntimeByPath(const std::string& path);
    bool ReloadModelAssetRuntime(const AssetGuid& modelId);
    int RebindModelComponents();
    int RebuildMaterialOverrides();
    int RebuildMaterialOverridesForMaterial(const AssetGuid& materialGuid);
    int ApplyRuntimeMaterialOverridePreview(const AssetGuid& materialGuid, const MaterialAssetData& data);
    int ApplyRuntimeMaterialOverridePreview(const AssetGuid& materialGuid, const PbrMaterialAssetData& data);
    // 材質工作区の熱プレビュー：この模型の材質槽（材質セットに従い、場面の個別の上書きが無い所）へ編集中の材質を当てる。
    // 保存済みへ戻すのは RebuildMaterialOverrides。
    int ApplyRuntimeModelSlotMaterialPreview(const AssetGuid& modelGuid, const AssetGuid& materialSetGuid,
                                             uint32_t materialIndex, const MaterialAssetData& data);
    // この材質を実際に描いている物体（材質セットと場面の個別の上書きを解いた結果）。
    std::vector<SceneObjectId> FindMaterialUsers(const AssetGuid& materialGuid);
    // この模型の材質槽を材質セットから描いている物体。materialIndex が UINT32_MAX なら槽を問わない。
    std::vector<SceneObjectId> FindModelMaterialSlotUsers(const AssetGuid& modelGuid, const AssetGuid& materialSetGuid,
                                                          uint32_t materialIndex);
    // 通常描画の前に呼ぶ差し込み口。nullptr で外す（持ち主は挿した側で、場面より先に外す）。
    void SetRenderHook(IDocumentSceneRenderHook* hook) noexcept;
    // 描画資産の文脈を整えてから、システムの PreRender を一度走らせる（通常の描画と、場面を組み直す側が使う）。
    void RunSystemsPreRender();
    bool SaveCurrentSceneDocument();
    bool SaveCurrentSceneDocumentAs(const AssetGuid& sceneGuid);
    const AssetGuid& GetCurrentSceneAssetGuid() const;
    std::string GetCurrentSceneDisplayName() const;

    ComponentGizmoRegistry& GetComponentGizmoRegistry() noexcept;
    const ComponentGizmoRegistry& GetComponentGizmoRegistry() const noexcept;
    void SetComponentGizmoState(const ComponentGizmoState& state);
    void SetViewportOverlayState(const ViewportOverlayState& state);
    void SetViewportPerformanceState(const ViewportPerformanceState& state);
    void SetViewportDebugViewState(const ViewportDebugViewState& state);
    void SetSelectedGizmoObjectId(SceneObjectId id);

protected:
    bool RegisterRuntimeFeatures();
    bool BuildSystemScheduleFromDocument();
    bool ConfigureRuntimeWorldServices();

    virtual bool UseDebugCamera() const;
    virtual bool DrawDebugHelpers() const;
    virtual bool UseEnvironmentLighting() const;
    bool HasRuntimeSceneCameraDriver() const;

private:
    friend class DocumentSceneAssetBindings;
    // contentPath を渡すと、資産の文件の代わりにその文件の内容で開く（身元は sceneGuid の資産のまま）。
    // assetsJustReloaded は直前に資産を読み直したか。false なら、場面が要る記述が無い・古い時に世界の作り直しが読み直す。
    bool OpenSceneAssetWithCurrentAssets(const AssetGuid& sceneGuid, const std::filesystem::path& contentPath = {},
                                         bool assetsJustReloaded = true);
    bool OpenStartupSceneAssetWithCurrentAssets();
    // 場面が持つ開発コマンド（freecam・teleport・reload）を実行時コマンド表へ登録する。
    void RegisterSceneDebugCommands(INPUT::InputService& input);
    // 自由視点が有効なら、解決したゲームの相机の位置と向きをその視点にする。editorViewport は編集器の視口に描く時。
    void ApplyDebugFreeCamera(float unscaledDt, const INPUT::InputService& input, bool editorViewport);
    std::unique_ptr<DocumentSceneState> state_;
};

} // namespace HIKARI

#pragma once

#include <json.hpp>
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Assets/Material/Compiler/HIKARI_StandardPbrProgramSource.h"
#include "Core/HIKARI_AssetGuid.h"
#include "RenderContracts/Model/HIKARI_ModelAssetTypes.h"
#include "Editor/Commands/HIKARI_EditorCommandRouter.h"
#include "Editor/Gizmos/HIKARI_EditorTransformGizmo.h"
#include "Editor/NodeGraph/HIKARI_NodeGraphCanvas.h"
#include "Editor/Preview/HIKARI_ModelPreviewScene.h"
#include "Editor/Preview/HIKARI_ToolPreviewCameraStateStore.h"
#include "Editor/Views/Director/HIKARI_EditorDirectorCameraController.h"
#include "Editor/Views/HIKARI_EditorViewInputRouter.h"
#include "Editor/Workspaces/HIKARI_EditorWorkspace.h"
#include "Editor/Workspaces/ModelMaterial/HIKARI_ModelMaterialGraphMeasurement.h"
#include "Editor/Workspaces/ModelMaterial/HIKARI_ModelMaterialWorkspaceDocument.h"
#include "Render3D/Lighting/HIKARI_LightingProviderContract.h"
#include "Render3D/Debug/HIKARI_DebugCameraController3D.h"
#include "Render3D/Lighting/HIKARI_SceneEnvironment.h"
#include "Render3D/Material/Program/HIKARI_MaterialProgramRegistry.h"
#include "Scene/HIKARI_SceneObjectId.h"
#include "Core/Numeric/HIKARI_NonZero.h"

namespace HIKARI {
class AssetDatabase;
class AssetRegistry;
class DocumentSceneBase;
class Material;
} // namespace HIKARI

namespace HIKARI::ASSETS::MATERIAL {
enum class MaterialRampPresetId : uint8_t;
}

namespace HIKARI::EDITOR {

class EditorWorkspaceHost;
class EditorOperationRegistry;

enum class ModelMaterialBindingSource : uint8_t {
    ImportedFallback,
    AuthoredOverride,
    OverrideUnavailable,
};

struct ModelMaterialSlotView {
    uint32_t materialIndex = 0u;
    MaterialSlotId slotId{};
    std::string displayName{};
    uint32_t surfaceCount = 0u;
    AssetGuid overrideMaterialGuid{};
    ModelMaterialBindingSource source = ModelMaterialBindingSource::ImportedFallback;
    std::string diagnostic{};
};

enum class ModelMaterialBindingCommandType : uint8_t {
    BindMaterialAsset,
    RestoreImportedFallback,
};

// UI gesture から workspace history と独立 binding asset へ接続する
// stable-slot command。Imported HMODEL は read-only のまま保持する。
struct ModelMaterialBindingCommand {
    ModelMaterialBindingCommandType type = ModelMaterialBindingCommandType::BindMaterialAsset;
    MaterialSlotId slotId{};
    uint32_t materialIndexHint = 0u;
    AssetGuid materialAssetGuid{};
};

struct ModelMaterialBindingCommandResult {
    bool accepted = false;
    bool changed = false;
    AssetGuid beforeMaterialGuid{};
    AssetGuid afterMaterialGuid{};
    std::string message{};
};

struct ModelMaterialWorkspaceStats {
    uint32_t nodeCount = 0u;
    uint32_t meshCount = 0u;
    uint32_t surfaceCount = 0u;
    uint32_t materialSlotCount = 0u;
    uint32_t invalidSlotIdCount = 0u;
    uint32_t invalidSurfaceMaterialCount = 0u;
    uint64_t vertexCount = 0u;
    uint64_t triangleCount = 0u;
};

struct AiMaterialGraphEditRequest {
    // add_node | remove_node | connect | disconnect | set_node
    std::string operation{};
    // Stable node type name for add_node (for example "node.additive").
    std::string nodeType{};
    // Optional display name for add_node, or node id/name for remove_node.
    std::string name{};
    float positionX = 0.0f;
    float positionY = 0.0f;
    // "manual" keeps the supplied position; anything else auto-lays out.
    bool manualPosition = false;
    std::string sourceNode{};
    std::string sourcePin{};
    std::string targetNode{};
    std::string targetPin{};
    // Optional edge id for disconnect.
    std::string edgeId{};
    // Optional typed value for add_node/set_node.
    std::string valueType{};
    float valueX = 0.0f;
    float valueY = 0.0f;
    float valueZ = 0.0f;
    float valueW = 0.0f;
    bool valueSet = false;
    // set_node: value | valueType | displayName | resource | texture
    std::string property{};
    // set_node: resource id for TextureSample nodes.
    std::string resource{};
    // set_node texture: optional resource semantic (Occlusion, Mask, ...); empty keeps the current one.
    std::string semantic{};
    // Stable external/runtime reference used by source nodes such as Variable.
    std::string referenceId{};
    // set_node: string-valued property (displayName).
    std::string stringValue{};
};

// Unified node creation request shared by the human palette, AI actions and
// the operation registry. FunctionCall nodes require a real function asset
// GUID, which only the human Material Functions menu can supply.
struct MaterialGraphNodeCreateRequest {
    std::string nodeType{};
    std::string displayName{};
    // 新しい節の入力へ繋ぐ元（その節の右に、出力引脚と同じ高さで置く）。
    std::string connectSourceNodeId{}, connectSourcePin{};
    // 新しい節の出力を繋ぐ先（その節の左に、入力引脚と同じ高さで置く）。
    std::string connectTargetNodeId{}, connectTargetPin{};
    MATH::Vec2 position{};
    bool manualPosition = false;
    // manualPosition の位置が他の節と重なるなら、重ならない所まで下げる（画布の真ん中へ足す時）。
    bool avoidOverlap = false;
    std::string valueType{};
    bool valueSet = false;
    float valueX = 0.0f;
    float valueY = 0.0f;
    float valueZ = 0.0f;
    float valueW = 0.0f;
    std::string parameterIdHint{};
    std::string parameterIdPrefix{};
    std::string parameterDisplayName{};
    std::string referenceId{};
    AssetGuid functionAssetGuid{};
    std::vector<MaterialGraphParameterData> functionInputs{};
    std::vector<MaterialGraphParameterData> functionOutputs{};
    bool allowFunctionCall = false;
};

struct ModelMaterialWorkspaceResult {
    bool exitToSceneRequested = false;
    std::string statusMessage{};
};

// 節の自動整列の範囲：全体、選択だけ、重なっている節だけ。
enum class MaterialGraphLayoutScope : uint8_t {
    All,
    Selection,
    Overlapping,
};

class ModelMaterialWorkspaceController {
public:
    void ApplyWorkspaceActivation(DocumentSceneBase& scene, const EditorWorkspaceActivation& activation,
                                  EditorWorkspaceHost& workspaceHost);

    void SetOperationRegistry(const EditorOperationRegistry* registry) noexcept;

    void DrawDockSpace(bool resetDefaultDockLayout) const;
    ModelMaterialWorkspaceResult Draw(DocumentSceneBase& scene, EditorWorkspaceHost& workspaceHost,
                                      EditorCommandRouter& commandRouter);
    void BindWorkspaceCommands(EditorCommandRouter& commandRouter, DocumentSceneBase& scene);

    bool CanUndo() const noexcept;
    bool CanRedo() const noexcept;
    bool Undo(DocumentSceneBase& scene, std::string& outMessage);
    bool Redo(DocumentSceneBase& scene, std::string& outMessage);
    // 未保存の修改（材質・結び付け・A/B 預覧）を全部保存する。開き直しが確かめる未保存と同じものを見る。
    bool SaveMaterialDocument(DocumentSceneBase& scene, std::string& outMessage);
    bool EditMaterialParameter(DocumentSceneBase& scene, const std::string& parameterId, const MaterialValueData& value,
                               std::string& outMessage, std::string& outCode);
    bool ApplyAiMaterialGraphEdit(DocumentSceneBase& scene, const AiMaterialGraphEditRequest& request,
                                  std::string& outMessage, std::vector<std::string>& outDetails, std::string& outCode);
    bool AddMaterialGraphNode(DocumentSceneBase& scene, const MaterialGraphNodeCreateRequest& request,
                              std::string& outMessage, std::vector<std::string>& outDetails, std::string& outCode);
    bool DuplicateSelectedGraphNodes(DocumentSceneBase& scene, std::string& outMessage);
    bool DeleteSelectedGraphNodes(DocumentSceneBase& scene, std::string& outMessage);
    bool DeleteSelectedGraphEdge(DocumentSceneBase& scene, std::string& outMessage);
    bool CreateGraphGroupFromSelection(DocumentSceneBase& scene, std::string& outMessage);
    bool UngroupSelectedGraphNodes(DocumentSceneBase& scene, std::string& outMessage);
    bool InsertMaterialModule(DocumentSceneBase& scene, std::string_view id, MATH::Vec2 position, std::string& message);
    bool ExtractSelectedMaterialFunction(DocumentSceneBase& scene, std::string_view name, std::string& message);
    bool PasteMaterialGraphFragment(MaterialAssetData& source, MaterialGraphData& graph,
                                    const MaterialGraphData& fragment, MATH::Vec2 offset, bool arrange,
                                    std::string label);
    bool ArrangeSelectedGraphNodes(DocumentSceneBase& scene, std::string& outMessage);
    // 選んだ節を揃える／等間隔にする（一つの取り消し単位）。
    bool AlignSelectedGraphNodes(NodeGraphAlign mode, std::string& outMessage);
    bool DistributeSelectedGraphNodes(NodeGraphDistribute mode, std::string& outMessage);
    void FrameMaterialGraph(bool selection, const MATH::Vec2& viewportSize) noexcept;
    void FramePreviewCamera() noexcept;
    void SetSelectedGraphNodesCollapsed(bool collapsed) noexcept;
    void SetAllGraphNodesCollapsed(bool collapsed) noexcept;
    bool HasMaterialDocument() const noexcept;
    const AssetGuid& GetDocumentAssetGuid() const noexcept { return authoringDocument_.GetMaterialAssetGuid(); }
    bool PrepareBackgroundPreview(DocumentSceneBase& scene, EditorWorkspaceHost& views, uint32_t width, uint32_t height,
                                  std::string& message);
    void ClosePreviewRequest(EditorWorkspaceHost& workspaceHost) const;
    bool HasUnsavedMaterialChanges() const noexcept;
    bool IsGraphNodeSelected(const std::string& id) const;
    void SetGraphNodeSelection(const std::string& id, bool additive);
    void ClearGraphNodeSelection();
    bool CopySelectedGraphNodes(MaterialAssetData& source, MaterialGraphData& graph);
    bool PasteGraphNodes(DocumentSceneBase& scene, MaterialAssetData& source, MaterialGraphData& graph,
                         const MATH::Vec2& offset);
    bool DuplicateSelectedGraphNodes(DocumentSceneBase& scene, MaterialAssetData& source, MaterialGraphData& graph);

    bool CreateGraphGroupFromSelection(MaterialAssetData& source, MaterialGraphData& graph);
    bool UngroupSelectedGraphNodes(MaterialAssetData& source, MaterialGraphData& graph);
    bool QueryAiMaterialGraph(DocumentSceneBase& scene, const std::string& nameFilter, std::string& outMessage,
                              std::vector<std::string>& outDetails, std::string& outCode);
    bool LayoutMaterialGraph(DocumentSceneBase& scene, std::string& outMessage, std::string& outCode,
                             MaterialGraphLayoutScope scope = MaterialGraphLayoutScope::All);
    void AppendAiCompileDiagnostics(std::vector<std::string>& outDetails) const;
    // 文書の状態。シェル、AI の文脈、バックグラウンドのセッションで共有する。
    // 表示中の文書があるか。DescribeDocumentState の open と同じ判定。
    bool IsDocumentOpen() const noexcept;
    nlohmann::json DescribeDocumentState() const;

    ModelMaterialBindingCommandResult ExecuteBindingCommand(const ModelMaterialBindingCommand& command,
                                                            const AssetDatabase& assetDatabase,
                                                            const AssetRegistry& assetRegistry);

    bool IsEditingModel() const noexcept;
    bool HasPendingTransition() const noexcept;
    // 未保存の修改がある時に別の文書を開く扱い。人の UI は確認を出して待つ（AskUser）。編集器の操作（AI・脚本）は
    // 答える人がいないので、先に全部保存してから開く（SaveFirst）。人の確認が既に出ている間は SaveFirst も開かない。
    enum class UnsavedChangesPolicy : uint8_t { AskUser, SaveFirst };
    bool OpenModel(DocumentSceneBase& scene, const AssetGuid& guid, std::string& outMessage,
                   UnsavedChangesPolicy policy = UnsavedChangesPolicy::AskUser);
    bool OpenMaterialAsset(DocumentSceneBase& scene, const AssetGuid& guid, std::string& outMessage,
                           UnsavedChangesPolicy policy = UnsavedChangesPolicy::AskUser);
    // 今開いている文書（操作の回执に書く。材質は項目の中の路径、模型は GUID）。
    std::string DescribeOpenDocument() const;
    const AssetGuid& GetModelGuid() const noexcept;
    const std::vector<ModelMaterialSlotView>& GetSlotViews() const noexcept;
    const ModelMaterialSlotView* GetSelectedSlot() const noexcept;
    const ModelMaterialWorkspaceStats& GetStats() const noexcept;

    enum class PreviewDebugMode : uint8_t {
        Lit,
        Neutral,
        Clay,
        Unlit,
    };

    enum class PreviewEnvironmentMode : uint8_t {
        RuntimeMatch,
        SceneMatch,
        StudioInspect,
    };

    enum class AuthoringMode : uint8_t {
        ModelMaterials,
        MaterialAsset,
    };

    // 預覧の見方。Scene は主場面の完全な描画管線で、この材質を使う物体を環視する。Studio は隔離した簡化預覧。
    enum class PreviewViewMode : uint8_t {
        Scene,
        Studio,
    };

private:
    struct ScenePreviewTarget {
        SceneObjectId id{};
        std::string label{};
    };

    // 場面中で見る時の環視相机（場面の編集相机を動かす。工作区を出ると場面側が元の視点へ戻す）。
    struct ScenePreviewOrbit {
        MATH::Vec3 center{};
        float radius = 1.0f;
        float yaw = 0.0f;
        float pitch = -0.35f;
        float distance = 5.0f;
        bool valid = false;
    };

    struct SlotState {
        ModelMaterialSlotView view{};
        std::shared_ptr<Material> previewMaterial{};
    };

    struct AssetChoice {
        AssetGuid guid{};
        std::string label{};
        std::filesystem::path sourcePath{};
        bool ready = false;
        bool textureAsset = false;
        MaterialAssetKind materialKind = MaterialAssetKind::Material;
        std::vector<MaterialGraphParameterData> functionInputs{};
        std::vector<MaterialGraphParameterData> functionOutputs{};
        AssetGuid ownerModelGuid{};
        std::optional<MaterialRampData> rampPreview{};
    };

    using GraphClipboard = MaterialGraphData;

    struct PreviewLightViewportInteraction {
        bool glyphHovered = false;
        bool gizmoInteracting = false;
    };

    enum class PendingTransitionKind : uint8_t {
        None,
        SwitchAuthoringMode,
        OpenModel,
        OpenMaterial,
        SelectMaterialSlot,
        CreateMaterial,
        CreateAuxiliaryMaterial,
        OpenMaterialSet,
        CreateMaterialSet,
    };

    struct PendingTransition {
        PendingTransitionKind kind = PendingTransitionKind::None;
        AuthoringMode mode = AuthoringMode::ModelMaterials;
        AssetGuid assetGuid{};
        uint32_t materialIndex = 0u;
        MaterialTemplateId templateId = MaterialTemplateId::StandardPbr;
        MaterialAssetKind materialKind = MaterialAssetKind::Material;
        bool instance = false;
    };

    void RefreshAuthoringIdCounter();
    bool SwitchAuthoringMode(DocumentSceneBase& scene, AuthoringMode mode, std::string& outMessage);
    bool EnsureMaterialSpherePreview(DocumentSceneBase& scene, std::string& outMessage);
    bool IsPreviewReady() const noexcept;
    ModelPreviewScene& GetActivePreviewScene() noexcept;
    const ModelPreviewScene& GetActivePreviewScene() const noexcept;
    bool SelectSlotForEditing(DocumentSceneBase& scene, uint32_t materialIndex, std::string& outMessage);
    bool OpenImportedMaterialDraft(DocumentSceneBase& scene, uint32_t materialIndex, std::string& outMessage);
    bool RestoreSelectedImportedMaterial(DocumentSceneBase& scene, std::string& outMessage);
    void RefreshSelectedSlotPresentation();
    void SaveActiveCameraState();
    void FitPreviewCamera();
    void FocusSelectedSlot();
    void ResetPreviewCamera();
    // Preview-only lighting and environment edits own a revision separate from
    // the camera receipt consumed by the interactive-view request.
    void MarkPreviewLightingChanged() noexcept { NUMERIC::AdvanceNonZero(previewContentRevision_); }
    void ResetPreviewKeyLight();
    void InitializePreviewLighting();
    void AddPreviewLight();
    // Studio 環境のプロファイルからこのフレームの光源（固定の太陽）を作り直す。
    void RebuildPreviewEnvironment();
    void DeleteSelectedPreviewLight();
    void EnsureBuiltInRampPresets(DocumentSceneBase& scene);
    bool BindBuiltInRampPresets(MaterialAssetData& source) const;
    void RebuildSlotState(const AssetDatabase& assetDatabase, const AssetRegistry& assetRegistry);
    std::shared_ptr<Material> BuildPreviewMaterial(const AssetGuid& materialGuid, const AssetDatabase& assetDatabase,
                                                   const AssetRegistry& assetRegistry, std::string& outMessage);
    bool RebuildPreviewOverride(SlotState& slot, const AssetDatabase& assetDatabase, const AssetRegistry& assetRegistry,
                                std::string& outMessage);
    static bool IsRenderableMaterialAsset(MaterialAssetKind kind) noexcept;
    bool RebuildAuthoredPreview(AssetDatabase& assetDatabase, const AssetRegistry& assetRegistry,
                                std::string& outMessage);
    bool RefreshMaterialPreviews(DocumentSceneBase& scene, std::string& outMessage);
    bool FlushMaterialPreview(DocumentSceneBase& scene, std::string& outMessage);
    bool LoadOrCreateBindings(DocumentSceneBase& scene, std::string& outMessage);
    bool OpenMaterialSet(DocumentSceneBase& scene, const AssetGuid& guid, std::string& outMessage);
    bool CreateMaterialSet(DocumentSceneBase& scene, std::string& outMessage);
    bool CreateMaterial(DocumentSceneBase& scene, MaterialTemplateId templateId, bool instance,
                        std::string& outMessage);
    bool CreateAndBindRenderableMaterial(DocumentSceneBase& scene, MaterialAssetData source, std::string& outMessage);
    bool CreateAuxiliaryMaterialAsset(DocumentSceneBase& scene, MaterialAssetKind kind, std::string& outMessage);
    bool SaveMaterial(DocumentSceneBase& scene, bool saveAs, std::string& outMessage);
    bool SaveBindings(DocumentSceneBase& scene, bool saveAs, std::string& outMessage);
    void TrackMaterialItem(MaterialAssetData before, std::string label, bool changed);
    bool DrawGraphParameter(MaterialAssetData& source, MaterialGraphData& graph, const MaterialGraphNodeData* node,
                            std::string_view id, const char* label, float width, std::string_view pin = {},
                            const MaterialValueData* fallback = nullptr);
    bool ApplyHistoryProjection(ModelMaterialWorkspaceDocument::ChangedDomain domain, DocumentSceneBase& scene,
                                std::string& outMessage);
    SlotState* FindSlot(MaterialSlotId slotId) noexcept;
    const SlotState* FindSlot(MaterialSlotId slotId) const noexcept;
    SlotState* FindSlotByMaterialIndex(uint32_t materialIndex) noexcept;
    const SlotState* FindSlotByMaterialIndex(uint32_t materialIndex) const noexcept;
    void RefreshAssetChoices(const AssetDatabase& assetDatabase);
    const AssetChoice* FindMaterialChoice(const AssetGuid& guid) const noexcept;
    void UpdatePublicSlotViews();

    void DrawPreviewWindow(DocumentSceneBase& scene, EditorWorkspaceHost& workspaceHost,
                           ModelMaterialWorkspaceResult& result, EditorCommandRouter& commandRouter);
    void DrawPreviewToolbar(DocumentSceneBase& scene, ModelMaterialWorkspaceResult& result,
                            EditorCommandRouter& commandRouter);
    // 「場面中で見る」：目標の選択（工具栏）と、主場面の描画を表示して環視する画布。
    void DrawScenePreviewTargetControls(DocumentSceneBase& scene);
    void DrawScenePreviewCanvas(DocumentSceneBase& scene, EditorCommandRouter& commandRouter);
    // 開いた文書が変わったら目標を集め直し、既定の見方（使う物体があれば場面、無ければ工作室）を決める。
    void UpdateScenePreviewTargets(DocumentSceneBase& scene);
    void SelectScenePreviewTarget(DocumentSceneBase& scene, SceneObjectId id);
    void FrameScenePreviewTarget(DocumentSceneBase& scene, float aspect);
    void ApplyScenePreviewCamera(DocumentSceneBase& scene) const;
    // 編集中の材質を場面へ熱プレビューする。保存済みの内容に戻ったら（撤销・放弃）場面を保存済みの束縛から作り直す。
    void UpdateSceneHotPreview(DocumentSceneBase& scene, std::string& outMessage);
    // 場面へ当てた熱プレビューを外し、保存済みの束縛から作り直す（工作区を出る時）。
    void RestoreSceneHotPreview(DocumentSceneBase& scene);
    void DrawPreviewCameraControls();
    void DrawPreviewEnvironmentControls();
    void DrawPreviewLightingPanel();
    void DrawOutlineThicknessPresets(MaterialAssetData& source, MaterialGraphData& graph);
    void DrawMaterialParameterControls(MaterialAssetData& source, const MaterialGraphData& graph,
                                       const MaterialAssetData* parent = nullptr);
    void SubmitPreviewRequests(EditorWorkspaceHost& workspaceHost, const ModelPreviewScene& activePreview,
                               bool canvasVisible);
    void DrawModelAndSlotsWindow(DocumentSceneBase& scene);
    void DrawMaterialWindow(DocumentSceneBase& scene);
    void DrawPreviewLightingProperties();
    PreviewLightViewportInteraction DrawPreviewLightViewportInteraction(float originX, float originY, float width,
                                                                        float height);
    void DrawInstanceWindow(DocumentSceneBase& scene);
    void DrawGraphWindow(DocumentSceneBase& scene);
    void DrawMaterialGraphNodePalette(DocumentSceneBase& scene, MaterialAssetData& source, MaterialGraphData& graph,
                                      MATH::Vec2 position, bool avoidOverlap = false);
    bool DrawMaterialGraphToolbar(DocumentSceneBase& scene, MaterialAssetData& source, MaterialGraphData& graph,
                                  bool& requestFrameAll, bool& requestFocusSelection, bool& requestDeleteNode,
                                  bool& requestDeleteEdge);
    void FinishMaterialGraphCanvasInteraction(DocumentSceneBase& scene, MaterialAssetData& source,
                                              MaterialGraphData& graph, std::string completedTargetNode,
                                              std::string completedTargetPin, bool linkReleased, bool mouseInsideCanvas,
                                              bool pointerOverNode, const std::string& hoveredNodeId,
                                              const std::string& hoveredEdgeId, MATH::Vec2 canvasOrigin,
                                              MATH::Vec2 pointer, bool contextMenuRequested, bool requestDeleteNode,
                                              bool requestDeleteEdge);
    // 選んだ節の置き場所を arrange が返した位置へ動かし、一つの取り消し単位にする。minimumCount 未満なら何もしない。
    bool EditSelectedGraphNodePositions(
        size_t minimumCount, const char* label,
        const std::function<std::vector<MATH::Vec2>(std::span<const NodeGraphItemBounds>)>& arrange,
        std::string& outMessage);
    // 画布の操作の途中経過（拖動・枠選択・視点移動）を捨てる。
    void ResetGraphInteraction() noexcept;
    // 開いた直後の重なりの案内（画布の上端）。押された操作は operationRegistry_ へ流す。
    void DrawGraphOverlapHint(const MATH::Vec2& origin, const MATH::Vec2& size);
    // 画布の真ん中（図の座標）。足す節の置き場所に使う。
    MATH::Vec2 GraphCanvasCenter() const noexcept;
    // 拖線中の強調表示用：この入力引脚へ今の拖線の元を繋げるか（拖線の間だけ結果を覚える）。
    bool CanConnectDraggedLink(const MaterialGraphData& graph, const std::string& nodeId, const std::string& pin);
    bool DrawMaterialGraphInspector(DocumentSceneBase& scene, MaterialAssetData& source, MaterialGraphData& graph);
    // x / y / width は画面の画素（節の拡縮 zoom を掛けた値）。clipHeight が正なら、その高さで部品を切る。
    // measurement があれば、描いた高さと引脚の行の位置を図の座標で返す（Authoring の節の枠に使う）。
    bool DrawMaterialGraphNodeInlineControls(DocumentSceneBase& scene, MaterialAssetData& source,
                                             MaterialGraphData& graph, MaterialGraphNodeData& node, float x, float y,
                                             float width, float zoom = 1.0f, float clipHeight = 0.0f,
                                             MATERIAL_GRAPH_UI::NodeInlineMeasurement* measurement = nullptr);
    bool DrawMaterialGraphVariableInlineControl(DocumentSceneBase& scene, MaterialAssetData& source,
                                                MaterialGraphNodeData& node);
    bool DrawMaterialGraphRampNodeInlineControls(DocumentSceneBase& scene, MaterialAssetData& source,
                                                 MaterialGraphData& graph, MaterialGraphNodeData& node, float width);
    bool DrawFaceRampNodeControl(DocumentSceneBase& scene, MaterialAssetData& source, MaterialGraphData& graph,
                                 float width);
    bool DrawEyeLightingNodeInlineControls(MaterialAssetData& source, MaterialGraphData& graph, float width);
    bool DrawCorneaHighlightNodeInlineControls(MaterialAssetData& source, MaterialGraphData& graph, float width);
    bool BeginInlineRampEdit(DocumentSceneBase& scene, const AssetGuid& rampGuid, std::string& outMessage);
    bool CreateRampPresetAndBind(DocumentSceneBase& scene, MaterialAssetData& source, MaterialGraphData& graph,
                                 MaterialGraphNodeData& node, ASSETS::MATERIAL::MaterialRampPresetId presetId,
                                 std::string& outMessage);
    void DrawInlineRampEditorPopup(DocumentSceneBase& scene);
    void DrawRampWindow(DocumentSceneBase& scene);
    void DrawDiagnosticsWindow(const DocumentSceneBase& scene);
    bool QueuePendingTransition(PendingTransition transition, std::string& outMessage);
    bool ExecutePendingTransition(DocumentSceneBase& scene);
    // 未保存の修改（材質・結び付け・A/B 預覧）。
    bool HasUnsavedChanges() const noexcept;
    // 未保存の修改を全部保存する（A/B 預覧は今の候補を残す）。確認の「保存して進む」と material.save が使う。
    bool SaveUnsavedChanges(DocumentSceneBase& scene, std::string& outMessage);
    // 開く前に未保存の修改を片付ける。AskUser は確認を出して false、SaveFirst は保存できれば true。
    bool ResolveUnsavedBeforeOpen(DocumentSceneBase& scene, PendingTransition transition,
                                  UnsavedChangesPolicy policy, std::string& outMessage);
    void DiscardForPendingTransition(DocumentSceneBase& scene);
    void DrawPendingTransitionModal(DocumentSceneBase& scene);

    AssetGuid modelGuid_{};
    AssetGuid candidateMaterialGuid_{};
    std::string modelDisplayName_{};
    ModelPreviewScene previewScene_{};
    ModelPreviewScene materialSphereScene_{};
    std::shared_ptr<Material> standalonePreviewMaterial_{};
    std::vector<SlotState> slots_{};
    std::vector<ModelMaterialSlotView> publicSlotViews_{};
    std::optional<uint32_t> selectedMaterialIndex_{};
    ModelMaterialWorkspaceStats stats_{};

    ModelMaterialWorkspaceDocument authoringDocument_{};
    std::vector<AssetChoice> modelChoices_{};
    std::vector<AssetChoice> materialChoices_{};
    std::vector<AssetChoice> materialSetChoices_{};
    std::vector<AssetChoice> textureChoices_{};
    uint64_t assetChoiceRevision_ = 0u;

    EditorDirectorCameraController cameraController_{};
    std::optional<Camera3D> materialWorkspaceEnterCamera_{};
    // 場面中で見る時は場面の編集相机の操作器も動かすので、入った時の姿勢を控えて出る時に戻す。
    std::optional<DebugCameraController3D> materialWorkspaceEnterDebugCamera_{};
    PreviewViewMode previewViewMode_ = PreviewViewMode::Studio;
    // 既定の見方を決めた文書（材質 guid か模型 guid）と、目標を集めた条件（文書 + 部位 + 場面と資産の版）。
    std::string scenePreviewDocumentKey_{};
    std::string scenePreviewTargetsKey_{};
    std::vector<ScenePreviewTarget> scenePreviewTargets_{};
    SceneObjectId scenePreviewTarget_{};
    ScenePreviewOrbit scenePreviewOrbit_{};
    bool scenePreviewFramePending_ = false;
    // 文書を開いた時点で使う物体が見つからず工作室にした（場面の読み込み待ちの間など）。利用者が見方を選ぶ前に
    // 物体が見つかれば場面中に切り替える。
    bool scenePreviewDefaultPending_ = false;
    // 場面へ熱プレビューを当てたまま（保存済みと違う内容）か。
    bool sceneHotPreviewActive_ = false;
    ToolPreviewCameraStateStore cameraStateStore_{};
    EditorViewInputRouter inputRouter_{};
    uint64_t cameraRevision_ = 1u;
    uint64_t previewContentRevision_ = 1u;
    bool cameraCutPending_ = true;
    bool previewRequestSubmitted_ = false;
    bool previewOutputReady_ = false;
    uint32_t previewOutputWidth_ = 0u;
    uint32_t previewOutputHeight_ = 0u;
    uint64_t previewOutputRevision_ = 0u;

    RENDER3D::MATERIAL::MaterialProgramRegistry materialProgramRegistry_{
        ASSETS::MATERIAL::MakeStandardPbrProgramSource()};
    // Studio 確認用の環境。プロファイルを編集し、描画には光源を解いた previewEnvironment_ を渡す。
    EnvironmentProfile previewProfile_{};
    SceneEnvironment previewEnvironment_{};
    RENDER3D::LIGHTING::SceneLightingSet previewLighting_{};
    PreviewDebugMode previewDebugMode_ = PreviewDebugMode::Lit;
    // 工作室の既定は場面の環境に合わせる（中性灯光の確認は選んだ時だけ）。
    PreviewEnvironmentMode previewEnvironmentMode_ = PreviewEnvironmentMode::SceneMatch;
    AuthoringMode authoringMode_ = AuthoringMode::ModelMaterials;
    bool previewLightingInitialized_ = false;
    bool previewSpatialAaEnabled_ = true;
    float previewCameraSpeedScale_ = 1.0f;
    float previewCameraBaseMoveSpeed_ = 0.0f;
    float previewCameraWheelStepScale_ = 1.0f;
    float previewCameraBaseWheelStep_ = 0.0f;
    float previewCameraFovYRad_ = 0.0f;
    bool previewLightingPanelOpen_ = false;
    bool previewCompareEnabled_ = false;
    std::optional<size_t> selectedPreviewLightIndex_{};
    EditorTransformGizmo previewLightGizmo_{};
    EditorTransformGizmoState previewLightGizmoState_{};
    bool previewLightRangeDragActive_ = false;
    uint64_t previewLightIdCounter_ = 1u;

    uint32_t materialActiveItem_ = 0;
    AssetGuid instanceParentCacheGuid_{};
    const MaterialAssetData* LoadInstanceParent(AssetDatabase& database, std::string& outMessage);
    std::optional<MaterialAssetData> instanceParentCache_{};
    uint64_t instanceParentCacheRevision_ = 0u;
    std::string selectedGraphNodeId_{};
    std::vector<std::string> selectedGraphNodeIds_{};
    std::string selectedGraphEdgeId_{};
    GraphClipboard graphClipboard_{};
    std::unordered_set<std::string> collapsedGraphNodeIds_{};
    bool graphFrameRequested_ = false;
    bool graphLinkCreatePending_ = false;
    bool graphFocusRequested_ = false;
    std::string nodePreviewId_{}, nodePreviewPin_{};
    int nodePreviewChannel_ = -1;
    bool nodePreviewRefreshPending_ = false;
    MATH::Vec2 graphContextPosition_{};
    std::array<char, 128> graphSearch_{};
    std::array<char, 128> functionName_{"Material Function"};
    std::vector<std::string> recentGraphNodes_{};
    std::string selectedRampPointId_{};
    std::string edgeSourceNodeId_{};
    std::string edgeSourcePin_{};
    std::string edgeTargetNodeId_{};
    std::string edgeTargetPin_{};
    std::string rewiredGraphEdgeId_{};
    bool graphLinkDragActive_ = false;
    // 画布の操作。拖動で動かす節、選択済みの節を押した時の「動かさず離したら単独選択」、枠選択、
    // 右ボタンと Space の視点移動、分組の拖動と名前の変更。
    std::vector<std::string> graphDragNodeIds_{};
    std::string graphDragGroupId_{};
    bool graphNodeDragStarted_ = false;
    std::string graphPendingSelectNodeId_{};
    bool graphBoxSelecting_ = false;
    MATH::Vec2 graphBoxStart_{};
    NodeGraphSelectMode graphBoxMode_ = NodeGraphSelectMode::Replace;
    std::vector<std::string> graphBoxBaseSelection_{};
    NodeGraphPanGesture graphPan_{};
    std::string renamingGraphGroupId_{};
    std::array<char, 128> graphGroupNameBuffer_{};
    bool graphGroupRenameFocus_ = false;
    // 直前のフレームの画布の大きさ（画面の画素）。ツールバーが画布の真ん中を知るために使う。
    MATH::Vec2 graphCanvasSize_{};
    // 内联区の実測（節の枠・引脚の位置・整列が推定より先に使う）。文書を替えたら捨てる。
    MATERIAL_GRAPH_UI::NodeInlineMeasurements graphInlineMeasurements_{};
    MATERIAL_GRAPH_UI::NodeInlineMeasurement* inlineProbe_ = nullptr;
    float inlineProbeTop_ = 0.0f;
    float inlineUiScale_ = 1.0f;
    // 開いた直後に一度だけ重なりを数える。数えた結果（案内を出す間だけ持つ）。
    bool graphOverlapCheckPending_ = false;
    std::vector<std::string> graphOverlappingNodeIds_{};
    std::unordered_map<std::string, bool> graphLinkCompatibility_{};
    int graphLinkCompatBudget_ = 0;
    // 重なりの案内の帯の位置（画面）。帯の上では画布の操作を始めない。無ければ範囲外に置く。
    MATH::Vec2 graphOverlapHintMin_{1.0e9f, 1.0e9f};
    MATH::Vec2 graphOverlapHintMax_{-1.0e9f, -1.0e9f};
    NodeGraphCanvasState graphCanvas_{};
    std::string graphCanvasDocumentKey_{};
    std::filesystem::path rampPresetProjectRoot_{};
    ModelMaterialWorkspaceDocument inlineRampDocument_{};
    std::string inlineRampPointId_{};
    std::optional<MaterialAssetData> inlineRampGestureBefore_{};
    std::string inlineRampGestureLabel_{};
    bool inlineRampPopupRequested_ = false;
    uint64_t authoringIdCounter_ = 1u;
    AssetGuid candidateAuthoringAssetGuid_{};
    std::array<char, 128> newMaterialName_{};
    std::array<char, 260> saveAsPath_{};
    std::array<char, 260> bindingSaveAsPath_{};
    MaterialTemplateId selectedTemplate_ = MaterialTemplateId::GenericToon;

    std::array<char, 128> modelSearch_{};
    std::array<char, 128> slotSearch_{};
    std::array<char, 128> materialSearch_{};
    std::array<char, 128> resourceSearch_{};
    std::string statusMessage_{};
    std::string materialPreviewExpressionStatus_{};
    const EditorOperationRegistry* operationRegistry_ = nullptr;
    PendingTransition pendingTransition_{};
    bool pendingTransitionPopupRequested_ = false;
    bool executingPendingTransition_ = false;
};

} // namespace HIKARI::EDITOR

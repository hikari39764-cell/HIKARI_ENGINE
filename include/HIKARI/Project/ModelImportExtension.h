#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "HIKARI/Project/GameProjectSdk.h"
#include "HIKARI/Project/ValueTypes.h"

namespace HIKARI {

// 模型（glTF / VRM）を取り込む時、KHR_ / EXT_ 以外の拡張（例 VRMC_vrm）を登録したモジュールへ渡す。
// 拡張ごとに 1 回呼ばれる。json はその拡張が付いていた所だけを集めた
//   {"root": {...}, "nodes": {"3": {...}}, "materials": {"0": {...}}, ...}
// で、節点と材質の番号は取り込んだ模型の番号と同じ（glTF の並びのまま）。処理器の無い拡張も原文のまま模型に残るので、
// 後からモジュールを入れると、その拡張を持つ模型は取り込み直されて処理器が呼ばれる。
struct GameProjectModelImportExtension {
    uint32_t structSize = sizeof(GameProjectModelImportExtension);
    uint32_t version = 1u;
    std::string_view extensionName{};
    std::string_view json{};
    // 取り込み元（項目からの相対パス）。
    std::string_view sourcePath{};
    // 節点 i の名前と、その節点の網目（取り込んだ模型の網目番号、無ければ -1）。
    uint32_t nodeCount = 0u;
    const char* const* nodeNames = nullptr;
    const int32_t* nodeMeshes = nullptr;
    // 材質槽の数（番号は glTF の材質と同じ）。
    uint32_t materialCount = 0u;
};

// ModelView::CopyImportExtension で読む部分。
enum class GameProjectModelImportExtensionPart : uint32_t {
    Json = 0,       // 取り込んだ拡張の原文（上の json と同じ形）
    ModuleData = 1, // 処理器が SetModuleData で残した資料（処理器が無ければ空）
};

// 表情の形態目標の組。網目は取り込んだ模型の網目番号（節点からは GameProjectModelImportExtension::nodeMeshes で引く）。
struct GameProjectModelExpressionBind {
    uint32_t meshIndex = 0u;
    uint32_t targetIndex = 0u;
    float weight = 1.0f;
};

// 表情が瞬き・視線・口の表情をどう抑えるか（VRM 1.0 の overrideBlink / overrideLookAt / overrideMouth と同じ）。
enum class GameProjectExpressionOverride : uint32_t {
    None = 0,
    Block = 1,
    Blend = 2,
};

// 表情（VRM の preset 名 happy・blink・aa など、または作者の名前）。実行時は ModelView::SetExpressionWeight で動かす。
struct GameProjectModelExpression {
    uint32_t structSize = sizeof(GameProjectModelExpression);
    uint32_t version = 1u;
    std::string_view name{};
    uint32_t isBinary = 0u;
    GameProjectExpressionOverride overrideBlink = GameProjectExpressionOverride::None;
    GameProjectExpressionOverride overrideLookAt = GameProjectExpressionOverride::None;
    GameProjectExpressionOverride overrideMouth = GameProjectExpressionOverride::None;
    const GameProjectModelExpressionBind* binds = nullptr;
    uint32_t bindCount = 0u;
};

// 摆動骨（VRM 1.0 の VRMC_springBone と同じ形）。座標は節点の局所空間、重力の向きは世界空間（+Y 上）。
enum class GameProjectSpringColliderShape : uint32_t {
    Sphere = 0,
    Capsule = 1,
};

struct GameProjectSpringCollider {
    int32_t node = -1;
    GameProjectSpringColliderShape shape = GameProjectSpringColliderShape::Sphere;
    GameProjectFloat3 offset{};
    float radius = 0.0f;
    // 胶囊のもう一端（節点の局所空間）。球では使わない。
    GameProjectFloat3 tail{};
};

struct GameProjectSpringColliderGroup {
    std::string_view name{};
    // 上の碰撞体の番号。
    const uint32_t* colliders = nullptr;
    uint32_t colliderCount = 0u;
};

// 鎖の関節 1 つ。関節 i は関節 i + 1 を尾として回る（最後の関節は尾の位置だけを与える）。
struct GameProjectSpringJoint {
    int32_t node = -1;
    float hitRadius = 0.0f;
    float stiffness = 1.0f;
    float gravityPower = 0.0f;
    GameProjectFloat3 gravityDir{0.0f, -1.0f, 0.0f};
    float dragForce = 0.5f;
};

struct GameProjectSpringChain {
    std::string_view name{};
    const GameProjectSpringJoint* joints = nullptr;
    uint32_t jointCount = 0u;
    // 上の碰撞体の組の番号。
    const uint32_t* colliderGroups = nullptr;
    uint32_t colliderGroupCount = 0u;
    // 揺れを計る空間の節点（-1 は世界空間）。
    int32_t center = -1;
};

struct GameProjectSpringBoneSetup {
    uint32_t structSize = sizeof(GameProjectSpringBoneSetup);
    uint32_t version = 1u;
    const GameProjectSpringCollider* colliders = nullptr;
    uint32_t colliderCount = 0u;
    const GameProjectSpringColliderGroup* colliderGroups = nullptr;
    uint32_t colliderGroupCount = 0u;
    const GameProjectSpringChain* chains = nullptr;
    uint32_t chainCount = 0u;
};

// 材質の引数の値（ID は材質グラフの引数 ID。例 "parameter.toonThreshold"。スカラーは x に入れる）。
struct GameProjectMaterialParameterValue {
    std::string_view id{};
    GameProjectFloat4 value{};
};

// 取り込んだ材質に付ける漫反射の応答。node は材質節点の安定名（例 "CharacterToon"）。実行時は取り込んだ係数と
// 貼り図の標準 PBR にこの節点を足した材質で描く（両面は材質の doubleSided のまま、KHR_materials_unlit は外す）。
struct GameProjectModelMaterialResponse {
    uint32_t structSize = sizeof(GameProjectModelMaterialResponse);
    uint32_t version = 1u;
    uint32_t materialIndex = 0u;
    std::string_view node{};
    const GameProjectMaterialParameterValue* parameters = nullptr;
    uint32_t parameterCount = 0u;
};

// 処理器が結果を残す先（取り込みの間だけ有効）。表情と摆動骨は引擎の表情・摆動骨の仕組みにそのまま入る。
// 節点・網目・形態目標の範囲外を指すものは取り込み器が落として診断に残す（模型の取り込みは続ける）。
class ModelImportExtensionOutput {
public:
    ModelImportExtensionOutput(const ModelImportExtensionOutput&) = delete;
    ModelImportExtensionOutput& operator=(const ModelImportExtensionOutput&) = delete;

    // 処理の結果をモジュールの資料として模型に残す（文字列。実行時に ModelView::CopyImportExtension で読む）。
    HIKARI_GAME_PROJECT_SDK_API void SetModuleData(std::string_view data) noexcept;
    // 表情を足す（同じ名前は後のものが置き換える）。形が違えば false。
    HIKARI_GAME_PROJECT_SDK_API bool AddExpression(const GameProjectModelExpression& expression) noexcept;
    // 摆動骨を設定する（模型に 1 組。後に呼んだものが置き換える）。形が違えば false。
    HIKARI_GAME_PROJECT_SDK_API bool SetSpringBones(const GameProjectSpringBoneSetup& setup) noexcept;
    // 材質に漫反射の応答を付ける（同じ材質は後に呼んだものが置き換える）。節点や引数の確かめは取り込み器がする。
    HIKARI_GAME_PROJECT_SDK_API bool SetMaterialResponse(const GameProjectModelMaterialResponse& response) noexcept;

private:
    friend struct ModelImportExtensionAccess;
    explicit ModelImportExtensionOutput(void* result) noexcept : result_(result) {}

    void* result_ = nullptr;
};

// 処理器。false を返すと取り込みの診断に失敗として残る（模型の取り込み自体は続ける）。
using GameProjectModelImportHandler = bool (*)(const GameProjectModelImportExtension& extension,
                                               ModelImportExtensionOutput& output, void* userData) noexcept;

struct GameProjectModelImportHandlerDesc {
    uint32_t structSize = sizeof(GameProjectModelImportHandlerDesc);
    uint32_t version = 1u;
    std::string_view extensionName{};
    // 処理の中身を変えたら上げる。変わると、その拡張を持つ模型を取り込み直す。
    std::string_view handlerVersion{};
    GameProjectModelImportHandler handle = nullptr;
    void* userData = nullptr;
};

// モジュールが取り込みの拡張処理器を登録する先（IGameProjectModule::RegisterImportExtensions に渡る）。
class ImportExtensionCatalog {
public:
    ImportExtensionCatalog(const ImportExtensionCatalog&) = delete;
    ImportExtensionCatalog& operator=(const ImportExtensionCatalog&) = delete;

    // 同じ拡張名は 1 つのモジュールだけが持てる。重なりは false。
    HIKARI_GAME_PROJECT_SDK_API bool RegisterModelExtension(const GameProjectModelImportHandlerDesc& desc) noexcept;

private:
    friend struct ModelImportExtensionAccess;
    explicit ImportExtensionCatalog(std::string_view moduleId) noexcept : moduleId_(moduleId) {}

    std::string_view moduleId_{};
};

} // namespace HIKARI

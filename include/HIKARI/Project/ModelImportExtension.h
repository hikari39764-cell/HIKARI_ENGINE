#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "HIKARI/Project/GameProjectSdk.h"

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

// 処理器が結果を残す先（取り込みの間だけ有効）。
class ModelImportExtensionOutput {
public:
    ModelImportExtensionOutput(const ModelImportExtensionOutput&) = delete;
    ModelImportExtensionOutput& operator=(const ModelImportExtensionOutput&) = delete;

    // 処理の結果をモジュールの資料として模型に残す（文字列。実行時に ModelView::CopyImportExtension で読む）。
    HIKARI_GAME_PROJECT_SDK_API void SetModuleData(std::string_view data) noexcept;

private:
    friend struct ModelImportExtensionAccess;
    explicit ModelImportExtensionOutput(void* moduleData) noexcept : moduleData_(moduleData) {}

    void* moduleData_ = nullptr;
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

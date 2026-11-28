#pragma once

#include <memory>
#include <string_view>

#include "HIKARI/Project/GameProjectSession.h"
#include "HIKARI/Project/ModelImportExtension.h"
#include "HIKARI/Project/RuntimeFeatureRegistration.h"

namespace HIKARI::RUNTIME {

class IGameProjectModule {
public:
    virtual ~IGameProjectModule() = default;

    virtual std::string_view GetModuleId() const noexcept = 0;
    // RegisterRuntimeFeature<Feature>(catalog) でプロジェクトの Feature を追加する。
    virtual bool RegisterRuntimeFeatures(RuntimeFeatureCatalog& catalog) = 0;

    // Return an empty pointer when this project does not need session state.
    virtual std::unique_ptr<IGameProjectSession> CreateGameSession() { return {}; }

    // 模型の取り込みで渡してほしい拡張の処理器と、模块の着色の類（HIKARI/Project/ShadingClass.h の
    // RegisterShadingClass）を登録する（モジュールを読むたびに 1 回。編集器・遊戯・無頭の取り込みのどれでも）。
    virtual bool RegisterImportExtensions(ImportExtensionCatalog&) { return true; }
};

std::unique_ptr<IGameProjectModule> CreateGameProjectModule();

} // namespace HIKARI::RUNTIME

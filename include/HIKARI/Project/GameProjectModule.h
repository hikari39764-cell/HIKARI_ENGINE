#pragma once

#include <memory>
#include <string_view>

#include "HIKARI/Project/ModelImportExtension.h"
#include "HIKARI/Project/RuntimeFeatureRegistration.h"

namespace HIKARI::RUNTIME {

// モジュールの DLL の入口の中身。ゲームは HIKARI_GAME("<モジュール名>") の一行がこれを作る。
// 取り込みの拡張や引擎を広げる Feature を持つモジュールだけが自分で書き、RegisterRuntimeFeatures から
// HIKARI::RegisterGameLayer(catalog, "<モジュール名>") を呼んで同じ DLL の HIKARI_COMPONENT / HIKARI_SYSTEM も登録する。
class IGameProjectModule {
public:
    virtual ~IGameProjectModule() = default;

    virtual std::string_view GetModuleId() const noexcept = 0;
    // RegisterRuntimeFeature<Feature>(catalog) でプロジェクトの Feature を追加する。
    virtual bool RegisterRuntimeFeatures(RuntimeFeatureCatalog& catalog) = 0;

    // 模型の取り込みで渡してほしい拡張の処理器と、模块の着色の類（HIKARI/Project/ShadingClass.h の
    // RegisterShadingClass）を登録する（モジュールを読むたびに 1 回。編集器・遊戯・無頭の取り込みのどれでも）。
    virtual bool RegisterImportExtensions(ImportExtensionCatalog&) { return true; }
};

std::unique_ptr<IGameProjectModule> CreateGameProjectModule();

} // namespace HIKARI::RUNTIME

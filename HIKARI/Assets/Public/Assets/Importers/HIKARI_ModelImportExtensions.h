#pragma once

#include <functional>
#include <string>
#include <string_view>

namespace HIKARI {
class ModelAsset;
struct ModelImportExtension;
} // namespace HIKARI

namespace HIKARI::ASSETS::MODELS {

// 模型の取り込みで glTF の拡張（KHR_ / EXT_ 以外）を処理する者。登録表は工程に 1 つで、モジュールを読んだ側
// （Runtime の GameProjectModuleLibrary）が登録し、模型の取り込み器が拡張ごとに呼ぶ。
// model は読み取りだけ（節点と材質の番号は glTF と同じ）。成功なら outModuleData が模型に残る。
using ModelImportExtensionHandler =
    std::function<bool(const ModelAsset& model, const ModelImportExtension& extension, std::string& outModuleData)>;

struct ModelImportExtensionHandlerDesc {
    std::string extensionName{};
    std::string moduleId{};
    std::string handlerVersion{};
    ModelImportExtensionHandler handle{};
};

// 同じ拡張名を別のモジュールが持っていれば false。
bool RegisterModelImportExtensionHandler(ModelImportExtensionHandlerDesc desc, std::string& outError);
void UnregisterModelImportExtensionHandlers(std::string_view moduleId);
// 今その拡張を処理する者（"モジュール ID@処理器の版"、無ければ空）。取り込みの記録と違えば取り込み直す。
std::string FindModelImportExtensionHandler(std::string_view extensionName);

} // namespace HIKARI::ASSETS::MODELS

#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "RenderContracts/Model/HIKARI_AnimationAssetTypes.h"
#include "RenderContracts/Model/HIKARI_ModelAssetTypes.h"

namespace HIKARI {
class ModelAsset;
struct ModelImportExtension;
} // namespace HIKARI

namespace HIKARI::ASSETS::MODELS {

// 処理器が返す結果。成功なら moduleData は模型に残り、表情と摆動骨は範囲を確かめてから模型へ入る
// （範囲外の組・節点・碰撞体は落として診断に残す）。
struct ModelImportExtensionResult {
    std::string moduleData{};
    std::vector<ModelExpression> expressions{};
    std::optional<SpringBoneSetup> springBones{};
    // 材質の番号と漫反射の応答。
    std::vector<std::pair<uint32_t, MaterialResponse>> materialResponses{};
};

// 模型の取り込みで glTF の拡張（KHR_ / EXT_ 以外）を処理する者。登録表は工程に 1 つで、モジュールを読んだ側
// （Runtime の GameProjectModuleLibrary）が登録し、模型の取り込み器が拡張ごとに呼ぶ。
// model は読み取りだけ（節点と材質の番号は glTF と同じ）。
using ModelImportExtensionHandler = std::function<bool(const ModelAsset& model, const ModelImportExtension& extension,
                                                       ModelImportExtensionResult& outResult)>;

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

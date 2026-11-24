#pragma once

#include <string>

#include <json.hpp>

#include "Assets/Vfx/HIKARI_VfxAssetData.h"

namespace HIKARI::VFX::SERIALIZATION::INTERNAL {

bool ReadCurve(const nlohmann::json& node, VfxCurveData& outCurve);
bool ReadVec4(const nlohmann::json& node, MATH::Vec4& outValue);
bool ReadVec3(const nlohmann::json& node, MATH::Vec3& outValue);
bool ReadValue(const nlohmann::json& node, VfxValueType type, VfxValue& outValue);
bool ReadDistribution(const nlohmann::json& node, VfxFloatDistributionData& outValue);
bool ReadDistribution(const nlohmann::json& node, VfxVec3DistributionData& outValue);
bool ReadDistribution(const nlohmann::json& node, VfxColorDistributionData& outValue);
bool ReadAnimatedVec3(const nlohmann::json& node, VfxAnimatedVec3Data& outValue);
bool ReadAnimatedColor(const nlohmann::json& node, VfxAnimatedColorData& outValue);
bool ReadTransform(const nlohmann::json& node, VfxTransformData& outValue);
bool ReadVfxSourceEmitter(const nlohmann::json& node, VfxEmitterData& outEmitter);
// validate が真なら読んだ資産を ValidateVfxAsset にも通す（保存・取り込みの経路）。偽なら構造と型だけを検査し、範囲や参照の
// 誤りは呼び出し側が ValidateVfxAsset で全部集める（校验コマンド）。失敗時の outError は最初に読めなかった欄のパスを含む。
bool ReadVfxSourceDocument(const nlohmann::json& root, VfxAssetData& outAsset, std::string& outError,
                           bool validate = true);
nlohmann::json WriteVfxSourceDocument(const VfxAssetData& asset);
bool ValidateVfxSourceAsset(const VfxAssetData& asset, std::string& outError);

// 読み取りの失敗位置。欄を読む補助関数が最初の失敗だけを記録し、読み手は ResetReadFailure で始めて ReadFailureText で
// 取り出す（スレッドごと）。ReadFailureScope はその欄より外側のオブジェクトや配列の名前を積む。
void ResetReadFailure();
std::string ReadFailureText();
bool FailReadAt(const char* key, const char* reason = "is missing or has the wrong type or value");
class ReadFailureScope {
public:
    explicit ReadFailureScope(std::string name);
    ~ReadFailureScope();
    ReadFailureScope(const ReadFailureScope&) = delete;
    ReadFailureScope& operator=(const ReadFailureScope&) = delete;
};

} // namespace HIKARI::VFX::SERIALIZATION::INTERNAL

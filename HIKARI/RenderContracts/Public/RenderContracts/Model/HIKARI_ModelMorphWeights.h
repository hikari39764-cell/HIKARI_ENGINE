#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace HIKARI {

class ModelAsset;

enum class MorphWeightSettingKind : uint8_t {
    // 模型の表情（ModelAsset::expressions の名前）。
    Expression,
    // 網格の形態目標（MeshAsset::morphTargetNames の名前、同じ名前の網格全て）。
    Target,
};

// 物体ごとの形態目標の設定 1 つ（作者が場面に保存する分と、実行時に項目コードが重ねる分がある）。
struct MorphWeightSetting {
    MorphWeightSettingKind kind = MorphWeightSettingKind::Expression;
    std::string name;
    float weight = 0.0f;

    friend bool operator==(const MorphWeightSetting&, const MorphWeightSetting&) = default;
};

// 物体の網格ごとの最終の形態目標の重み（meshes[網格の番号][目標の番号]）。
struct ModelMorphWeights {
    std::vector<std::vector<float>> meshes;

    friend bool operator==(const ModelMorphWeights&, const ModelMorphWeights&) = default;
};

// 網格の既定の重み → 表情（VRM 1.0：二値化、瞬き・視線・口の組の block / blend、組の重みを足して 0〜1）→ 形態目標の
// 直接の値、の順に重ねる。同じ種類・名前の設定は後のものが勝つ。settings が空なら nullptr（描画は網格の既定の重み）。
// 名前の解決できない設定は無視する。
std::shared_ptr<const ModelMorphWeights> ResolveModelMorphWeights(const ModelAsset& model,
                                                                  std::span<const MorphWeightSetting> settings);

// 中身で比べる（両方 nullptr も同じ）。
bool SameModelMorphWeights(const std::shared_ptr<const ModelMorphWeights>& lhs,
                           const std::shared_ptr<const ModelMorphWeights>& rhs) noexcept;

} // namespace HIKARI

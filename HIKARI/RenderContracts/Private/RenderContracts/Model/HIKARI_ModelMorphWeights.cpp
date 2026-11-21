#include "RenderContracts/Model/HIKARI_ModelMorphWeights.h"

#include <algorithm>
#include <array>
#include <string_view>

#include "RenderContracts/Model/HIKARI_ModelAsset.h"

namespace HIKARI {

namespace {

enum class ExpressionGroup : uint8_t {
    None,
    Blink,
    LookAt,
    Mouth,
};

// VRM 1.0 の preset のうち、他の表情の override で抑えられる組。
ExpressionGroup ResolveExpressionGroup(std::string_view name) {
    constexpr std::array<std::string_view, 3> kBlink{"blink", "blinkLeft", "blinkRight"};
    constexpr std::array<std::string_view, 4> kLookAt{"lookUp", "lookDown", "lookLeft", "lookRight"};
    constexpr std::array<std::string_view, 5> kMouth{"aa", "ih", "ou", "ee", "oh"};
    if (std::find(kBlink.begin(), kBlink.end(), name) != kBlink.end()) {
        return ExpressionGroup::Blink;
    }
    if (std::find(kLookAt.begin(), kLookAt.end(), name) != kLookAt.end()) {
        return ExpressionGroup::LookAt;
    }
    return std::find(kMouth.begin(), kMouth.end(), name) != kMouth.end() ? ExpressionGroup::Mouth
                                                                         : ExpressionGroup::None;
}

// 他の表情が組をどれだけ抑えるか（0〜1）。block は重みが 0 より大きければ全部、blend は重みの分。
float OverrideRate(ExpressionOverrideMode mode, float weight) {
    if (weight <= 0.0f) {
        return 0.0f;
    }
    return mode == ExpressionOverrideMode::Block ? 1.0f : (mode == ExpressionOverrideMode::Blend ? weight : 0.0f);
}

} // namespace

std::shared_ptr<const ModelMorphWeights> ResolveModelMorphWeights(const ModelAsset& model,
                                                                  std::span<const MorphWeightSetting> settings) {
    if (settings.empty()) {
        return nullptr;
    }
    auto result = std::make_shared<ModelMorphWeights>();
    result->meshes.reserve(model.meshes.size());
    for (const MeshAsset& mesh : model.meshes) {
        std::vector<float> weights = mesh.morphDefaultWeights;
        weights.resize(mesh.morphTargetNames.size(), 0.0f);
        result->meshes.push_back(std::move(weights));
    }

    // 表情の重み（後の設定が勝つ）。二値の表情は 0.5 で切る。
    std::vector<float> expressionWeights(model.expressions.size(), 0.0f);
    for (const MorphWeightSetting& setting : settings) {
        if (setting.kind != MorphWeightSettingKind::Expression) {
            continue;
        }
        for (size_t index = 0; index < model.expressions.size(); ++index) {
            if (model.expressions[index].name == setting.name) {
                expressionWeights[index] = std::clamp(setting.weight, 0.0f, 1.0f);
            }
        }
    }
    std::array<float, 4> groupRates{};
    for (size_t index = 0; index < model.expressions.size(); ++index) {
        const ModelExpression& expression = model.expressions[index];
        float& weight = expressionWeights[index];
        if (expression.isBinary) {
            weight = weight > 0.5f ? 1.0f : 0.0f;
        }
        const ExpressionGroup group = ResolveExpressionGroup(expression.name);
        const auto raise = [&](ExpressionGroup target, ExpressionOverrideMode mode) {
            if (group != target) {
                float& rate = groupRates[static_cast<size_t>(target)];
                rate = (std::max)(rate, OverrideRate(mode, weight));
            }
        };
        raise(ExpressionGroup::Blink, expression.overrideBlink);
        raise(ExpressionGroup::LookAt, expression.overrideLookAt);
        raise(ExpressionGroup::Mouth, expression.overrideMouth);
    }

    std::vector<std::vector<uint8_t>> touched(result->meshes.size());
    for (size_t index = 0; index < model.expressions.size(); ++index) {
        const ModelExpression& expression = model.expressions[index];
        const float weight = expressionWeights[index] *
                             (1.0f - groupRates[static_cast<size_t>(ResolveExpressionGroup(expression.name))]);
        if (weight <= 0.0f) {
            continue;
        }
        for (const ExpressionMorphBind& bind : expression.morphTargetBinds) {
            if (bind.meshIndex >= result->meshes.size() || bind.targetIndex >= result->meshes[bind.meshIndex].size()) {
                continue;
            }
            result->meshes[bind.meshIndex][bind.targetIndex] += bind.weight * weight;
            touched[bind.meshIndex].resize(result->meshes[bind.meshIndex].size(), 0u);
            touched[bind.meshIndex][bind.targetIndex] = 1u;
        }
    }
    for (size_t mesh = 0; mesh < touched.size(); ++mesh) {
        for (size_t target = 0; target < touched[mesh].size(); ++target) {
            if (touched[mesh][target] != 0u) {
                result->meshes[mesh][target] = std::clamp(result->meshes[mesh][target], 0.0f, 1.0f);
            }
        }
    }

    // 形態目標の直接の値は表情の後に上書きする。
    for (const MorphWeightSetting& setting : settings) {
        if (setting.kind != MorphWeightSettingKind::Target) {
            continue;
        }
        for (size_t mesh = 0; mesh < model.meshes.size(); ++mesh) {
            const std::vector<std::string>& names = model.meshes[mesh].morphTargetNames;
            for (size_t target = 0; target < names.size(); ++target) {
                if (names[target] == setting.name) {
                    result->meshes[mesh][target] = setting.weight;
                }
            }
        }
    }
    return result;
}

bool SameModelMorphWeights(const std::shared_ptr<const ModelMorphWeights>& lhs,
                           const std::shared_ptr<const ModelMorphWeights>& rhs) noexcept {
    if (lhs == rhs) {
        return true;
    }
    return lhs != nullptr && rhs != nullptr && *lhs == *rhs;
}

} // namespace HIKARI

#pragma once
#include <vector>

#include "Assets/Vfx/HIKARI_VfxAssetData.h"
#include "Render3D/Vfx/HIKARI_ParticleRenderInput.h"

namespace HIKARI::VFX::PLAYBACK {
// 有効なレイヤーだけが確保する実測姿勢履歴。描画・ソース編集には依存しない。
// 毎フレームの実測姿勢（キー）を持ち、固定間隔の履歴サンプルはキーを通る 3 次の Hermite 曲線から毎フレーム
// 作り直す。速い振り（1 フレームで数十度）でもフレームの境目で折れず、最新区間は次のキーが来た時に曲線を直す。
class LayerHistory {
public:
    void Clear() noexcept {
        keys_.clear();
        live_ = false;
    }
    void Project(const VfxHistoryData& settings, float time,
                 RENDER3D::PARTICLES::ParticleEmitterSubmission& submission);

private:
    struct Key {
        float time = 0;
        RENDER3D::PARTICLES::ParticleShapePose pose{};
    };
    RENDER3D::PARTICLES::ParticleShapePose Evaluate(float time) const;

    std::vector<Key> keys_{};
    std::vector<Key> samples_{};        // 今フレームの固定間隔サンプル（作業域。毎フレーム作り直す）
    std::vector<float> speedWeights_{}; // 速さで見せる時のサンプルごとの不透明度（作業域）
    bool live_ = false;                 // 最新キーが今の姿勢（層が有効）か
    float anchor_ = 0;                  // サンプル格子の原点（履歴の開始時刻）。格子をフレームに吸着させない
    float sampleInterval_ = 0;
};
} // namespace HIKARI::VFX::PLAYBACK

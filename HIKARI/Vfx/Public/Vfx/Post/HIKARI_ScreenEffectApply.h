#pragma once

#include <algorithm>
#include <span>
#include <vector>

#include "Render3D/Lighting/HIKARI_SceneEnvironment.h"
#include "Vfx/Post/HIKARI_ScreenEffectSample.h"

namespace HIKARI::SEQUENCER {
// 画面効果の標本を、設定に混ぜるもの（bloom・露出補正・彩度・対比・色温度）と、後処理の pass が描くもの
// （output へ足す）に分ける。主ビュー（SequencePresentationState）と編集器の離屏ビューが同じ規則を使う。
inline void ApplyScreenEffectSamples(std::span<const ScreenEffectSample> samples, BloomSettings& bloom,
                                     ToneMappingSettings& tone, RENDER3D::COLOR::ExposureSettings& exposure,
                                     std::vector<ScreenEffectSample>& output) {
    for (const auto& e : samples) {
        const auto blend = [&](float value) { return value + (e.amount - value) * e.weight; };
        switch (e.kind) {
        case ScreenEffectKind::BloomIntensity:
            bloom.intensity = (std::max)(0.0f, blend(bloom.enabled ? bloom.intensity : 0.0f));
            bloom.enabled = bloom.intensity > 0;
            break;
        case ScreenEffectKind::BloomThreshold: bloom.threshold = (std::max)(0.0f, blend(bloom.threshold)); break;
        case ScreenEffectKind::Exposure:
            // 露出の補正 [EV]。手動・自動のどちらの露出にも掛かる。
            exposure.compensationEv = std::clamp(blend(exposure.compensationEv), -8.0f, 8.0f);
            break;
        case ScreenEffectKind::Saturation: tone.saturation = (std::max)(0.0f, blend(tone.saturation)); break;
        case ScreenEffectKind::Contrast: tone.contrast = (std::max)(0.0f, blend(tone.contrast)); break;
        case ScreenEffectKind::Temperature:
            tone.whiteBalanceTemperature = std::clamp(blend(tone.whiteBalanceTemperature), 1000.0f, 40000.0f);
            break;
        default: output.push_back(e); break;
        }
    }
}
} // namespace HIKARI::SEQUENCER

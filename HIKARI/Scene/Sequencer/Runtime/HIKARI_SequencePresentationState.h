#pragma once
#include "Render3D/Lighting/HIKARI_SceneEnvironment.h"
#include "Scene/HIKARI_CameraDirector.h"
#include "Scene/Sequencer/Tracks/HIKARI_ShotPresentation.h"
#include "Vfx/Post/HIKARI_ScreenEffectApply.h"
#include <algorithm>
#include <vector>

namespace HIKARI::SEQUENCER {
// Scene が所有する一時値。SceneEnvironment と profile 資産は変更しない。
class SequencePresentationState {
public:
    void Set(CameraOverrideToken token, std::vector<ScreenEffectSample> effects) {
        Erase(token);
        entries_.push_back({token, std::move(effects)});
    }
    void Erase(CameraOverrideToken token) {
        std::erase_if(entries_,
                      [&](const auto& e) { return e.token.value == token.value && e.token.epoch == token.epoch; });
    }
    void Resolve(const CameraDirector& director, BloomSettings& bloom, ToneMappingSettings& tone,
                 RENDER3D::COLOR::ExposureSettings& exposure, std::vector<ScreenEffectSample>& output) const {
        output.clear();
        for (const auto& entry : entries_)
            if (director.IsWinningOverride(entry.token))
                ApplyScreenEffectSamples(entry.effects, bloom, tone, exposure, output);
    }

private:
    struct Entry {
        CameraOverrideToken token;
        std::vector<ScreenEffectSample> effects;
    };
    std::vector<Entry> entries_;
};
} // namespace HIKARI::SEQUENCER

#pragma once
#include <json.hpp>
#include "Scene/Sequencer/Tracks/HIKARI_PresentationCueTrack.h"

namespace HIKARI::SEQUENCER {
// Invalid authoring data is rejected, never silently converted to another cue.
void ReadPresentationCueJson(const nlohmann::json& sequence, PresentationCueTrack& out);
// includeDefaults：既定のままの音声の効果も書く（書式の説明が各欄の既定値を読み直すために使う。保存では使わない）。
void WritePresentationCueJson(const PresentationCueTrack& track, nlohmann::json& tracks, bool includeDefaults = false);
// 演出提示の軌の書式の説明（kind の取値、欄ごとの必須・既定・範囲・説明、見本）。読み手と書き手と検証を実際に通して作る。
nlohmann::json DescribePresentationCueFormat();
} // namespace HIKARI::SEQUENCER

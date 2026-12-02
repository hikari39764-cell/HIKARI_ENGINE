#pragma once

#include <json.hpp>

#include "Scene/HIKARI_CinematicSequence.h"

namespace HIKARI {

void DeserializeCinematicSequenceJson(const nlohmann::json& input, CinematicSequence& sequence);
void SerializeCinematicSequenceJson(const CinematicSequence& sequence, nlohmann::json& output);

// 演出ファイル（.hsequence）の書式の説明：編集できる欄の見本（既定の演出と镜头）、曲線の鍵・単位、演出提示（presentationCue）
// の軌（kind の取値、欄ごとの必須・既定・範囲）、动画轨（animationTrack）と变速（speed）の書式。cinematics.schema と hikari describe-sequence が同じ内容を返す。
nlohmann::json DescribeCinematicSequenceFormat();

void DeserializeSceneCinematicsJson(const nlohmann::json& input, SceneCinematicsSettings& settings);
void SerializeSceneCinematicsJson(const SceneCinematicsSettings& settings, nlohmann::json& output);

} // namespace HIKARI

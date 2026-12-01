#pragma once

#include <json.hpp>

#include "Scene/Sequencer/Tracks/HIKARI_AnimationTrack.h"
#include "Scene/Sequencer/Tracks/HIKARI_SequenceSpeedTrack.h"

namespace HIKARI::SEQUENCER {
// tracks 配列の type "animation" を动画轨として読み書きする。bindings は結び先の検査に使う（演出の bindings を
// 先に読んでおく）。壊れた値・重なった片段・同じ結び先の二本目は例外で知らせる（演出全体を読まない）。
void ReadAnimationTrackJson(const nlohmann::json& sequence, const SequenceBindingTable& bindings,
                            std::vector<AnimationTrack>& out);
void WriteAnimationTrackJson(const std::vector<AnimationTrack>& tracks, nlohmann::json& outTracks);
// 演出の "speed"（変速段と停顿）。空なら書かない（使っていない演出の文件は変わらない）。
void ReadSequenceSpeedJson(const nlohmann::json& sequence, SequenceSpeedTrack& out);
void WriteSequenceSpeedJson(const SequenceSpeedTrack& track, nlohmann::json& sequence);
// 智能体向けの書式の説明（欄・既定・範囲・見本。見本は読み手に通して確かめる）。
nlohmann::json DescribeAnimationTrackFormat();
nlohmann::json DescribeSequenceSpeedFormat();
} // namespace HIKARI::SEQUENCER

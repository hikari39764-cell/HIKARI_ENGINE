#pragma once

#include <cstddef>
#include <cstdint>

// 演出提示（presentationCue）の値の範囲。検証（PresentationCueTrack.cpp）と書式の説明（PresentationCueJson.cpp）が
// 同じ値を読むので、範囲を変える時はここだけを直す。
namespace HIKARI::SEQUENCER {
// 音声の素材は項目の Assets/Audio の下だけ（相対パス）。
inline constexpr const char* kPresentationCueSoundRoot = "Assets/Audio/";
inline constexpr size_t kPresentationCueSoundPathMaximum = 1024u;
inline constexpr float kPresentationCueVolumeMaximum = 1.0f;
inline constexpr uint32_t kPresentationCueMaximumInstancesMaximum = 128u;
inline constexpr float kPresentationCuePitchMinimum = 0.25f;
inline constexpr float kPresentationCuePitchMaximum = 4.0f;
} // namespace HIKARI::SEQUENCER

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Scene/Sequencer/HIKARI_SequenceBinding.h"
#include "Scene/Sequencer/Tracks/HIKARI_PresentationCueTrack.h"
#include "Scene/Sequencer/Tracks/HIKARI_SequenceEventTrack.h"
#include "Scene/Sequencer/Tracks/HIKARI_SequenceTextTrack.h"
#include "Scene/Sequencer/Tracks/HIKARI_CameraCutTrack.h"
#include "Scene/Sequencer/Tracks/HIKARI_ObjectTrack.h"
#include "Scene/Sequencer/Tracks/HIKARI_AnimationTrack.h"
#include "Scene/Sequencer/Tracks/HIKARI_SequenceSpeedTrack.h"

namespace HIKARI {

class Camera3D;

struct CinematicSequenceId {
    uint64_t value = 0;

    bool IsValid() const noexcept { return value != 0; }

    bool operator==(const CinematicSequenceId& rhs) const noexcept { return value == rhs.value; }
};

struct CinematicSequence {
    CinematicSequenceId id{1};
    std::string name{"Main Sequence"};
    float durationSeconds = 10.0f;
    SEQUENCER::SequenceBindingTable bindings{};
    SEQUENCER::CameraCutTrack cameraCutTrack{};
    SEQUENCER::PresentationCueTrack presentationCueTrack{};
    // ゲームのプロジェクトが名前で読む事件段（引擎は実行しない）。
    SEQUENCER::SequenceEventTrack eventTrack{};
    // 画面に出す文字（字幕・語り）。引擎が Play とプレビューで描く。
    SEQUENCER::SequenceTextTrack textTrack{};
    std::vector<SEQUENCER::SequenceScreenEffect> screenEffects;
    // 結んだ物体を键で動かす轨（物体ごとに一本）。
    std::vector<SEQUENCER::ObjectTrack> objectTracks;
    // 結んだ物体の Animator に動画片段を重ねる轨（結び先ごとに一本）。
    std::vector<SEQUENCER::AnimationTrack> animationTracks;
    // 演出の時計の変速と停顿（Play と編集器のプレビューで同じ時計が使う）。
    SEQUENCER::SequenceSpeedTrack speedTrack{};
};

struct SceneCinematicsSettings {
    CinematicSequenceId defaultSequenceId{1};
    std::vector<CinematicSequence> sequences{CinematicSequence{}};
};

struct CinematicCameraEvaluation {
    uint64_t shotId = 0;
    SEQUENCER::SequenceBindingId cameraBindingId{};
    SceneObjectId cameraObjectId{};
    SEQUENCER::CameraCutTransition transition{};
    float sequenceTimeSeconds = 0.0f;
    float localTimeSeconds = 0.0f;
    bool IsValid() const noexcept { return shotId != 0; }
};

constexpr float kMinCinematicSequenceDurationSeconds = 1.0f;
constexpr float kMaxCinematicSequenceDurationSeconds = SEQUENCER::kMaxSequenceDurationSeconds;

void NormalizeCinematicSequence(CinematicSequence& sequence);
void NormalizeSceneCinematicsSettings(SceneCinematicsSettings& settings);
CinematicSequenceId AllocateCinematicSequenceId(const SceneCinematicsSettings& settings);
CinematicSequence* FindCinematicSequence(SceneCinematicsSettings& settings, CinematicSequenceId sequenceId) noexcept;
const CinematicSequence* FindCinematicSequence(const SceneCinematicsSettings& settings,
                                               CinematicSequenceId sequenceId) noexcept;
float GetCinematicSequenceContentEnd(const CinematicSequence& sequence) noexcept;
CinematicCameraEvaluation EvaluateCinematicCameraTrack(const CinematicSequence& sequence, float timeSeconds) noexcept;
CinematicCameraEvaluation EvaluateCinematicCameraTrack(
    const CinematicSequence& sequence, float timeSeconds,
    const SEQUENCER::SequenceBindingContext& bindingContext) noexcept;

} // namespace HIKARI

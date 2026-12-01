#pragma once

#include <cstdint>

#include "Scene/Sequencer/Tracks/HIKARI_SequenceSpeedTrack.h"

namespace HIKARI::SEQUENCER {

enum class SequencePlaybackState : uint8_t {
    Stopped,
    Playing,
    Paused,
};

enum class SequenceEvaluationReason : uint8_t {
    None,
    Start,
    Resume,
    Tick,
    Seek,
    Loop,
    Stop,
    Complete,
};

enum class SequenceEvaluationMode : uint8_t {
    Runtime,
    Preview,
};

struct SequencePlaybackOptions {
    bool loop = false;
    bool holdAtEnd = false;
    float playbackRate = 1.0f;
};

struct SequenceEvaluationContext {
    float previousTimeSeconds = 0.0f;
    float currentTimeSeconds = 0.0f;
    float durationSeconds = 0.0f;
    SequenceEvaluationReason reason = SequenceEvaluationReason::None;
    SequenceEvaluationMode mode = SequenceEvaluationMode::Runtime;
    // 最終の倍率：再生の選択肢の速さ × 变速轨の倍率（停顿の間は 0）。
    float playbackRate = 1.0f;
    // 变速轨の停顿で時計が止まっている（playing のまま）。
    bool holding = false;
    bool playing = false;
    bool wrapped = false;
    bool completed = false;

    bool IsPreview() const noexcept { return mode == SequenceEvaluationMode::Preview; }

    bool IsDiscontinuous() const noexcept {
        return reason == SequenceEvaluationReason::Seek || reason == SequenceEvaluationReason::Loop ||
               reason == SequenceEvaluationReason::Stop;
    }
};

class SequencePlaybackCursor {
public:
    bool Bind(float durationSeconds, float timeSeconds = 0.0f);
    bool SetDuration(float durationSeconds);
    bool Play();
    bool Play(const SequencePlaybackOptions& options);
    void Pause();
    bool Resume();
    bool SetPlaybackRate(float playbackRate);
    // 時計を変形する变速轨（null で無し）。指す先は Tick の間だけ生きていればよい（毎フレーム渡し直してよい）。
    // Bind・Seek・Stop・折り返しで停顿の状態を戻す。逆再生では停顿を無視し、変速は倍率の絶対値で効く。
    void SetSpeedTrack(const SequenceSpeedTrack* speedTrack) noexcept;
    void Stop();
    void Clear();
    bool Seek(float timeSeconds);

    SequenceEvaluationContext Tick(float deltaTime, SequenceEvaluationMode mode);

    bool IsBound() const noexcept;
    SequencePlaybackState GetState() const noexcept;
    float GetTimeSeconds() const noexcept;
    float GetDurationSeconds() const noexcept;
    bool IsPlaying() const noexcept;
    bool IsPaused() const noexcept;

private:
    void SetPendingReason(SequenceEvaluationReason reason, float previousTimeSeconds) noexcept;
    void ResetHold() noexcept;
    // 資産時間を実時間 deltaTime だけ進める（变速轨の倍率と停顿を通す）。
    void AdvanceTime(float deltaTime);
    float EffectiveRate() const noexcept;

    SequencePlaybackState state_ = SequencePlaybackState::Stopped;
    SequencePlaybackOptions options_{};
    SequenceEvaluationContext lastContext_{};
    SequenceEvaluationReason pendingReason_ = SequenceEvaluationReason::None;
    float pendingPreviousTimeSeconds_ = 0.0f;
    float timeSeconds_ = 0.0f;
    float durationSeconds_ = 0.0f;
    bool bound_ = false;
    const SequenceSpeedTrack* speedTrack_ = nullptr;
    // 停顿の残りの実時間と、最後に止まった停顿の時刻（同じ停顿で二度止まらない。-1 は無し）。
    float holdRemainingSeconds_ = 0.0f;
    float lastHoldSeconds_ = -1.0f;
};

} // namespace HIKARI::SEQUENCER

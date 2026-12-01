#include "Scene/Sequencer/HIKARI_SequencePlayback.h"

#include <algorithm>
#include <cmath>

namespace HIKARI::SEQUENCER {

namespace {
float ClampPlaybackRate(float playbackRate) noexcept {
    if (!std::isfinite(playbackRate)) {
        return 1.0f;
    }
    const float magnitude = std::clamp(std::abs(playbackRate), 0.01f, 8.0f);
    return playbackRate < 0.0f ? -magnitude : magnitude;
}

bool IsValidDuration(float durationSeconds) noexcept {
    return std::isfinite(durationSeconds) && durationSeconds > 0.0f;
}

// 变速の積分の刻み（実時間）。段の寄せが滑らかに効き、停顿の時刻を跨ぐ位置を見つけられる細かさ。
constexpr float kSpeedStepSeconds = 1.0f / 240.0f;
} // namespace

void SequencePlaybackCursor::SetSpeedTrack(const SequenceSpeedTrack* speedTrack) noexcept {
    speedTrack_ = speedTrack != nullptr && !speedTrack->Empty() ? speedTrack : nullptr;
}

void SequencePlaybackCursor::ResetHold() noexcept {
    holdRemainingSeconds_ = 0.0f;
    lastHoldSeconds_ = -1.0f;
}

float SequencePlaybackCursor::EffectiveRate() const noexcept {
    if (speedTrack_ == nullptr)
        return options_.playbackRate;
    if (holdRemainingSeconds_ > 0.0f)
        return 0.0f;
    return options_.playbackRate * EvaluateSequenceSpeedRate(*speedTrack_, timeSeconds_);
}

void SequencePlaybackCursor::AdvanceTime(float deltaTime) {
    const float base = options_.playbackRate;
    if (speedTrack_ == nullptr) {
        timeSeconds_ += deltaTime * base;
        return;
    }
    float remaining = deltaTime;
    while (remaining > 0.0f) {
        // 停顿の残りを先に使う（逆再生では停顿を無視する）。
        if (holdRemainingSeconds_ > 0.0f) {
            const float used = (std::min)(remaining, holdRemainingSeconds_);
            holdRemainingSeconds_ -= used;
            remaining -= used;
            if (holdRemainingSeconds_ <= 1.0e-7f)
                holdRemainingSeconds_ = 0.0f;
            continue;
        }
        const float step = (std::min)(remaining, kSpeedStepSeconds);
        const float velocity = base * EvaluateSequenceSpeedRate(*speedTrack_, timeSeconds_);
        const float next = timeSeconds_ + step * velocity;
        if (base > 0.0f) {
            // この刻みで跨ぐ最初の停顿（まだ止まっていないもの）で時計を止める。
            const SequenceSpeedHold* hit = nullptr;
            for (const auto& hold : speedTrack_->holds)
                if (hold.atSeconds >= timeSeconds_ && hold.atSeconds < next && hold.atSeconds > lastHoldSeconds_ &&
                    (hit == nullptr || hold.atSeconds < hit->atSeconds))
                    hit = &hold;
            if (hit != nullptr) {
                const float used = velocity > 0.0f ? (hit->atSeconds - timeSeconds_) / velocity : 0.0f;
                remaining -= std::clamp(used, 0.0f, step);
                timeSeconds_ = hit->atSeconds;
                lastHoldSeconds_ = hit->atSeconds;
                holdRemainingSeconds_ = hit->holdSeconds;
                continue;
            }
        }
        timeSeconds_ = next;
        remaining -= step;
        if (timeSeconds_ >= durationSeconds_ || timeSeconds_ <= 0.0f)
            return;
    }
}

bool SequencePlaybackCursor::Bind(float durationSeconds, float timeSeconds) {
    if (!IsValidDuration(durationSeconds)) {
        Clear();
        return false;
    }

    durationSeconds_ = durationSeconds;
    timeSeconds_ = std::clamp(std::isfinite(timeSeconds) ? timeSeconds : 0.0f, 0.0f, durationSeconds_);
    state_ = SequencePlaybackState::Stopped;
    options_ = {};
    lastContext_ = {};
    lastContext_.currentTimeSeconds = timeSeconds_;
    lastContext_.previousTimeSeconds = timeSeconds_;
    lastContext_.durationSeconds = durationSeconds_;
    pendingReason_ = SequenceEvaluationReason::None;
    pendingPreviousTimeSeconds_ = timeSeconds_;
    bound_ = true;
    ResetHold();
    return true;
}

bool SequencePlaybackCursor::SetDuration(float durationSeconds) {
    if (!bound_ || !IsValidDuration(durationSeconds)) {
        return false;
    }
    durationSeconds_ = durationSeconds;
    timeSeconds_ = std::clamp(timeSeconds_, 0.0f, durationSeconds_);
    return true;
}

bool SequencePlaybackCursor::Play() {
    if (!bound_) {
        return false;
    }
    const SequenceEvaluationReason reason =
        state_ == SequencePlaybackState::Paused ? SequenceEvaluationReason::Resume : SequenceEvaluationReason::Start;
    state_ = SequencePlaybackState::Playing;
    SetPendingReason(reason, timeSeconds_);
    return true;
}

bool SequencePlaybackCursor::Play(const SequencePlaybackOptions& options) {
    if (!bound_) {
        return false;
    }
    options_ = options;
    options_.playbackRate = ClampPlaybackRate(options.playbackRate);
    state_ = SequencePlaybackState::Playing;
    SetPendingReason(SequenceEvaluationReason::Start, timeSeconds_);
    return true;
}

void SequencePlaybackCursor::Pause() {
    if (state_ == SequencePlaybackState::Playing) {
        state_ = SequencePlaybackState::Paused;
    }
}

bool SequencePlaybackCursor::Resume() {
    if (!bound_ || state_ != SequencePlaybackState::Paused) {
        return false;
    }
    state_ = SequencePlaybackState::Playing;
    SetPendingReason(SequenceEvaluationReason::Resume, timeSeconds_);
    return true;
}

bool SequencePlaybackCursor::SetPlaybackRate(float playbackRate) {
    if (!bound_ || !std::isfinite(playbackRate) || std::abs(playbackRate) < 0.01f) {
        return false;
    }
    options_.playbackRate = ClampPlaybackRate(playbackRate);
    return true;
}

void SequencePlaybackCursor::Stop() {
    if (!bound_) {
        return;
    }
    const float previousTimeSeconds = timeSeconds_;
    state_ = SequencePlaybackState::Stopped;
    timeSeconds_ = 0.0f;
    ResetHold();
    SetPendingReason(SequenceEvaluationReason::Stop, previousTimeSeconds);
}

void SequencePlaybackCursor::Clear() {
    state_ = SequencePlaybackState::Stopped;
    options_ = {};
    lastContext_ = {};
    pendingReason_ = SequenceEvaluationReason::None;
    pendingPreviousTimeSeconds_ = 0.0f;
    timeSeconds_ = 0.0f;
    durationSeconds_ = 0.0f;
    bound_ = false;
    ResetHold();
}

bool SequencePlaybackCursor::Seek(float timeSeconds) {
    if (!bound_) {
        return false;
    }
    const float previousTimeSeconds = timeSeconds_;
    timeSeconds_ = std::clamp(std::isfinite(timeSeconds) ? timeSeconds : 0.0f, 0.0f, durationSeconds_);
    ResetHold();
    SetPendingReason(SequenceEvaluationReason::Seek, previousTimeSeconds);
    return true;
}

SequenceEvaluationContext SequencePlaybackCursor::Tick(float deltaTime, SequenceEvaluationMode mode) {
    SequenceEvaluationContext context{};
    context.currentTimeSeconds = timeSeconds_;
    context.previousTimeSeconds = timeSeconds_;
    context.durationSeconds = durationSeconds_;
    context.mode = mode;
    context.playbackRate = options_.playbackRate;
    context.playing = state_ == SequencePlaybackState::Playing;

    if (!bound_) {
        lastContext_ = context;
        return lastContext_;
    }

    const SequenceEvaluationReason pendingReason = pendingReason_;
    if (pendingReason != SequenceEvaluationReason::None) {
        context.reason = pendingReason;
        context.previousTimeSeconds = pendingPreviousTimeSeconds_;
        pendingReason_ = SequenceEvaluationReason::None;
        if (pendingReason == SequenceEvaluationReason::Seek || pendingReason == SequenceEvaluationReason::Stop) {
            context.currentTimeSeconds = timeSeconds_;
            context.playbackRate = EffectiveRate();
            context.holding = holdRemainingSeconds_ > 0.0f;
            lastContext_ = context;
            return lastContext_;
        }
    } else {
        context.reason = SequenceEvaluationReason::Tick;
    }

    if (state_ == SequencePlaybackState::Playing) {
        const float safeDeltaTime = std::isfinite(deltaTime) ? std::clamp(deltaTime, 0.0f, 0.25f) : 0.0f;
        context.previousTimeSeconds = timeSeconds_;
        AdvanceTime(safeDeltaTime);
        if (options_.playbackRate < 0.0f && timeSeconds_ <= 0.0f) {
            if (options_.loop) {
                const float overshoot = std::fmod(-timeSeconds_, durationSeconds_);
                timeSeconds_ = overshoot <= 1.0e-6f ? durationSeconds_ : durationSeconds_ - overshoot;
                ResetHold();
                context.reason = SequenceEvaluationReason::Loop;
                context.wrapped = true;
            } else if (options_.holdAtEnd) {
                timeSeconds_ = 0.0f;
                state_ = SequencePlaybackState::Paused;
                context.reason = SequenceEvaluationReason::Complete;
            } else {
                timeSeconds_ = 0.0f;
                state_ = SequencePlaybackState::Stopped;
                context.reason = SequenceEvaluationReason::Complete;
                context.completed = true;
            }
        } else if (timeSeconds_ >= durationSeconds_) {
            if (options_.loop) {
                timeSeconds_ = std::fmod(timeSeconds_, durationSeconds_);
                ResetHold();
                context.reason = SequenceEvaluationReason::Loop;
                context.wrapped = true;
            } else if (options_.holdAtEnd) {
                timeSeconds_ = durationSeconds_;
                state_ = SequencePlaybackState::Paused;
                context.reason = SequenceEvaluationReason::Complete;
            } else {
                timeSeconds_ = durationSeconds_;
                state_ = SequencePlaybackState::Stopped;
                context.reason = SequenceEvaluationReason::Complete;
                context.completed = true;
            }
        }
    }

    context.currentTimeSeconds = timeSeconds_;
    context.playing = state_ == SequencePlaybackState::Playing;
    context.playbackRate = EffectiveRate();
    context.holding = context.playing && holdRemainingSeconds_ > 0.0f;
    lastContext_ = context;
    return lastContext_;
}

bool SequencePlaybackCursor::IsBound() const noexcept { return bound_; }

SequencePlaybackState SequencePlaybackCursor::GetState() const noexcept { return state_; }

float SequencePlaybackCursor::GetTimeSeconds() const noexcept { return timeSeconds_; }

float SequencePlaybackCursor::GetDurationSeconds() const noexcept { return durationSeconds_; }

bool SequencePlaybackCursor::IsPlaying() const noexcept { return state_ == SequencePlaybackState::Playing; }

bool SequencePlaybackCursor::IsPaused() const noexcept { return state_ == SequencePlaybackState::Paused; }

void SequencePlaybackCursor::SetPendingReason(SequenceEvaluationReason reason, float previousTimeSeconds) noexcept {
    pendingReason_ = reason;
    pendingPreviousTimeSeconds_ = previousTimeSeconds;
    lastContext_.completed = false;
}

} // namespace HIKARI::SEQUENCER

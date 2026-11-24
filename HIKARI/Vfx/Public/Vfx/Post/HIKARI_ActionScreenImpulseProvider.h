#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "Core/Math/HIKARI_Math3D.h"
#include "RenderCore/Resources/HIKARI_RenderTextureView.h"
#include "Vfx/Post/HIKARI_PostCommon.h"

namespace HIKARI::POST {

// Frame-local hand-off of the combat screen distortion mask and the HDR
// accent. The provider never stores a pointer into a scene service.
// 画面波と演出の調色は 2026-11-24 に廃止した（描画側へ渡す元が無かった）。着色器の定数の配置は
// そのまま残し、波の数と調色の重みには常に 0 を書く。
class ActionScreenImpulseProvider final {
public:
    // CommonParams.user の 16 本（4 波 × 4）。着色器の定数の配置を保つための数で、波は常に 0。
    static constexpr uint32_t kMaximumWaveCount = 4u;

    struct CinematicGrade {
        float weight = 0.0f;
        float monochromeStrength = 0.0f;
        float chromaticSeparationPixels = 0.0f;
        float contrastStrength = 0.0f;
        float boostWeight = 0.0f;
        float boostEdgeIntensity = 0.0f;
        float boostEdgeWidth = 0.20f;
        float boostChromaticSeparationPixels = 0.0f;

        bool IsActive() const noexcept { return weight > 0.0f || (boostWeight > 0.0f && boostEdgeIntensity > 0.0f); }
    };

    // A frame-local texture supplied by the combat trail/impact renderer.
    // The producer owns the resource and its state transition; the post
    // pass copies this CPU SRV into its own frame-local descriptor heap and
    // never retains the view beyond the current resolve. The same value
    // contract is used for the distortion mask and the HDR accent.
    struct Mask {
        RENDER3D::RenderTextureView texture{};
        D3D12_CPU_DESCRIPTOR_HANDLE srvCpu{};
        uint64_t frameIndex = 0u;
        float strength = 0.85f;
        float blur = 1.0f;

        bool IsValid(uint64_t currentFrame) const noexcept {
            return frameIndex == currentFrame && texture.resource != nullptr && texture.IsSampleable() &&
                   srvCpu.ptr != 0u;
        }
    };

    struct DebugState {
        bool requested = false;
        bool providerReady = false;
        bool pipelineReady = false;
        bool executed = false;
        bool composited = false;
        bool failed = false;
        uint64_t frameIndex = 0u;
        uint32_t gfxFrameSlot = 0u;
        uint64_t submitFrameIndex = 0u;
        bool bypassed = false;
        bool maskProvided = false;
        bool maskCompatible = false;
        bool maskApplied = false;
        bool accentProvided = false;
        bool accentCompatible = false;
        bool accentApplied = false;
    };

    void BeginFrame(uint64_t frameIndex) noexcept {
        // Multiple presentation owners can touch the global post stack in
        // one host frame.  Beginning an already-open frame must therefore
        // be idempotent; clearing here used to silently erase a trail mask
        // submitted by an earlier render view.
        if (frameOpen_ && frameIndex_ == frameIndex) {
            return;
        }
        frameIndex_ = frameIndex;
        frameOpen_ = true;
        mask_ = {};
        accent_ = {};
        debugState_ = {};
        debugState_.frameIndex = frameIndex;
        debugState_.submitFrameIndex = frameIndex;
        debugState_.maskProvided = mask_.texture.resource != nullptr;
        debugState_.maskCompatible = mask_.IsValid(frameIndex);
        debugState_.accentProvided = accent_.texture.resource != nullptr;
        debugState_.accentCompatible = accent_.IsValid(frameIndex);
        debugState_.requested = mask_.IsValid(frameIndex) || accent_.IsValid(frameIndex);
    }

    void SubmitMask(const Mask& mask) noexcept {
        if (mask.frameIndex == 0u) {
            debugState_.maskProvided = debugState_.maskProvided || mask.texture.resource != nullptr;
            debugState_.maskCompatible = false;
            return;
        }
        if (!frameOpen_) {
            BeginFrame(mask.frameIndex);
        } else if (frameIndex_ != mask.frameIndex) {
            debugState_.maskProvided = debugState_.maskProvided || mask.texture.resource != nullptr;
            debugState_.maskCompatible = mask_.IsValid(frameIndex_);
            return;
        }
        Mask sanitized = mask;
        sanitized.strength = std::clamp(std::isfinite(sanitized.strength) ? sanitized.strength : 0.85f, 0.0f, 4.0f);
        sanitized.blur = std::clamp(std::isfinite(sanitized.blur) ? sanitized.blur : 1.0f, 0.0f, 8.0f);
        debugState_.maskProvided = debugState_.maskProvided || sanitized.texture.resource != nullptr;
        if (!sanitized.IsValid(frameIndex_)) {
            // A secondary view must not erase a valid primary-view mask
            // with an empty or stale handoff in the same host frame.
            debugState_.maskCompatible = mask_.IsValid(frameIndex_);
            return;
        }
        if (mask_.IsValid(frameIndex_) && mask_.texture.resource == sanitized.texture.resource) {
            mask_.strength = (std::max)(mask_.strength, sanitized.strength);
            mask_.blur = (std::max)(mask_.blur, sanitized.blur);
        } else {
            mask_ = sanitized;
        }
        debugState_.maskCompatible = true;
        debugState_.requested = true;
    }

    void SubmitMask(const RENDER3D::RenderTextureView& texture, D3D12_CPU_DESCRIPTOR_HANDLE srvCpu, uint64_t frameIndex,
                    float strength = 0.85f, float blur = 1.0f) noexcept {
        Mask mask{};
        mask.texture = texture;
        mask.srvCpu = srvCpu;
        mask.frameIndex = frameIndex;
        mask.strength = strength;
        mask.blur = blur;
        SubmitMask(mask);
    }

    void SubmitAccent(const Mask& accent) noexcept {
        if (accent.frameIndex == 0u) {
            debugState_.accentProvided = debugState_.accentProvided || accent.texture.resource != nullptr;
            debugState_.accentCompatible = false;
            return;
        }
        if (!frameOpen_) {
            BeginFrame(accent.frameIndex);
        } else if (frameIndex_ != accent.frameIndex) {
            debugState_.accentProvided = debugState_.accentProvided || accent.texture.resource != nullptr;
            debugState_.accentCompatible = accent_.IsValid(frameIndex_);
            return;
        }
        Mask sanitized = accent;
        sanitized.strength = std::clamp(std::isfinite(sanitized.strength) ? sanitized.strength : 1.0f, 0.0f, 8.0f);
        sanitized.blur = std::clamp(std::isfinite(sanitized.blur) ? sanitized.blur : 1.0f, 0.0f, 8.0f);
        debugState_.accentProvided = debugState_.accentProvided || sanitized.texture.resource != nullptr;
        if (!sanitized.IsValid(frameIndex_)) {
            debugState_.accentCompatible = accent_.IsValid(frameIndex_);
            return;
        }
        if (accent_.IsValid(frameIndex_) && accent_.texture.resource == sanitized.texture.resource) {
            accent_.strength = (std::max)(accent_.strength, sanitized.strength);
            accent_.blur = (std::max)(accent_.blur, sanitized.blur);
        } else {
            accent_ = sanitized;
        }
        debugState_.accentCompatible = true;
        debugState_.requested = true;
    }

    void SubmitAccent(const RENDER3D::RenderTextureView& texture, D3D12_CPU_DESCRIPTOR_HANDLE srvCpu,
                      uint64_t frameIndex, float strength = 1.0f, float blur = 0.0f) noexcept {
        Mask accent{};
        accent.texture = texture;
        accent.srvCpu = srvCpu;
        accent.frameIndex = frameIndex;
        accent.strength = strength;
        accent.blur = blur;
        SubmitAccent(accent);
    }

    bool IsCurrent(uint64_t frameIndex) const noexcept {
        return frameIndex_ == frameIndex && (mask_.IsValid(frameIndex) || accent_.IsValid(frameIndex));
    }

    uint64_t GetFrameIndex() const noexcept { return frameIndex_; }
    const Mask& GetMask() const noexcept { return mask_; }
    const Mask& GetAccent() const noexcept { return accent_; }

    void ApplyParams(CommonParams& params) const noexcept {
        // 波は廃止した。着色器は gCombo（波の数）と各波の active（user[波 * 4].w）で波を飛ばすので、どちらも 0 にする。
        params.combo = 0.0f;
        for (uint32_t index = 0u; index < kMaximumWaveCount * 4u; ++index) {
            params.user[index] = {};
        }
        // Mask controls live in the padding lanes. Negative pad0 disables the
        // mask; non-negative pad0 carries strength and pad1 carries blur.
        params.pad0 = mask_.IsValid(frameIndex_) ? mask_.strength : -1.0f;
        params.pad1 = mask_.IsValid(frameIndex_) ? mask_.blur : 0.0f;
    }

    DebugState& MutableDebugState() noexcept { return debugState_; }
    const DebugState& GetDebugState() const noexcept { return debugState_; }

private:
    uint64_t frameIndex_ = 0u;
    bool frameOpen_ = false;
    Mask mask_{};
    Mask accent_{};
    DebugState debugState_{};
};

} // namespace HIKARI::POST

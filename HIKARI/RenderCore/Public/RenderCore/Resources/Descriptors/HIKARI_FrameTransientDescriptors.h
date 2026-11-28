#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <d3d12.h>

#include "Gfx/HIKARI_GfxContext.h"
#include "Gfx/HIKARI_GpuBufferRange.h"

// 一フレームだけ使う記述子（着色器から見える堆の末尾近く、GFX::DESCRIPTOR::kFrameTransientDescriptorBegin から）。
// フレームの枠（GFX::kFrameResourceCount）ごとに一区画を持ち、退役 fence の序号が進んだ時にその枠の区画を先頭から
// 使い直す（前にその枠を使ったフレームの GPU の仕事が終わったことを fence で確かめてから）。後ろへ足すだけなので、
// 同じフレームの先の命令が読む記述子を書き換えない。同じフレームの視図（編集器の視口・預覧・截取）は同じ区画を続けて使う。
// 返した句柄はこのフレームと次のフレームまで読める。それより長く持つ記述子は RenderResourceDescriptorPool を使う。
namespace HIKARI::RENDER3D {

enum class FrameTransientDescriptorUser : uint8_t {
    Mesh,
    ToneMapping,
    PostChain,
    MotionBlur,
    Fluid,
    Other,
    Count,
};
inline constexpr size_t kFrameTransientDescriptorUserCount = static_cast<size_t>(FrameTransientDescriptorUser::Count);
// 色調整と後処理の連鎖だけが使える区画の末尾の数。網格などが区画を埋めても画面の最後の解決は落とさない。
inline constexpr uint32_t kFrameTransientCriticalReserve = 64u;

const char* FrameTransientDescriptorUserName(FrameTransientDescriptorUser user) noexcept;

struct FrameTransientDescriptorSpan {
    uint32_t first = UINT32_MAX;
    uint32_t count = 0u;
    D3D12_CPU_DESCRIPTOR_HANDLE cpuFirst{};
    D3D12_GPU_DESCRIPTOR_HANDLE gpuFirst{};
    UINT stride = 0u;

    explicit operator bool() const noexcept { return count != 0u; }
    D3D12_CPU_DESCRIPTOR_HANDLE Cpu(uint32_t index) const noexcept {
        return {cpuFirst.ptr + static_cast<SIZE_T>(stride) * index};
    }
    D3D12_GPU_DESCRIPTOR_HANDLE Gpu(uint32_t index) const noexcept {
        return {gpuFirst.ptr + static_cast<UINT64>(stride) * index};
    }
    uint32_t Index(uint32_t index) const noexcept { return first + index; }
};

struct FrameTransientDescriptorStats {
    bool ready = false;
    uint64_t frameSerial = 0u;
    uint32_t frameSlot = 0u;
    uint32_t capacityPerFrame = 0u;
    uint32_t criticalReserve = 0u;
    uint32_t used = 0u;
    uint32_t lastFrameUsed = 0u;
    uint32_t peakUsed = 0u;
    uint32_t failedThisFrame = 0u;
    uint32_t lastFrameFailed = 0u;
    uint32_t failedTotal = 0u;
    // 前のフレームの序号の文脈で頼まれた数（今のフレームの区画から渡している）。
    uint32_t staleRequests = 0u;
    // 枠を使い直す時に、前にその枠を使ったフレームの fence がまだ終わっていなかった数（そのフレームは渡さない）。
    uint32_t blockedResets = 0u;
    std::array<uint32_t, kFrameTransientDescriptorUserCount> usedByUser{};
    std::array<uint32_t, kFrameTransientDescriptorUserCount> lastFrameUsedByUser{};
};

// graphics の退役 fence の序号が今までより大きければ、そのフレームの枠の区画を使い直す。小さいか同じなら何もしない。
// RenderResourceDescriptorPool の文脈更新（毎フレームと試験）から呼ばれる。
void BeginFrameTransientDescriptors(const GFX::Context& graphics) noexcept;
// 今のフレームの区画から連続 count 個。取れなければ空（operator bool が偽）。graphics は堆と device の確かめに使う。
FrameTransientDescriptorSpan AllocateFrameTransientDescriptors(const GFX::Context& graphics, uint32_t count,
                                                               FrameTransientDescriptorUser user) noexcept;
// range の SRV（stride 0 は ByteAddressBuffer）の堆の番号。同じフレームで同じ範囲を何度頼んでも一つだけ作る。
// 作れなければ UINT32_MAX。
uint32_t AcquireFrameTransientBufferSrv(const GFX::Context& graphics, const GFX::GpuBufferRange& range,
                                        FrameTransientDescriptorUser user) noexcept;
FrameTransientDescriptorStats GetFrameTransientDescriptorStats() noexcept;
void ShutdownFrameTransientDescriptors() noexcept;

} // namespace HIKARI::RENDER3D

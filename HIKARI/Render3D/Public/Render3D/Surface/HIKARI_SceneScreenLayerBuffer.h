#pragma once

#include <array>
#include <d3d12.h>
#include <wrl/client.h>
#include "Gfx/HIKARI_GfxContext.h"
#include "RenderCore/Resources/HIKARI_RenderResourcePool.h"
#include "RenderCore/Resources/HIKARI_RenderTextureView.h"

namespace HIKARI::RENDER3D::SURFACE {

// 屏幕深度层：模块の着色の類が前向き不透明の前に、自分の面を最大 4 層へ書く（類が層を決める。角色・頭髪・顔など）。
// 各通道 = その層で最も近い面の 1/視深度（MAX で混ぜる。0 = その画素に層の面が無い）。描画の解像度・揺らしは前向きと
// 同じ。視点ごとに一つ持つ：主の視点は ScreenSpaceRuntimeState、編集器の交互の視点（工具の預覧・capture_views）は
// その視点の状態。反射探针と場面の捕獲は持たない（索引表の screenLayersValid が 0 で、類は空の層を読む）。保管だけを
// 所有し、描くのは描画の側。
class SceneScreenLayerBuffer final {
public:
    SceneScreenLayerBuffer() = default;
    SceneScreenLayerBuffer(const SceneScreenLayerBuffer&) = delete;
    SceneScreenLayerBuffer& operator=(const SceneScreenLayerBuffer&) = delete;
    // 1/視深度を半精度で持つ（2 m で約 1 mm、5 m で約 2.5 mm の分解能。帯域は 32 位の半分）。
    static constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
    // enabled = この帧に層を書く面がある。false の時は前の保管を（GPU が使い終わってから）手放す。
    bool Ensure(const GFX::Context& graphics, uint32_t width, uint32_t height, bool enabled);
    // 0 で消して描画先にする（深度は使わない。視口は呼び出し側）。
    bool BeginWrite(ID3D12GraphicsCommandList* commands);
    void EndWrite(ID3D12GraphicsCommandList* commands, bool succeeded);
    void Release();
    D3D12_CPU_DESCRIPTOR_HANDLE GetRtv() const { return rtv_; }
    // この帧に書けた時だけ有効（無効なら読む側は全 0 の代わりを使う）。層を書かなかった帧（描くものが無く管線が
    // 早く抜けた帧など）は前の帧の中身を返さない。
    RenderTextureView GetView() const;
    uint32_t GetWidth() const { return width_; }
    uint32_t GetHeight() const { return height_; }
    uint64_t GetWorkingSetBytes() const { return workingSetBytes_; }

private:
    bool PublishDescriptor(const GFX::Context& graphics);
    void Discard(bool releaseDescriptors, bool completed = false);
    void Transition(ID3D12GraphicsCommandList* commands, D3D12_RESOURCE_STATES nextState);

    Microsoft::WRL::ComPtr<ID3D12Resource> texture_{};
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> rtvHeap_{};
    D3D12_CPU_DESCRIPTOR_HANDLE rtv_{};
    std::array<RenderResourceView, GFX::kFrameResourceCount> srvs_{};
    std::array<uint64_t, GFX::kFrameResourceCount> descriptorGenerations_{};
    GFX::Context context_{};
    uint64_t generation_ = 0;
    uint64_t lastRetireFence_ = 0, workingSetBytes_ = 0;
    // 層を書き終えた帧の番号（TIME::GetFrameContext().frameIndex）。
    uint64_t writtenFrame_ = 0;
    uint32_t width_ = 0, height_ = 0, frameSlot_ = 0;
    D3D12_RESOURCE_STATES state_ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    bool ready_ = false, written_ = false;
};

} // namespace HIKARI::RENDER3D::SURFACE

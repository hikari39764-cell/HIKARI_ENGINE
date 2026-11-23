#pragma once

#include <d3d12.h>
#include <wrl/client.h>

namespace HIKARI::MESHRENDERER {

// 網格図形の根签名（網格着色器の全通路が使う）。
struct MeshPipelineStore {
    Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSig;
    // モジュールの面（HIKARI/Project/RenderSurface.h、着色器はモジュールが持つ）。番号と予算は同じで、次の三つの型だけ違う：
    // JointPalette -> t0 space10、MeshletVisibleRanges -> b3、ClusterGeometryPool -> t1..t4 space10。
    // MeshletOcclusionDepth は場面の加速構造（t0 space11）で、ScreenSpaceTraceControl と ShadowCB は全段から読める。
    Microsoft::WRL::ComPtr<ID3D12RootSignature> surfaceExtensionRootSig;
};

bool InitializeMeshRootSignatures(ID3D12Device* device, MeshPipelineStore& store);
inline ID3D12RootSignature* GetStaticRootSignature(MeshPipelineStore& store) { return store.rootSig.Get(); }

} // namespace HIKARI::MESHRENDERER

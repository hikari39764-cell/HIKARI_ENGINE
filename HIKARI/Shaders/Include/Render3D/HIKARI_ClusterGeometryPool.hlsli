#ifndef HIKARI_CLUSTER_GEOMETRY_POOL_INCLUDED
#define HIKARI_CLUSTER_GEOMETRY_POOL_INCLUDED

#include "Include/Contracts/HIKARI_ShaderResourceBindings.hlsli"

// 簇の幾何の池は記述子の堆の決まった位置にある（GFX::DESCRIPTOR）。根に記述子の表を置かず、堆から直接引く
// （SM 6.6 の ResourceDescriptorHeap）。添字の書き方は配列だった時と同じ：gClusterGeometryPool[池の中の番号]。
// NonUniformResourceIndex は呼ぶ側で付ける。
struct HikariClusterGeometryPoolView
{
    ByteAddressBuffer operator[](uint poolIndex)
    {
        ByteAddressBuffer buffer = ResourceDescriptorHeap[HIKARI_SHADER_CLUSTER_GEOMETRY_SRV_BEGIN + poolIndex];
        return buffer;
    }
};

static const HikariClusterGeometryPoolView gClusterGeometryPool;

#endif

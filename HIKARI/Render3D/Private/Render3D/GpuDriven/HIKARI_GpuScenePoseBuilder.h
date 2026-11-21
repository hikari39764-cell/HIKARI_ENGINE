#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "Render3D/GpuDriven/HIKARI_GpuSceneSurfaceRecord.h"

namespace HIKARI::RENDER3D::GPUDRIVEN {

// 物体ごとの変形の入力（骨格の行列、形態目標の重み）を組む。GPU 側は変形の上傳区で
// [関節行列 …][形態目標の重みの塊] の順に読む（HIKARI_GpuDrivenSkinning.hlsli）。
class GpuScenePoseBuilder final {
public:
    const std::vector<MATH::Mat4>* ResolveJointPalette(const GpuSceneSurfaceRecord& record);
    // 形態目標の重みの塊（行列 1 つ＝64 B 単位）。uint の列：[形態目標の表面の数 n][表面ごとの（重みの byte 位置、
    // 目標の数）× n][重み …]。位置は塊の先頭から。資産に形態目標の表面が無いか、重みが全て 0 なら false。
    // 重みは物体の形態目標の重み（表情・形態目標の設定を解いたもの）、無ければ網格の既定の重み（glTF の mesh.weights）。
    static bool BuildMorphWeightBlock(const GpuSceneSurfaceRecord& record, std::vector<MATH::Mat4>& outBlock);
    // 面自身が簇几何の形態目標の表面か。
    static bool IsMorphTargetSurface(const GpuSceneSurfaceRecord& record);

private:
    struct PoseEntry {
        RUNTIME::SceneRenderObjectId objectId{};
        uint64_t objectVersion = 0;
        const ModelAsset* model = nullptr;
        std::vector<MATH::Mat4> localNodeGlobals{};
        std::unordered_map<int, std::vector<MATH::Mat4>> palettesBySkin{};
    };

    PoseEntry* ResolvePoseEntry(const GpuSceneSurfaceRecord& record);

    std::vector<PoseEntry> entries_{};
};

} // namespace HIKARI::RENDER3D::GPUDRIVEN

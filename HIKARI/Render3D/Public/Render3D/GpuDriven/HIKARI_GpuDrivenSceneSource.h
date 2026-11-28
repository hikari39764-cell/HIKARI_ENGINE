#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "Core/Math/HIKARI_Math3D.h"
#include "Render3D/GpuDriven/HIKARI_GpuDrivenFrame.h"
#include "Render3D/GpuDriven/HIKARI_GpuSceneJointPaletteSnapshot.h"
#include "Render3D/Runtime/HIKARI_SceneSurfaceFloatPool.h"
#include "Render3D/Runtime/HIKARI_SurfaceGpuScene.h"
#include "Render3D/Water/HIKARI_WaterSurfaceGpuData.h"
#include "Vfx/Common/HIKARI_FxTypes.h"

namespace HIKARI::RENDER3D::GPUDRIVEN {

struct GpuSceneDirtyRange {
    uint32_t firstInstance = 0;
    uint32_t instanceCount = 0;

    bool IsValid() const { return instanceCount != 0u; }
};

struct GpuSceneSurfaceRecord;
struct MassGpuSceneSource;

struct GpuDrivenPassSource {
    const std::vector<RUNTIME::SurfaceGpuSceneInstance>* instances = nullptr;
    const std::vector<RUNTIME::SurfaceGpuSceneMaterialSource>* materialSources = nullptr;
    // GPU scene の常駐範囲。CPU 側 view は upload/material patch 用の補助に留める。
    uint32_t gpuSceneBaseIndex = 0;
    uint32_t gpuSceneInstanceCount = 0;
    bool clusterEligible = false;
    std::vector<GpuSceneDirtyRange> dirtyRanges{};

    void Reset();
    bool HasPrimaryGpuSceneRange() const;
    bool HasPrimaryGpuSceneInstances() const;
    bool HasGpuSceneRange() const;
    bool HasGpuSceneInstances() const;
    bool HasDirtyGpuSceneRanges() const;
    GpuDrivenPassBuildInput ToFrameBuildInput() const;
};

struct GpuDrivenSceneSource {
    std::array<GpuDrivenPassSource, kGpuDrivenPassCount> passes{};
    // Scene registry の全 surface。View の culling/描画 route に依存しない
    // RT/GI 入力とし、CPU scene をもう一つ複製しない。
    const std::vector<GpuSceneSurfaceRecord>* surfaceRecords = nullptr;
    GpuSceneJointPaletteSnapshotPtr meshShaderJointPalettes{};
    const std::vector<WATER::WaterSurfaceGpuData>* waterSurfaceGpuData = nullptr;
    // 材質 program の面と模块の着色の類の面がある光の分割（RUNTIME::FORWARD_LIGHTING_PARTITION）。0 なら Forward は
    // その類の PSO を dispatch しない。
    uint32_t materialProgramLighting = 0u;
    uint32_t moduleShadingLighting = 0u;
    RUNTIME::SurfaceFeatureFloatPoolSource surfaceFeatureFloats{};
    const MassGpuSceneSource* mass = nullptr;
    uint64_t layoutVersion = 0;
    uint64_t sourceVersion = 0;
    uint64_t dirtyBaseSourceVersion = 0;
    size_t sourceInstanceCount = 0;
    uint32_t sourceRecordCount = 0;

    void Reset();
    GpuDrivenPassSource& GetPass(GpuDrivenPassKind passKind);
    const GpuDrivenPassSource& GetPass(GpuDrivenPassKind passKind) const;
    bool HasAnyGpuSceneRanges() const;
    bool HasAnyGpuSceneInstances() const;
    bool HasAnyDirtyGpuSceneRanges() const;
    bool HasMassInstances() const;
    size_t CountGpuSceneInstances() const;
};

GpuDrivenFrameBuildInput BuildGpuDrivenFrameInput(const GpuDrivenSceneSource& source);

} // namespace HIKARI::RENDER3D::GPUDRIVEN

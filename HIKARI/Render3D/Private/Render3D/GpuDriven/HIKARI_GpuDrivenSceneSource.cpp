#include "Render3D/GpuDriven/HIKARI_GpuDrivenSceneSource.h"

#include "Render3D/GpuDriven/HIKARI_GpuSceneSurfaceRecord.h"
#include "Render3D/GpuDriven/HIKARI_MassGpuScene.h"

namespace HIKARI::RENDER3D::GPUDRIVEN {

void GpuDrivenPassSource::Reset() {
    instances = nullptr;
    materialSources = nullptr;
    gpuSceneBaseIndex = 0;
    gpuSceneInstanceCount = 0;
    clusterEligible = false;
    dirtyRanges.clear();
}

bool GpuDrivenPassSource::HasPrimaryGpuSceneRange() const { return gpuSceneInstanceCount != 0u; }

bool GpuDrivenPassSource::HasPrimaryGpuSceneInstances() const { return instances != nullptr && !instances->empty(); }

bool GpuDrivenPassSource::HasGpuSceneRange() const { return HasPrimaryGpuSceneRange(); }

bool GpuDrivenPassSource::HasGpuSceneInstances() const { return HasPrimaryGpuSceneInstances(); }

bool GpuDrivenPassSource::HasDirtyGpuSceneRanges() const {
    for (const GpuSceneDirtyRange& range : dirtyRanges) {
        if (range.IsValid()) {
            return true;
        }
    }
    return false;
}

GpuDrivenPassBuildInput GpuDrivenPassSource::ToFrameBuildInput() const {
    GpuDrivenPassBuildInput input{};
    input.instances = instances;
    input.gpuSceneBaseIndex = gpuSceneBaseIndex;
    input.gpuSceneInstanceCount = gpuSceneInstanceCount;
    input.clusterEligible = clusterEligible;
    return input;
}

void GpuDrivenSceneSource::Reset() {
    surfaceRecords = nullptr;
    for (GpuDrivenPassSource& pass : passes) {
        pass.Reset();
    }
    meshShaderJointPalettes.reset();
    waterSurfaceGpuData = nullptr;
    materialProgramLighting = 0u;
    moduleShadingLighting = 0u;
    surfaceFeatureFloats = {};
    mass = nullptr;
    layoutVersion = 0;
    sourceVersion = 0;
    dirtyBaseSourceVersion = 0;
    sourceInstanceCount = 0;
    sourceRecordCount = 0;
}

GpuDrivenPassSource& GpuDrivenSceneSource::GetPass(GpuDrivenPassKind passKind) { return passes[ToPassIndex(passKind)]; }

const GpuDrivenPassSource& GpuDrivenSceneSource::GetPass(GpuDrivenPassKind passKind) const {
    return passes[ToPassIndex(passKind)];
}

bool GpuDrivenSceneSource::HasAnyGpuSceneRanges() const {
    for (const GpuDrivenPassSource& pass : passes) {
        if (pass.HasGpuSceneRange()) {
            return true;
        }
    }
    return false;
}

bool GpuDrivenSceneSource::HasAnyGpuSceneInstances() const { return HasAnyGpuSceneRanges() || HasMassInstances(); }

bool GpuDrivenSceneSource::HasAnyDirtyGpuSceneRanges() const {
    for (const GpuDrivenPassSource& pass : passes) {
        if (pass.HasDirtyGpuSceneRanges()) {
            return true;
        }
    }
    return false;
}

bool GpuDrivenSceneSource::HasMassInstances() const { return mass != nullptr && mass->HasInstances(); }

size_t GpuDrivenSceneSource::CountGpuSceneInstances() const {
    if (sourceInstanceCount != 0u) {
        return sourceInstanceCount;
    }

    size_t count = 0;
    for (const GpuDrivenPassSource& pass : passes) {
        if (pass.HasGpuSceneRange()) {
            count += pass.gpuSceneInstanceCount;
        }
    }
    return count;
}

GpuDrivenFrameBuildInput BuildGpuDrivenFrameInput(const GpuDrivenSceneSource& source) {
    GpuDrivenFrameBuildInput input{};
    for (size_t i = 0; i < kGpuDrivenPassCount; ++i) {
        input.passes[i] = source.passes[i].ToFrameBuildInput();
    }
    return input;
}

} // namespace HIKARI::RENDER3D::GPUDRIVEN

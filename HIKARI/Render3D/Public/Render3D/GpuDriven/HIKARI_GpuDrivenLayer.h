#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <d3d12.h>

#include "Core/Math/HIKARI_Math3D.h"
#include "Render3D/GpuDriven/Backend/HIKARI_GeometryBackendContext.h"
#include "Render3D/GpuDriven/HIKARI_GpuDrivenFrameContext.h"
#include "Render3D/GpuDriven/HIKARI_GpuDrivenProducer.h"
#include "Render3D/GpuDriven/HIKARI_GpuDrivenSceneSource.h"
#include "Render3D/GpuDriven/HIKARI_SurfaceGpuSceneFrameBuffer.h"
#include "Render3D/GpuDriven/HIKARI_MassGpuSceneFrameBuffer.h"
#include "Render3D/Runtime/HIKARI_SceneSurfaceFloatPoolGpuBuffer.h"
#include "Render3D/Water/HIKARI_WaterSurfaceGpuFrameBuffer.h"

namespace HIKARI::RENDER3D::GPUDRIVEN {

struct GpuDrivenSceneSource;
class IGpuDrivenProducer;

struct GpuDrivenSceneResidency {
    bool resident = false;
    uint64_t layoutVersion = 0;
    uint64_t sourceVersion = 0;
    size_t instanceCount = 0;

    void Reset();
};

struct GpuDrivenSceneUploadStats {
    size_t sourceInstanceCount = 0;
    bool sceneResident = false;
    bool reusedResidentFrame = false;
    bool patchedDirtyRanges = false;
    bool uploadedFullScene = false;
    std::array<uint32_t, kGpuDrivenPassCount> passInstanceCounts{};
    SurfaceGpuSceneFrameBufferStats bufferStats{};
    MassGpuSceneFrameBufferStats massBufferStats{};
    bool massSceneResident = false;
    bool waterSurfaceDataResident = false;
};

struct GpuDrivenSceneUploadDesc {
    ID3D12GraphicsCommandList* commandList = nullptr;
    GpuDrivenSceneResidency* residency = nullptr;
    const uint32_t* materialSlotBySourceRecord = nullptr;
    size_t materialSourceRecordCount = 0;
    uint64_t materialBindingVersion = 0;
    const uint32_t* massMaterialSlotBySourceRecord = nullptr;
    size_t massMaterialSourceRecordCount = 0u;
    uint64_t massMaterialBindingVersion = 0u;
    uint32_t frameIndex = 0;
    bool allowDirtyRangePatching = true;
};

class GpuDrivenLayer final {
public:
    bool Initialize(ID3D12Device* device, ID3D12RootSignature* staticRootSignature, UINT rootConstantParameterIndex,
                    UINT rootConstantCount);

    void Attach(SurfaceGpuSceneFrameBuffer* sceneBuffer, MassGpuSceneFrameBuffer* massSceneBuffer,
                IGpuDrivenProducer* producer,
                WATER::WaterSurfaceGpuFrameBuffer* waterSurfaceBuffer = nullptr,
                RUNTIME::SceneSurfaceFloatPoolGpuBuffer* surfaceFeatureFloatBuffer = nullptr);

    void ResetFrame();
    bool BeginFrame(const GpuDrivenSceneSource* source);
    const GpuDrivenSceneUploadStats& UploadSceneFrame(const GpuDrivenSceneUploadDesc& desc);
    void UploadSurfaceGpuSceneFrame(uint32_t instanceCount, uint32_t opaqueBaseIndex, uint32_t depthPrepassBaseIndex,
                                    uint32_t depthAwareBaseIndex, uint32_t transparentBaseIndex,
                                    uint32_t shadowBaseIndex, bool sceneResident);
    bool CommitSurfaceGpuSceneMaterialFrame(ID3D12GraphicsCommandList* commandList);
    void ImportProducerOutput(const GpuDrivenProducerFrameOutput& output);
    void SetBackendAvailability(const GpuDrivenBackendAvailability& availability);
    void BuildCommandBuffers();

    bool IsMeshShaderConsumable(GpuDrivenPassKind pass) const;
    bool IsPassGpuReady(GpuDrivenPassKind pass) const;
    GeometryBackendContext BuildGeometryBackendContext(ID3D12GraphicsCommandList* commandList,
                                                       GpuDrivenPassKind pass) const;

    const GpuDrivenPassExecutionState& GetPassExecutionState(GpuDrivenPassKind pass) const;
    const GpuDrivenFrameContext& GetFrameContext() const;
    const GpuDrivenDrawCommandStream& GetDrawCommandStream() const;
    const GpuDrivenSceneUploadStats& GetSceneUploadStats() const;

private:
    struct SceneUploadDelta {
        uint64_t baseVersion = 0;
        uint64_t sourceVersion = 0;
        std::array<std::vector<GpuSceneDirtyRange>, kGpuDrivenPassCount> ranges{};
    };
    struct SceneUploadHistory {
        uintptr_t sourceIdentity = 0;
        uint64_t layoutVersion = 0;
        uint64_t sourceVersion = 0;
        size_t instanceCount = 0;
        std::vector<SceneUploadDelta> deltas{};
    };
    SceneUploadHistory sceneUploadHistory_{};
    void TrackSceneUploadDelta(const GpuDrivenSceneSource& source, uintptr_t sourceIdentity, size_t instanceCount);
    bool PatchSceneUploadHistory(const GpuDrivenSceneSource& source, uintptr_t sourceIdentity, size_t instanceCount);

    SurfaceGpuSceneFrameBuffer* sceneBuffer_ = nullptr;
    MassGpuSceneFrameBuffer* massSceneBuffer_ = nullptr;
    WATER::WaterSurfaceGpuFrameBuffer* waterSurfaceBuffer_ = nullptr;
    RUNTIME::SceneSurfaceFloatPoolGpuBuffer* surfaceFeatureFloatBuffer_ = nullptr;
    IGpuDrivenProducer* producer_ = nullptr;
    const GpuDrivenSceneSource* frameSource_ = nullptr;
    GpuDrivenFrameContext frameContext_{};
    GpuDrivenSceneUploadStats sceneUploadStats_{};

    void InitializePassExecutionStates(const GpuDrivenSceneSource* source);
    void RefreshPassExecutionStates();
    void RebuildDrawCommandStream();
};

} // namespace HIKARI::RENDER3D::GPUDRIVEN

#ifndef HIKARI_WATER_SURFACE_PARAMS_INCLUDED
#define HIKARI_WATER_SURFACE_PARAMS_INCLUDED

#include "Include/Math/HIKARI_FiniteMath.hlsli"

static const uint HIKARI_WATER_SURFACE_GPU_SCHEMA_VERSION = 6u;
static const uint HIKARI_WATER_SURFACE_GPU_FLAG_ENABLED = 1u << 0;
static const uint HIKARI_WATER_SURFACE_GPU_FLAG_CAMERA_CENTERED_OCEAN = 1u << 1;
static const uint HIKARI_WATER_SURFACE_WAVE_COUNT = 4u;
static const float HIKARI_WATER_TIME_WRAP_SECONDS = 4096.0f;
static const float HIKARI_WATER_MAXIMUM_HORIZONTAL_SLOPE = 0.92f;
static const float HIKARI_WATER_SHADING_ANIME_SUMMER = 0.0f;
static const float HIKARI_WATER_SHADING_REALISTIC_CLEAR_SUMMER = 1.0f;
// 任意の FFT 頻譜は carrier の上に足す有界な残差。sampler がこの範囲へ丸める。
static const float HIKARI_WATER_SPECTRUM_RESIDUAL_WEIGHT = 0.42f;
static const float HIKARI_OCEAN_SPECTRUM_MAX_HORIZONTAL_DISPLACEMENT = 1.75f;
static const float HIKARI_OCEAN_SPECTRUM_MAX_VERTICAL_DISPLACEMENT = 2.5f;
static const float HIKARI_WATER_SPECTRUM_MAX_HORIZONTAL_SCALE = 1.35f;

// C++ 側の WaterSurfaceWaveGpuData / WaterSurfaceGpuData と同一 layout。
// 波向き、波数、角周波数は scene snapshot から CPU で一度だけ計算する。
struct HikariWaterSurfaceWaveGpuData
{
    // (direction.x, direction.y, amplitude, waveNumber)
    float4 directionAmplitudeWaveNumber;
    // (angularFrequency, steepness, reserved, reserved)
    float4 angularFrequencySteepness;
};

struct HikariWaterSurfaceGpuData
{
    // (schemaVersion, flags, waveCount, recordCount)
    // recordCount は index 0 sentinel のみが保持する。
    uint4 header;
    // (timeScale, choppiness, shadingModel, microWaveStrength)
    float4 surfaceParams;
    // (depthTransmittance.rgb, foamAmount)
    float4 depthTransmittanceFoam;
    // (scatteringColor.rgb, absorptionDistance)
    float4 scatteringAbsorption;
    // (foamColor.rgb, surfaceRoughness)
    float4 foamRoughness;
    // (coverageResolution, shallowClearDepth, shallowBlendDepth,
    //  shallowGraphicWeight)
    float4 coverageParams;
    // (reflectionStrength, sunGlintStrength, glintDensity, glintFlowSpeed)
    float4 reflectionParams;
    // (ribbonWidth, directSunStrength, transmissionStrength, shadowStrength)
    float4 ribbonEnergyParams;
    // (windDirectionRadians, windSpeed, shortWaveStrength, capillaryStrength)
    float4 microWaveParams;
    // (authored center X/Z, authored half extent X/Z)
    float4 geometryParams;
    HikariWaterSurfaceWaveGpuData waves[HIKARI_WATER_SURFACE_WAVE_COUNT];
};

// 面の機能の記録。index 0 は常に無効な中立 sentinel。
#include "Include/Render3D/HIKARI_MeshPassResources.hlsli"
#if defined(HIKARI_BINDLESS_MESH_PASS)
HIKARI_MESH_PASS_RESOURCE(StructuredBuffer<HikariWaterSurfaceGpuData>, HikariMeshPassWaterSurfaceData,
                          surfaceFeatureData)
#define gWaterSurfaceData HikariMeshPassWaterSurfaceData()
#else
StructuredBuffer<HikariWaterSurfaceGpuData> gWaterSurfaceData : register(t0, space7);
#endif

struct HikariWaterWaveParams
{
    float2 direction;
    float amplitude;
    float waveNumber;
    float angularFrequency;
    float steepness;
};

struct HikariWaterSurfaceParams
{
    float timeScale;
    float choppiness;
    float shadingModel;
    float microWaveStrength;
    float reflectionStrength;
    float sunGlintStrength;
    float glintDensity;
    float glintFlowSpeed;
    float ribbonWidth;
    float windDirectionRadians;
    float windSpeed;
    float shortWaveStrength;
    float capillaryStrength;
    float directSunStrength;
    float transmissionStrength;
    float shadowStrength;
    bool cameraCenteredOcean;
    float2 authoredCenterXZ;
    float2 authoredHalfExtentXZ;
    float3 depthTransmittance;
    float foamAmount;
    float3 scatteringColor;
    float absorptionDistance;
    float3 foamColor;
    float surfaceRoughness;
    uint waveCount;
    uint liquidCoverageOffset;
    uint coverageResolution;
    float shallowClearDepth;
    float shallowBlendDepth;
    float shallowGraphicWeight;
    HikariWaterWaveParams waves[HIKARI_WATER_SURFACE_WAVE_COUNT];
};

struct HikariWaterSurfaceEvaluation
{
    float3 positionLocal;
    float3 normalLocal;
    float3 velocityLocal;
    float compression;
    float horizontalJacobian;
};

HikariWaterSurfaceParams HikariBuildNeutralWaterSurfaceParams()
{
    HikariWaterSurfaceParams p = (HikariWaterSurfaceParams)0;
    p.depthTransmittance = 1.0f.xxx;
    p.foamColor = 1.0f.xxx;
    p.absorptionDistance = 1.0f;
    p.surfaceRoughness = 1.0f;
    p.directSunStrength = 1.0f;
    p.transmissionStrength = 1.0f;
    p.shadowStrength = 0.72f;
    p.reflectionStrength = 1.0f;
    p.ribbonWidth = 0.02f;
    p.windDirectionRadians = 0.0f;
    p.windSpeed = 0.0f;
    p.shortWaveStrength = 0.0f;
    p.capillaryStrength = 0.0f;
    p.cameraCenteredOcean = false;
    p.authoredCenterXZ = 0.0f.xx;
    p.authoredHalfExtentXZ = 0.5f.xx;
    p.coverageResolution = 1u;
    p.shallowClearDepth = 0.20f;
    p.shallowBlendDepth = 2.80f;
    p.shallowGraphicWeight = 0.14f;
    return p;
}

HikariWaterSurfaceParams HikariLoadWaterSurfaceParamsFromDataIndex(
    uint surfaceFeatureDataIndex)
{
    HikariWaterSurfaceParams p = HikariBuildNeutralWaterSurfaceParams();
    // Root SRV descriptor は GPU VA だけを持ち、buffer size を持たない。
    // GetDimensions へ依存せず、必ず存在する index 0 sentinel の envelope で
    // binding と bounds を検証してから feature record を読む。
    const HikariWaterSurfaceGpuData sentinel = gWaterSurfaceData[0];
    const bool validEnvelope =
        sentinel.header.x == HIKARI_WATER_SURFACE_GPU_SCHEMA_VERSION &&
        sentinel.header.y == 0u &&
        sentinel.header.z == 0u &&
        sentinel.header.w > 0u;
    if (!validEnvelope ||
        surfaceFeatureDataIndex == 0u ||
        surfaceFeatureDataIndex >= sentinel.header.w)
    {
        return p;
    }
    const HikariWaterSurfaceGpuData data =
        gWaterSurfaceData[surfaceFeatureDataIndex];
    if (data.header.x != HIKARI_WATER_SURFACE_GPU_SCHEMA_VERSION ||
        (data.header.y & HIKARI_WATER_SURFACE_GPU_FLAG_ENABLED) == 0u)
    {
        return p;
    }

    p.timeScale = HikariFiniteOr(data.surfaceParams.x, 1.0f);
    p.choppiness = max(HikariFiniteOr(data.surfaceParams.y, 0.0f), 0.0f);
    const float shadingModel = HikariFiniteOr(
        data.surfaceParams.z,
        HIKARI_WATER_SHADING_ANIME_SUMMER);
    p.shadingModel = shadingModel >= 0.5f
        ? HIKARI_WATER_SHADING_REALISTIC_CLEAR_SUMMER
        : HIKARI_WATER_SHADING_ANIME_SUMMER;
    p.microWaveStrength = max(
        HikariFiniteOr(data.surfaceParams.w, 0.0f),
        0.0f);
    p.cameraCenteredOcean =
        (data.header.y & HIKARI_WATER_SURFACE_GPU_FLAG_CAMERA_CENTERED_OCEAN) != 0u;
    p.authoredCenterXZ = HikariFiniteOr(
        data.geometryParams.xy,
        0.0f.xx);
    p.authoredHalfExtentXZ = max(
        HikariFiniteOr(abs(data.geometryParams.zw), 0.5f.xx),
        1.0e-3f.xx);
    p.reflectionStrength = clamp(
        HikariFiniteOr(data.reflectionParams.x, 1.0f),
        0.0f,
        2.0f);
    p.sunGlintStrength = clamp(
        HikariFiniteOr(data.reflectionParams.y, 0.0f),
        0.0f,
        2.0f);
    p.glintDensity = saturate(HikariFiniteOr(
        data.reflectionParams.z,
        0.0f));
    p.glintFlowSpeed = clamp(
        HikariFiniteOr(data.reflectionParams.w, 0.0f),
        0.0f,
        4.0f);
    p.ribbonWidth = clamp(
        HikariFiniteOr(data.ribbonEnergyParams.x, 0.02f),
        0.02f,
        0.5f);
    p.directSunStrength = clamp(
        HikariFiniteOr(data.ribbonEnergyParams.y, 1.0f),
        0.0f,
        2.0f);
    p.transmissionStrength = clamp(
        HikariFiniteOr(data.ribbonEnergyParams.z, 1.0f),
        0.0f,
        2.0f);
    p.shadowStrength = saturate(HikariFiniteOr(
        data.ribbonEnergyParams.w,
        0.72f));
    p.windDirectionRadians = HikariFiniteOr(
        data.microWaveParams.x,
        0.0f);
    p.windSpeed = clamp(
        HikariFiniteOr(data.microWaveParams.y, 0.0f),
        0.0f,
        50.0f);
    p.shortWaveStrength = clamp(
        HikariFiniteOr(data.microWaveParams.z, 0.0f),
        0.0f,
        2.0f);
    p.capillaryStrength = clamp(
        HikariFiniteOr(data.microWaveParams.w, 0.0f),
        0.0f,
        2.0f);
    p.depthTransmittance = saturate(HikariFiniteOr(
        data.depthTransmittanceFoam.rgb,
        1.0f.xxx));
    p.foamAmount = saturate(HikariFiniteOr(
        data.depthTransmittanceFoam.w,
        0.0f));
    p.scatteringColor = clamp(
        HikariFiniteOr(data.scatteringAbsorption.rgb, 0.0f.xxx),
        0.0f.xxx,
        16.0f.xxx);
    p.absorptionDistance = max(
        HikariFiniteOr(data.scatteringAbsorption.w, 1.0f),
        0.001f);
    p.foamColor = clamp(
        HikariFiniteOr(data.foamRoughness.rgb, 1.0f.xxx),
        0.0f.xxx,
        16.0f.xxx);
    p.surfaceRoughness = clamp(
        HikariFiniteOr(data.foamRoughness.w, 1.0f),
        0.02f,
        1.0f);
    p.waveCount = min(data.header.z, HIKARI_WATER_SURFACE_WAVE_COUNT);
    p.liquidCoverageOffset = data.header.w;
    p.coverageResolution = max((uint)data.coverageParams.x, 1u);
    p.shallowClearDepth = clamp(
        HikariFiniteOr(data.coverageParams.y, 0.20f),
        0.0f,
        1000.0f - 1.0e-3f);
    p.shallowBlendDepth = clamp(
        HikariFiniteOr(data.coverageParams.z, 2.80f),
        p.shallowClearDepth + 1.0e-3f,
        1000.0f);
    p.shallowGraphicWeight = saturate(HikariFiniteOr(
        data.coverageParams.w,
        0.14f));
    [unroll]
    for (uint index = 0u; index < HIKARI_WATER_SURFACE_WAVE_COUNT; ++index)
    {
        const HikariWaterSurfaceWaveGpuData wave = data.waves[index];
        float2 direction = HikariFiniteOr(
            wave.directionAmplitudeWaveNumber.xy,
            float2(1.0f, 0.0f));
        const float directionLengthSquared = dot(direction, direction);
        direction = HikariIsFiniteFloat(directionLengthSquared) &&
                directionLengthSquared > 1.0e-12f
            ? direction * rsqrt(directionLengthSquared)
            : float2(1.0f, 0.0f);
        p.waves[index].direction = direction;
        p.waves[index].amplitude = max(HikariFiniteOr(
            wave.directionAmplitudeWaveNumber.z,
            0.0f), 0.0f);
        p.waves[index].waveNumber = max(HikariFiniteOr(
            wave.directionAmplitudeWaveNumber.w,
            0.0f), 0.0f);
        p.waves[index].angularFrequency = max(HikariFiniteOr(
            wave.angularFrequencySteepness.x,
            0.0f), 0.0f);
        p.waves[index].steepness = max(HikariFiniteOr(
            wave.angularFrequencySteepness.y,
            0.0f), 0.0f);
    }
    return p;
}

HikariWaterSurfaceParams HikariLoadWaterSurfaceParams(
    uint surfaceGpuSceneIndex)
{
    const HikariSurfaceGpuSceneInstance instance =
        HikariGetSurfaceGpuSceneInstanceAt(surfaceGpuSceneIndex);
    return HikariLoadWaterSurfaceParamsFromDataIndex(
        instance.surfaceFeatureDataIndex);
}

float HikariWrapWaterSimulationTime(float simulationTime, float timeScale)
{
    const float safeSimulationTime = HikariFiniteOr(simulationTime, 0.0f);
    const float safeTimeScale = HikariFiniteOr(timeScale, 1.0f);
    return fmod(
        safeSimulationTime,
        HIKARI_WATER_TIME_WRAP_SECONDS) * safeTimeScale;
}

float HikariResolveWaterHorizontalSlopeScale(
    HikariWaterSurfaceParams p)
{
    float totalMaximumSlope = 0.0f;
    [unroll]
    for (uint index = 0u; index < HIKARI_WATER_SURFACE_WAVE_COUNT; ++index)
    {
        if (index >= p.waveCount)
        {
            continue;
        }
        const HikariWaterWaveParams wave = p.waves[index];
        totalMaximumSlope += p.choppiness * wave.steepness *
            wave.amplitude * wave.waveNumber;
    }
    const float safeSlope = max(HikariFiniteOr(
        totalMaximumSlope,
        HIKARI_WATER_MAXIMUM_HORIZONTAL_SLOPE), 0.0f);
    return safeSlope > HIKARI_WATER_MAXIMUM_HORIZONTAL_SLOPE
        ? HIKARI_WATER_MAXIMUM_HORIZONTAL_SLOPE / safeSlope
        : 1.0f;
}

bool HikariWaterUsesOceanSpectrum(HikariWaterSurfaceParams p)
{
    return p.shadingModel >= HIKARI_WATER_SHADING_REALISTIC_CLEAR_SUMMER - 0.25f &&
        (p.shortWaveStrength > 1.0e-4f || p.capillaryStrength > 1.0e-4f);
}

float HikariWaterSpectrumHorizontalScale(float choppiness)
{
    return clamp(0.45f + choppiness * 0.75f, 0.25f, HIKARI_WATER_SPECTRUM_MAX_HORIZONTAL_SCALE);
}

// HikariEvaluateWaterSurface が local 位置へ加える最大変位 (水平, 垂直)。
// carrier の振幅和なので時刻に依存しない保守包絡になる。
float2 HikariWaterSurfaceCarrierEnvelope(HikariWaterSurfaceParams p)
{
    const float horizontalSlopeScale = HikariResolveWaterHorizontalSlopeScale(p);
    float horizontal = 0.0f;
    float vertical = 0.0f;
    [unroll]
    for (uint index = 0u; index < HIKARI_WATER_SURFACE_WAVE_COUNT; ++index)
    {
        if (index >= p.waveCount)
        {
            continue;
        }
        const HikariWaterWaveParams wave = p.waves[index];
        horizontal += p.choppiness * wave.steepness * wave.amplitude * horizontalSlopeScale;
        vertical += wave.amplitude;
    }
    return float2(horizontal, vertical);
}

HikariWaterSurfaceEvaluation HikariEvaluateWaterSurface(
    HikariWaterSurfaceParams p,
    float3 sourceLocalPosition,
    float simulationTime)
{
    HikariWaterSurfaceEvaluation result = (HikariWaterSurfaceEvaluation)0;
    result.positionLocal = sourceLocalPosition;
    float3 tangentX = float3(1.0f, 0.0f, 0.0f);
    float3 tangentZ = float3(0.0f, 0.0f, 1.0f);
    const float animationTime =
        HikariWrapWaterSimulationTime(simulationTime, p.timeScale);
    const float horizontalSlopeScale =
        HikariResolveWaterHorizontalSlopeScale(p);
    [unroll]
    for (uint index = 0u; index < HIKARI_WATER_SURFACE_WAVE_COUNT; ++index)
    {
        if (index >= p.waveCount)
        {
            continue;
        }
        const HikariWaterWaveParams wave = p.waves[index];
        if (wave.amplitude <= 1.0e-7f || wave.waveNumber <= 1.0e-7f)
        {
            continue;
        }
        const float phase =
            wave.waveNumber * dot(wave.direction, sourceLocalPosition.xz) -
            wave.angularFrequency * animationTime;
        float sine;
        float cosine;
        sincos(phase, sine, cosine);
        const float horizontalAmplitude =
            p.choppiness * wave.steepness * wave.amplitude *
            horizontalSlopeScale;

        result.positionLocal.xz +=
            wave.direction * horizontalAmplitude * cosine;
        result.positionLocal.y += wave.amplitude * sine;

        const float horizontalDerivative =
            horizontalAmplitude * wave.waveNumber * sine;
        const float verticalDerivative =
            wave.amplitude * wave.waveNumber * cosine;
        tangentX += float3(
            -wave.direction.x * wave.direction.x * horizontalDerivative,
            wave.direction.x * verticalDerivative,
            -wave.direction.x * wave.direction.y * horizontalDerivative);
        tangentZ += float3(
            -wave.direction.x * wave.direction.y * horizontalDerivative,
            wave.direction.y * verticalDerivative,
            -wave.direction.y * wave.direction.y * horizontalDerivative);

        const float timeDerivative = wave.angularFrequency * p.timeScale;
        result.velocityLocal.xz +=
            wave.direction * horizontalAmplitude * timeDerivative * sine;
        result.velocityLocal.y -=
            wave.amplitude * timeDerivative * cosine;
    }

    const float3 unnormalizedNormal = cross(tangentZ, tangentX);
    const float normalLengthSquared = dot(
        unnormalizedNormal,
        unnormalizedNormal);
    result.normalLocal = normalLengthSquared > 1.0e-12f
        ? unnormalizedNormal * rsqrt(normalLengthSquared)
        : float3(0.0f, 1.0f, 0.0f);
    result.horizontalJacobian =
        tangentX.x * tangentZ.z - tangentX.z * tangentZ.x;
    result.compression = saturate(1.0f - result.horizontalJacobian);
    return result;
}

#endif

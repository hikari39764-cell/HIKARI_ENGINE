#include "Include/Forward/HIKARI_ForwardCommon.hlsli"
#include "Include/Render3D/HIKARI_RenderGeometryInterface.hlsli"
#include "Include/Surface/HIKARI_SurfaceShadingNormal.hlsli"
#include "Include/Material/HIKARI_MaterialProgramData.hlsli"
#include "Include/Material/HIKARI_MaterialExpressionSurface.hlsli"
#include "Include/Material/HIKARI_StylizedMaterial.hlsli"
#include "Include/Lighting/HIKARI_LocalDecals.hlsli"
#include "Include/Forward/HIKARI_SurfaceFeatureCoverage.hlsli"
#include "Include/Surface/HIKARI_SurfacePartition.hlsli"
#include "Include/Surface/HIKARI_MaterialShell.hlsli"
#include "Include/Surface/HIKARI_PainterlyShell.hlsli"
#include "Include/Forward/HIKARI_StyleShading.hlsli"
#include "Include/Forward/HIKARI_ContactShadow.hlsli"
#include "Include/Surface/HIKARI_SurfaceTransmission.hlsli"

// 透過の屈折で背景をずらす仮想の厚み [m]。
static const float HIKARI_TRANSMISSION_THICKNESS = 0.15f;

#if HIKARI_FORWARD_ENABLE_MATERIAL_FX
#include "Include/Forward/HIKARI_SurfaceFeatureShading.hlsli"
#endif

typedef HikariForwardPixelInput PSInput;

#include "Include/Forward/HIKARI_ForwardMaterialInputs.hlsli"

// 水面は depth-aware/transparent の全経路 PSO だけが描く。
#if HIKARI_SURFACE_PARTITION == HIKARI_SURFACE_PARTITION_ALL
#define HIKARI_WATER_EMBEDDED 1
#include "Render3D_WaterSurfacePS.hlsl"
#undef HIKARI_WATER_EMBEDDED
#endif

#ifndef HIKARI_FORWARD_REFLECTION_CAPTURE
#define HIKARI_FORWARD_REFLECTION_CAPTURE 0
#endif

#if HIKARI_MATERIAL_CLASS == HIKARI_MATERIAL_CLASS_MODULE
// 模块の着色の類へ渡す帧状態と面のうち、光に依らない欄（前向きの着色と屏幕深度层の変体で同じ）。
void HikariBuildShadingClassInputs(PSInput input, HikariMeshMaterialData materialData, float4 albedo, float3 n,
    float3 surfaceGeometricNormal, float3 v, float3 l, out HikariShadingClassFrame frame,
    out HikariShadingSurface shadingSurface)
{
    frame = (HikariShadingClassFrame)0;
    frame.material = materialData;
    frame.worldPosition = input.worldPosWS;
    frame.view = v;
    frame.pixelPosition = input.position.xy;
    frame.geometricNormal = surfaceGeometricNormal;
    frame.receiveShadow = HikariForwardVertexMetaReceiveShadow(input.forwardMeta);
    frame.sunDirection = l;
    frame.characterRight = input.characterRightWS;
    frame.characterForward = input.characterForwardWS;
    frame.anchor = input.characterCenterWS;
    frame.objectDataIndex = input.objectDataIndex;
    frame.surfaceGpuSceneIndex = input.surfaceGpuSceneIndex;
    frame.uv = input.uv;
    frame.uv1 = input.uv1;
    shadingSurface.baseColor = albedo.rgb;
    shadingSurface.opacity = albedo.a;
    shadingSurface.normal = n;
    shadingSurface.geometricNormal = surfaceGeometricNormal;
    shadingSurface.view = v;
    shadingSurface.worldPosition = input.worldPosWS;
    shadingSurface.pixelPosition = input.position.xy;
    shadingSurface.uv = input.uv;
    shadingSurface.uv1 = input.uv1;
    shadingSurface.tangent =
        float4(normalize(input.tangentWS.xyz + 1.0e-6f), input.tangentWS.w < 0.0f ? -1.0f : 1.0f);
    shadingSurface.isFrontFace = input.isFrontFace;
}
#endif

#if HIKARI_FORWARD_REFLECTION_CAPTURE
#include "Include/Surface/HIKARI_SceneReflectionContribution.hlsli"
struct HikariForwardReflectionOutput
{
    float4 color : SV_Target0;
    float4 fallbackSpecular : SV_Target1;
    float4 specularResponse : SV_Target2;
    float4 subsurface : SV_Target3; // RGB=拡散光 × 散乱の強さ (Pre-Exposure 済み), A=散乱半径 [m]
};

float4 HikariShadeForwardWithReflections(PSInput input,
    out float4 fallbackSpecular, out float4 specularResponse, out float4 subsurface)
#else
float4 main(PSInput input) : SV_TARGET
#endif
{
#if HIKARI_SURFACE_LIGHTING == HIKARI_SURFACE_LIGHTING_MASS
    gMassProbeUp = input.massProbeUp;
    gMassProbeDown = input.massProbeDown;
    gMassProbeSky = input.massProbeSky;
#elif HIKARI_SURFACE_LIGHTING == HIKARI_SURFACE_LIGHTING_VERTEX
    gVertexGiDiffuse = input.vertexGiDiffuse;
    gVertexGiAverage = input.vertexGiAverage;
#endif
#if HIKARI_FORWARD_REFLECTION_CAPTURE
    // 未対応の早期 return も必ず無効値を書き、背後の面の反射を残さない。
    fallbackSpecular = 0.0f.xxxx;
    specularResponse = 0.0f.xxxx;
    subsurface = 0.0f.xxxx;
#endif
#if HIKARI_FORWARD_COST_MODE_STATIC != 255
    static const uint forwardCostMode = HIKARI_FORWARD_COST_MODE_STATIC;
#else
    const uint forwardCostMode = (uint)(gForwardCostMode + 0.5f);
#endif
    // 標準 PBR だけを描く PSO は材質 program（式・風格化・目）の経路を持たない。
    static const bool programMaterials = HIKARI_MATERIAL_CLASS != HIKARI_MATERIAL_CLASS_STANDARD;
    HikariApplyShellFade(input.shellLayer, input.position.xy);
    const bool costNoShadow =
        forwardCostMode == HIKARI_FORWARD_COST_NO_SHADOW;
    const bool neutralClay =
        gDebugView == HIKARI_DEBUG_VIEW_NEUTRAL_CLAY;
#if HIKARI_SURFACE_PARTITION == HIKARI_SURFACE_PARTITION_ALL
    if (!neutralClay &&
        HikariSurfaceHasWaterSurface(input.surfaceFeatureFlags))
    {
        const HikariMeshObjectData waterObjectData =
            HikariGetMeshObjectDataForPixel(
                input.objectDataIndex,
                input.surfaceGpuSceneIndex);
        return HikariShadeWaterSurface(input, waterObjectData);
    }
#endif
#if HIKARI_FORWARD_ENABLE_MATERIAL_FX
    HikariMeshObjectData surfaceFeatureData = (HikariMeshObjectData)0;
    bool hasStaticMaterialFx = false;
#if defined(HIKARI_FORWARD_MESHLET_SURFACE_FEATURES) && HIKARI_FORWARD_MESHLET_SURFACE_FEATURES
    hasStaticMaterialFx = HikariSurfaceHasMaterialFx(input.surfaceFeatureFlags);
    if (hasStaticMaterialFx)
    {
        surfaceFeatureData = HikariGetMeshObjectDataForPixel(
            input.objectDataIndex,
            input.surfaceGpuSceneIndex);
    }
#else
    surfaceFeatureData = HikariGetMeshObjectDataForPixel(
        input.objectDataIndex,
        input.surfaceGpuSceneIndex);
    hasStaticMaterialFx =
        HikariObjectDataHasMaterialFx(surfaceFeatureData);
#endif
#endif

    HikariMeshMaterialData materialData = HikariGetMeshMaterialData(input.materialDataIndex);
    const bool doubleSidedBackFace =
        (materialData.instanceFlags & HIKARI_PROGRAM_FLAG_DOUBLE_SIDED) != 0u &&
        !input.isFrontFace;
    const float3 surfaceGeometricNormal = normalize(input.normalWS);
    const float3 geometricNormal =
        doubleSidedBackFace
            ? -surfaceGeometricNormal
            : surfaceGeometricNormal;
    const bool costAlbedoOnly = forwardCostMode == HIKARI_FORWARD_COST_ALBEDO_ONLY;
    // Skeleton は切り替えられる項目を全部省く（残る基礎の着色の費用を測る）。
    const bool costSkeleton = forwardCostMode == HIKARI_FORWARD_COST_SKELETON;
    const bool costNoNormalMap = forwardCostMode == HIKARI_FORWARD_COST_NO_NORMAL_MAP || costSkeleton;
    const bool costNoSsao = forwardCostMode == HIKARI_FORWARD_COST_NO_SSAO || costSkeleton;
    const bool costNoMaterialExtras =
        forwardCostMode == HIKARI_FORWARD_COST_NO_MATERIAL_EXTRAS || costSkeleton;
    // 太陽の影（カスケード + 接触影）だけを省く。局所光源の影は NoShadow だけが省く。
    const bool costNoSunShadow =
        costNoShadow || forwardCostMode == HIKARI_FORWARD_COST_NO_SUN_SHADOW || costSkeleton;
    const bool costNoContactShadow =
        costNoSunShadow || forwardCostMode == HIKARI_FORWARD_COST_NO_CONTACT_SHADOW;
    const bool costNoLightProbes = forwardCostMode == HIKARI_FORWARD_COST_NO_LIGHT_PROBES || costSkeleton;
    const bool costNoEnvReflection = forwardCostMode == HIKARI_FORWARD_COST_NO_ENV_REFLECTION || costSkeleton;
    const bool costNoLocalLights = forwardCostMode == HIKARI_FORWARD_COST_NO_LOCAL_LIGHTS || costSkeleton;
    const bool costNoCloudShadow = forwardCostMode == HIKARI_FORWARD_COST_NO_CLOUD_SHADOW || costSkeleton;
    const bool costNoDecals = forwardCostMode == HIKARI_FORWARD_COST_NO_DECALS || costSkeleton;

    const float3 toCamera = gCameraPos.xyz - input.worldPosWS;
    const float distanceToCamera = length(toCamera);
    const float3 v = HikariCameraViewDirection(input.worldPosWS);
    const float3 l = normalize(-gDirectionalDir.xyz);
#if HIKARI_MATERIAL_CLASS == HIKARI_MATERIAL_CLASS_MODULE && \
    ((defined(HIKARI_SHADING_CLASS_SCREEN_LAYERS_PASS) && HIKARI_SHADING_CLASS_SCREEN_LAYERS_PASS) || \
        (defined(HIKARI_SHADING_CLASS_OVERLAY_PASS) && HIKARI_SHADING_CLASS_OVERLAY_PASS) || \
        (defined(HIKARI_SHADING_CLASS_OUTLINE_PASS) && HIKARI_SHADING_CLASS_OUTLINE_PASS))
    // 屏幕深度层の変体：類が選んだ層の通道へこの面の 1/視深度を書く（MAX で混ぜ、各層の最も近い面が残る）。
    // 重ねの変体：隠れた画素で類の重ねの色と不透明度を前乗算で返す。描線の変体：描線を持つ面の殻を類の色で塗る。
    // どれも前向きの着色の前段（材質の式・筆触・法線図・貼り紙）は通らない：基本色は係数 × 貼り図、裁剪は材質の閾値、
    // 法線は幾何の法線。
    {
#if defined(HIKARI_SHADING_CLASS_OUTLINE_PASS) && HIKARI_SHADING_CLASS_OUTLINE_PASS
        // 引擎の描線の PS と同じく、殻の基底の層だけ、描線を持つ材質だけ。
        if (input.shellLayer.y < 0.5f)
            discard;
        uint outlineProgramFlags = materialData.instanceFlags;
        // 類は meshlet でだけ描く（HIKARI_FORCE_SURFACE_GPU_SCENE_PIXEL）：入力の絶対索引で殻を広げた MS と同じ実例を読む。
        if (HikariCanConsumeSurfaceGpuSceneForPixel())
            outlineProgramFlags |= HikariGetSurfaceGpuSceneInstanceAt(input.surfaceGpuSceneIndex).materialProgramFlags;
        if ((outlineProgramFlags & HIKARI_PROGRAM_FLAG_FEATURE_GEOMETRY_OUTLINE) == 0u)
            discard;
#endif
        float4 layerAlbedo = materialData.baseColor;
        if (materialData.hasBaseColorTexture != 0u)
        {
            const float2 baseColorUv =
                HikariResolveMaterialUv(materialData, HIKARI_MATERIAL_UV_BASE_COLOR, input.uv, input.uv1);
            layerAlbedo *= HikariSampleMaterialTexture(
                materialData.baseColorTextureDescriptorIndex, gLinearWrap, baseColorUv, 1.0f.xxxx);
        }
        if ((materialData.materialFlags & MATERIAL_ALPHA_MASK) != 0 && layerAlbedo.a < materialData.pbrParams.w)
            discard;
        HikariShadingClassFrame frame;
        HikariShadingSurface shadingSurface;
        HikariBuildShadingClassInputs(input, materialData, layerAlbedo, geometricNormal, surfaceGeometricNormal, v, l,
            frame, shadingSurface);
        HikariBeginShadingClassFrame(frame);
#if defined(HIKARI_SHADING_CLASS_SCREEN_LAYERS_PASS) && HIKARI_SHADING_CLASS_SCREEN_LAYERS_PASS
        const uint layers = HikariShadeClassScreenLayers(shadingSurface);
        if (layers == 0u)
            discard;
        const float inverseDepth = 1.0f / max(HikariCameraViewDepth(input.worldPosWS), 1.0e-4f);
        return float4((layers & 1u) != 0u ? inverseDepth : 0.0f, (layers & 2u) != 0u ? inverseDepth : 0.0f,
            (layers & 4u) != 0u ? inverseDepth : 0.0f, (layers & 8u) != 0u ? inverseDepth : 0.0f);
#elif defined(HIKARI_SHADING_CLASS_OUTLINE_PASS) && HIKARI_SHADING_CLASS_OUTLINE_PASS
        const float4 outlineColor = HikariShadeClassOutline(shadingSurface);
        if (outlineColor.a <= 0.0f)
            discard;
        return float4(HikariDisplayReferredToScene(max(outlineColor.rgb, 0.0f.xxx), gViewExposure), 1.0f);
#else
        const float4 overlay = HikariShadeClassOverlay(shadingSurface);
        const float overlayAlpha = saturate(overlay.a);
        if (overlayAlpha <= 0.0f)
            discard;
        return float4(HikariDisplayReferredToScene(max(overlay.rgb, 0.0f.xxx), gViewExposure) * overlayAlpha,
            overlayAlpha);
#endif
    }
#endif
    const float cloudSolarVisibility=costAlbedoOnly || costNoCloudShadow ||
        (materialData.materialFlags & HIKARI_MATERIAL_FLAG_UNLIT)!=0u
        ? 1.0f : HikariForwardCloudSolarVisibility(input.worldPosWS);

    // 筆触の殻は固定経路。殻の被覆は GeometryAux と同じ関数で決め、式の解釈器は走らせない。
    const bool painterly = programMaterials && HikariIsPainterlyShellMaterial(materialData);
    HikariPainterlyStroke stroke = (HikariPainterlyStroke)0;
    if (painterly)
    {
        stroke = HikariSamplePainterlyStroke(materialData, gLinearWrap, input.uv, input.shellLayer);
        HikariApplyPainterlyShellCoverage(
            materialData, input.shellLayer, input.position.xy, gTimeParams.w, geometricNormal, v, stroke.mask);
    }
    HikariMaterialExpressionResult materialExpression =
        (HikariMaterialExpressionResult)0;
    if (!neutralClay && programMaterials && !painterly &&
        materialData.materialProgramIndex !=
            HIKARI_STANDARD_PBR_MATERIAL_PROGRAM)
    {
        HikariMaterialExpressionContext expressionContext =
            HikariBuildMaterialExpressionContext(
                input.uv, input.uv1, gTimeParams, input.worldPosWS,
                geometricNormal, input.tangentWS, gCameraPos.xyz,
                input.position, gScreenParams.zw);
        expressionContext.shellLayer = input.shellLayer;
        materialExpression = HikariEvaluateMaterialExpression(
            materialData, expressionContext, gLinearWrap);
    }

    float4 albedo = neutralClay
        ? float4(0.72f, 0.74f, 0.77f, 1.0f)
        : materialData.baseColor;
    if (!neutralClay && materialData.hasBaseColorTexture != 0)
    {
        float2 baseColorUv =
            HikariResolveMaterialUv(materialData, HIKARI_MATERIAL_UV_BASE_COLOR, input.uv, input.uv1);
        const float2 eyeSurfaceUv = baseColorUv;
#if HIKARI_MATERIAL_CLASS != HIKARI_MATERIAL_CLASS_MODULE
        if (programMaterials)
        {
            baseColorUv = HikariResolveEyeLayerUv(
                materialData,
                baseColorUv,
                geometricNormal,
                input.tangentWS,
                v);
            baseColorUv = HikariResolveCorneaHighlightUv(
                materialData,
                baseColorUv,
                geometricNormal,
                input.tangentWS,
                v,
                l);
        }
#endif
        float4 baseColorSample = HikariSampleMaterialTexture(
            materialData.baseColorTextureDescriptorIndex,
            gLinearWrap,
            baseColorUv,
            float4(1.0f, 1.0f, 1.0f, 1.0f));
#if HIKARI_MATERIAL_CLASS != HIKARI_MATERIAL_CLASS_MODULE
        if (programMaterials)
        {
            baseColorSample = HikariResolveEyeLayerSample(
                materialData,
                baseColorSample);
            baseColorSample = HikariResolveCorneaHighlightSample(
                materialData,
                baseColorSample,
                eyeSurfaceUv,
                geometricNormal,
                input.tangentWS,
                v,
                l,
                gDirectionalColor.rgb * (gDirectionalIntensity * cloudSolarVisibility));
        }
#endif
        baseColorSample = HikariResolveMaterialSourceColor(materialData, baseColorSample);
        albedo *= baseColorSample;
    }
    if ((input.surfaceFeatureFlags & HIKARI_SURFACE_GPU_SCENE_FLAG_WATER_SURFACE) == 0u)
    {
        // 実例集の個体ごとの揺らぎ：暖かく明るい側と、冷たく暗い側へ。
        albedo.rgb *= 1.0f + input.surfaceFeatureData.z * float3(0.28f, 0.1f, -0.22f);
    }
    if (painterly && !neutralClay)
    {
        albedo.rgb = HikariApplyPainterlyStrokeColor(materialData, albedo.rgb, stroke.mask);
    }
    float alphaClipThreshold = materialData.pbrParams.w;
    materialExpression.baseColor = HikariResolveMaterialSourceColor(materialData, materialExpression.baseColor);
    HikariApplyMaterialExpressionCoverage(materialExpression, albedo, alphaClipThreshold);
    if (!neutralClay &&
        ((materialData.materialFlags & MATERIAL_ALPHA_MASK) != 0 ||
         ((materialData.instanceFlags & HIKARI_PROGRAM_FLAG_AFTERIMAGE) != 0u &&
          (materialData.instanceFlags & HIKARI_PROGRAM_FLAG_ALPHA_MASK) != 0u)) &&
        albedo.a < alphaClipThreshold)
    {
        discard;
    }

    // Frozen render-only silhouettes share the production geometry, skinning,
    // coverage and transparent depth state. They do not shade the source RGB.
    if ((materialData.instanceFlags & HIKARI_PROGRAM_FLAG_AFTERIMAGE) != 0u)
    {
        float coverage = (materialData.instanceFlags & HIKARI_PROGRAM_FLAG_ALPHA_BLEND) != 0u ? albedo.a : 1.0f;
        float alpha = saturate(coverage * materialData.emissiveFactor.w);
        return float4(HikariDisplayReferredToScene(max(materialData.emissiveFactor.rgb, 0.0f), gViewExposure) * alpha,
            alpha);
    }

    if (gDebugView == 4 || costAlbedoOnly)
    {
        return float4(albedo.rgb, albedo.a);
    }
    if (gDebugView == 11)
    {
        float sceneDepth = gSceneDepthTex.Load(int3(int2(input.position.xy), 0)).r;
        return float4(sceneDepth.xxx, albedo.a);
    }
    if (gDebugView == 12)
    {
        float2 screenUv = input.position.xy * gScreenParams.zw;
        return float4(gSceneColorTex.Sample(gLinearWrap, saturate(screenUv)).rgb, albedo.a);
    }

    float4 geometryDebugColor;
    if (HikariTryResolveGeometryDebugView(
        gDebugView,
        HikariForwardVertexMetaClusterId(input.forwardMeta),
        input.debugSurfaceId,
        HikariForwardVertexMetaLodIndex(input.forwardMeta),
        HikariForwardVertexMetaDrawBucket(input.forwardMeta),
        albedo.a,
        geometryDebugColor))
    {
        return geometryDebugColor;
    }

    float3 n = neutralClay
        ? geometricNormal
        : costNoNormalMap
        ? geometricNormal
        : HikariResolveSurfaceShadingNormal(
            materialData,
            geometricNormal,
            input.tangentWS,
            input.uv,
            input.uv1,
            gLinearWrap);
    n = HikariResolveMaterialExpressionNormal(
        materialExpression, materialData.normalScale, geometricNormal, input.tangentWS, n);
    if (painterly && !neutralClay && !costNoNormalMap)
    {
        n = HikariApplyPainterlyStrokeNormal(n, geometricNormal, input.tangentWS, stroke.normalTS);
    }
    if (gDebugView == 1)
    {
        return float4(normalize(n) * 0.5f + 0.5f, albedo.a);
    }
    if (gDebugView == 2)
    {
        return float4(normalize(input.tangentWS.xyz) * 0.5f + 0.5f, albedo.a);
    }
    if (gDebugView == 23)
    {
        float2 providerWeights =
            HikariEvaluateReflectionProviderWeights(
                input.worldPosWS);
        return float4(
            providerWeights.x,
            providerWeights.y,
            0.0f,
            albedo.a);
    }
    if (gDebugView == 24)
    {
        float2 providerWeights =
            HikariEvaluateIrradianceProviderWeights(
                input.worldPosWS);
        return float4(
            providerWeights.x,
            providerWeights.y,
            0.0f,
            albedo.a);
    }
    if (gDebugView == 25)
    {
        float2 reflectionWeights =
            HikariEvaluateReflectionProviderWeights(
                input.worldPosWS);
        float2 irradianceWeights =
            HikariEvaluateIrradianceProviderWeights(
                input.worldPosWS);
        float reflectionFallback =
            HikariEvaluateProviderFallbackWeight(
                reflectionWeights);
        float irradianceFallback =
            HikariEvaluateProviderFallbackWeight(
                irradianceWeights);
        return float4(
            reflectionFallback,
            irradianceFallback,
            max(
                reflectionFallback,
                irradianceFallback),
            albedo.a);
    }

    float ndotl = saturate(dot(n, l));
    if (gDebugView == 9)
    {
        return float4(ndotl.xxx, albedo.a);
    }

    HikariMaterialPbrInputs pbrInputs;
    if (neutralClay)
    {
        pbrInputs.metallic = 0.0f;
        pbrInputs.roughness = 1.0f;
        pbrInputs.occlusion = 1.0f;
        pbrInputs.specularColor = 0.0f.xxx;
        pbrInputs.specularFactor = 0.0f;
    }
    else if (costNoMaterialExtras)
    {
        pbrInputs.metallic = saturate(materialData.pbrParams.x);
        pbrInputs.roughness = clamp(materialData.pbrParams.y, 0.04f, 1.0f);
        pbrInputs.occlusion = 1.0f;
        pbrInputs.specularColor = max(0.0f.xxx, materialData.specularParams.rgb);
        pbrInputs.specularFactor = max(0.0f, materialData.specularParams.w);
    }
    else
    {
        pbrInputs = HikariResolveMaterialPbrInputs(
            materialData, input.uv, input.uv1, gLinearWrap);
    }
    HikariApplyMaterialExpressionPbr(materialExpression, pbrInputs);
    if (painterly)
    {
        HikariApplyPainterlyShellPbr(
            input.shellLayer, pbrInputs.metallic, pbrInputs.roughness, pbrInputs.specularFactor);
    }
    const bool alphaBlended =
        (materialData.materialFlags & MATERIAL_ALPHA_BLEND) != 0u ||
        (materialData.instanceFlags &
         HIKARI_PROGRAM_FLAG_ALPHA_BLEND) != 0u;
    // デカールは不透明面の材質の入力を確定した後、受光の前に色・法線・粗さ・金属度を書き換える。微分はループの外で取る。
    const float3 positionDx = ddx(input.worldPosWS);
    const float3 positionDy = ddy(input.worldPosWS);
    if (!neutralClay && !alphaBlended && !costNoDecals)
    {
        HikariDecalSurface decalSurface;
        decalSurface.albedo = albedo.rgb;
        decalSurface.normal = n;
        decalSurface.roughness = pbrInputs.roughness;
        decalSurface.metallic = pbrInputs.metallic;
        HikariApplyLocalDecals(input.worldPosWS, input.position.xy, HikariCameraViewDepth(input.worldPosWS),
            geometricNormal, positionDx, positionDy, decalSurface);
        albedo.rgb = decalSurface.albedo;
        n = decalSurface.normal;
        pbrInputs.roughness = decalSurface.roughness;
        pbrInputs.metallic = decalSurface.metallic;
    }
    const float metallic = pbrInputs.metallic;
    const float roughness = pbrInputs.roughness;
    const float occlusion = pbrInputs.occlusion;
    const float3 specularColor = pbrInputs.specularColor;
    const float specularFactor = pbrInputs.specularFactor;
    if (gDebugView == 5)
    {
        return float4(roughness.xxx, albedo.a);
    }
    if (gDebugView == 6)
    {
        return float4(metallic.xxx, albedo.a);
    }
    if (gDebugView == 7)
    {
        return float4(occlusion.xxx, albedo.a);
    }

    // 近場の GI（照り返しは前露出を外して E/pi に戻す）。無い時は照り返し 0・可視性 1。
    float4 nearField = float4(0.0f, 0.0f, 0.0f, 1.0f);
    if (!costNoSsao && gSsaoEnabled > 0.5f)
    {
        nearField = gSsaoTex.Load(int3(int2(input.position.xy), 0));
        nearField.rgb = HikariRemovePreExposure(max(nearField.rgb, 0.0f.xxx), gViewExposure);
    }
    float shadowVisibility = 1.0f;
    // 標準 PBR の太陽の直射は n·l <= 0 で 0（HikariEvaluateDirectPbrLobes）で、Cel の段も影に依らないので、太陽に
    // 背を向けた画素ではカスケード影と接触影を引かない。風格化の材質は包み込みの光で裏側にも影を使うので常に引く。
    const bool sunShadowUsed = dot(n, l) > 0.0f || gDebugView == 8 ||
        (programMaterials && !HikariMaterialUsesStandardPbrLighting(materialData));
    if (!costNoSunShadow && sunShadowUsed)
    {
        const uint receiveShadow = HikariForwardVertexMetaReceiveShadow(input.forwardMeta);
        // 光線追跡の可視率があれば、カスケード影と接触影の代わりにそれを使う（不透明面は深度 prepass と同じ画素）。
        if ((gScreenSpaceTraceFlags & HIKARI_SCREEN_SPACE_RAY_SHADOW_VALID) != 0u && receiveShadow != 0u &&
            gShadowEnabled != 0u)
        {
            shadowVisibility = lerp(gRayTracedShadow.Load(int3(int2(input.position.xy), 0)), 1.0f,
                HikariDirectionalShadowDistanceFade(HikariCameraViewDepth(input.worldPosWS)));
        }
        else
        {
            shadowVisibility = SampleDirectionalVisibility(input.worldPosWS, geometricNormal, receiveShadow);
            if (!costNoContactShadow)
            {
                shadowVisibility *=
                    HikariContactShadow(input.worldPosWS, geometricNormal, input.position.xy, receiveShadow);
            }
        }
    }
    if (gDebugView == 8)
    {
        return float4(shadowVisibility.xxx, albedo.a);
    }

    float3 emissive = (!neutralClay &&
        !costNoMaterialExtras &&
        (materialData.materialFlags & MATERIAL_EMISSIVE) != 0)
        ? HikariResolveMaterialEmissive(materialData, input.uv, input.uv1, gLinearWrap)
        : 0.0f.xxx;
    if ((materialExpression.outputMask &
         HIKARI_EXPRESSION_OUTPUT_EMISSIVE) != 0u)
    {
        emissive = max(0.0f.xxx, materialExpression.emissive);
    }
    // 画面基準の発光は露出に依らず同じ明るさに見えるよう、このビューの露出で絶対量へ換算する。
    if ((materialData.materialFlags & HIKARI_MATERIAL_FLAG_SCREEN_RELATIVE_EMISSIVE) != 0u)
    {
        emissive = HikariDisplayReferredToRadiance(emissive, gViewExposure);
    }
    if (gDebugView == 10)
    {
        return HikariPreExposeView(float4(emissive, albedo.a));
    }

    // Unlit は表示参照の色。絶対量へ換算して霧と Pre-Exposure を他と同じ経路で通す。
    float3 shadedColor = HikariDisplayReferredToRadiance(albedo.rgb, gViewExposure);
    float3 specularSum = 0.0f.xxx;
    if (neutralClay ||
        (materialData.materialFlags & MATERIAL_UNLIT) == 0)
    {
        HikariPbrShadingContext pbrContext =
            HikariBuildForwardPbrShadingContext(
                albedo.rgb,
                metallic,
                roughness,
                specularColor,
                specularFactor,
                n,
                v,
                neutralClay || costNoMaterialExtras ? 0.0f : pbrInputs.clearCoat,
                pbrInputs.clearCoatRoughness);
        // 光マップと環境光（探針・空・反射）は標準 PBR と風格化のどちらも使う。分岐ごとに評価すると pixel shader に
        // 二重に展開される。
        float4 surfaceLightmap;
        float surfaceLightmapWeight;
        ResolveSurfaceLightmap(
            input.surfaceGpuSceneIndex,
            input.uv1,
            surfaceLightmap,
            surfaceLightmapWeight);
        if (gDebugView == 28)
        {
            return surfaceLightmapWeight > 0.0f
                ? HikariPreExposeView(float4(surfaceLightmap.rgb, albedo.a))
                : float4(1.0f, 0.0f, 1.0f, albedo.a);
        }

        const HikariAmbientIblLobes ambient = HikariEvaluateAmbientIblLobes(
            pbrContext,
            occlusion,
            nearField,
            input.worldPosWS,
            geometricNormal,
            surfaceLightmap,
            surfaceLightmapWeight,
            !costNoLightProbes,
            !costNoEnvReflection);
#if HIKARI_MATERIAL_CLASS == HIKARI_MATERIAL_CLASS_MODULE
        // 模块の着色の類の面だけを描く変体：類の応答（HikariShadeClass）で描く。標準 PBR と風格化の経路を持たない。
        {
            HikariShadingClassFrame frame;
            HikariShadingSurface shadingSurface;
            HikariBuildShadingClassInputs(input, materialData, albedo, n, surfaceGeometricNormal, v, l, frame,
                shadingSurface);
            frame.sunRadiance = gDirectionalColor.rgb * (gDirectionalIntensity * cloudSolarVisibility);
            frame.sunVisibility = shadowVisibility;
            frame.ambientDiffuse = ambient.diffuse;
            frame.ambientSpecular = ambient.specular;
            frame.lightmap = surfaceLightmap;
            frame.lightmapWeight = surfaceLightmapWeight;
            frame.lightProbes = !costNoLightProbes;
            HikariBeginShadingClassFrame(frame);
            const HikariShadingResponse response = HikariShadeClass(shadingSurface);
            // 付加項は表示参照の色。露出に依らず同じ明るさで足す。
            shadedColor = response.directDiffuse + response.directSpecular + response.indirect +
                HikariDisplayReferredToRadiance(response.additive, gViewExposure);
            specularSum = response.directSpecular;
        }
#else
        if (!programMaterials || HikariMaterialUsesStandardPbrLighting(materialData))
        {
        const float3 directionalRadiance = gDirectionalColor.rgb * (gDirectionalIntensity * cloudSolarVisibility);
        HikariDirectPbrLobes directional =
            HikariEvaluateDirectionalPbrLobes(
                pbrContext,
                l,
                directionalRadiance,
                gDirectionalDir.w);
        directional.diffuse *= shadowVisibility;
        directional.specular *= shadowVisibility;
        float3 ambientDiffuse = ambient.diffuse;
        HikariApplyStyleShading(pbrContext, n, l, directionalRadiance, shadowVisibility, directional, ambientDiffuse);

        HikariDirectPbrLobes local = (HikariDirectPbrLobes)0;
        if (!costNoLocalLights)
        {
            local = AccumulateLocalLightPbrLobes(
                pbrContext,
                input.worldPosWS,
                input.position.xy, geometricNormal,
                HikariForwardVertexMetaReceiveShadow(input.forwardMeta));
        }

        shadedColor = directional.diffuse + directional.specular +
            local.diffuse + local.specular + ambientDiffuse + ambient.specular;
        specularSum = directional.specular + local.specular + ambient.specular;
        // Lit と同じローブを分離し、別のデバッグ用 BRDF を持たない。
        // Post/Fog/SSR を混ぜずに材質と各光源の寄与を調べるための HDR 出力。
        if (gDebugView == HIKARI_DEBUG_VIEW_DIRECT_DIFFUSE)
            return HikariPreExposeView(float4(directional.diffuse + local.diffuse, albedo.a));
        if (gDebugView == HIKARI_DEBUG_VIEW_DIRECTIONAL_SPECULAR)
            return HikariPreExposeView(float4(directional.specular, albedo.a));
        if (gDebugView == HIKARI_DEBUG_VIEW_LOCAL_SPECULAR)
            return HikariPreExposeView(float4(local.specular, albedo.a));
        if (gDebugView == HIKARI_DEBUG_VIEW_INDIRECT_DIFFUSE)
            return HikariPreExposeView(float4(ambientDiffuse, albedo.a));
        if (gDebugView == HIKARI_DEBUG_VIEW_INDIRECT_SPECULAR)
            return HikariPreExposeView(float4(ambient.specular, albedo.a));
#if HIKARI_FORWARD_REFLECTION_CAPTURE
        if ((gDebugView == 0u || gDebugView == 26u || gDebugView == 27u) && !neutralClay)
        {
            // SSR が場面色（Pre-Exposure 済み）と差し替えるので同じ空間で書く。
            fallbackSpecular = float4(HikariPreExpose(ambient.specular, gViewExposure), 1.0f);
            specularResponse = float4(ambient.specularResponse, 1.0f);
        }
        if (gDebugView == 0u && !neutralClay && pbrInputs.subsurface > 0.0f && pbrInputs.subsurfaceRadius > 0.0f)
        {
            // 画面空間の次表面散乱が拡散光だけをぼかす。鏡面と自発光は含めない。
            subsurface = float4(HikariPreExpose((directional.diffuse + local.diffuse + ambientDiffuse) * pbrInputs.subsurface,
                gViewExposure), pbrInputs.subsurfaceRadius);
        }
#endif
        }
        else
        {
            HikariMaterialSurfaceData surface;
            surface.baseColor = albedo.rgb;
            surface.opacity = albedo.a;
            surface.normalWS = n;
            surface.geometricNormalWS = surfaceGeometricNormal;
            surface.metallic = metallic;
            surface.viewWS = v;
            surface.roughness = roughness;
            surface.specularColor = specularColor;
            surface.specularFactor = specularFactor;
            surface.emissive = emissive;
            surface.occlusion = occlusion;
            const HikariMaterialLightingResponse response =
                HikariEvaluateStylizedMaterial(
                    materialData,
                    surface,
                    pbrContext,
                    input.worldPosWS,
                    input.position.xy,
                    input.tangentWS,
                    input.characterRightWS,
                    input.characterForwardWS,
                    input.uv,
                    !doubleSidedBackFace,
                    l,
                    gDirectionalColor.rgb * (gDirectionalIntensity * cloudSolarVisibility),
                    shadowVisibility,
                    ambient.diffuse,
                    ambient.specular,
                    HikariForwardVertexMetaReceiveShadow(input.forwardMeta));
            // 風格化の付加項（縁の光・matcap・布の光沢など）は表示参照の色。露出に依らず同じ明るさで足す。
            shadedColor = response.directDiffuse +
                response.directSpecular +
                response.indirect +
                HikariDisplayReferredToRadiance(response.additive, gViewExposure);
            specularSum = response.directSpecular;
        }
#endif
    }
    // 透過：Blend 材質は不透明の場面色を屈折して透かし、鏡面だけを残す。背景は自分で読むので被覆は 1 に寄せる。
    const bool transmissive = !neutralClay && !costNoMaterialExtras && pbrInputs.transmission > 0.0f &&
        alphaBlended && (gScreenSpaceTraceFlags & HIKARI_SCREEN_SPACE_SCENE_COLOR_CAPTURE_VALID) != 0u;
    if (transmissive)
    {
        const float3 refracted = refract(-v, n, rcp(pbrInputs.ior));
        float2 uvOffset = 0.0f.xx;
        (void)HikariProjectWorldDirectionToUvOffset(input.worldPosWS,
            dot(refracted, refracted) > 1.0e-4f ? refracted : -v, HIKARI_TRANSMISSION_THICKNESS, gViewProj, uvOffset);
        const float2 screenUv = input.position.xy * gScreenParams.zw;
        const float2 refractedUv = clamp(screenUv + uvOffset, gScreenParams.zw, 1.0f - gScreenParams.zw);
        const float3 background = HikariRemovePreExposure(gSceneColorTex.SampleLevel(gLinearClamp, refractedUv, 0.0f).rgb,
            gViewExposure);
        shadedColor = lerp(shadedColor, background * albedo.rgb + specularSum, pbrInputs.transmission);
        albedo.a = lerp(albedo.a, 1.0f, pbrInputs.transmission);
    }
    if (gDebugView == 3)
    {
        return HikariPreExposeView(float4(ApplyFog(shadedColor, input.worldPosWS), albedo.a));
    }

#if HIKARI_MATERIAL_CLASS == HIKARI_MATERIAL_CLASS_MODULE
    const bool transparentEyeHighlight = false;
#else
    const bool transparentEyeHighlight =
        programMaterials && HikariIsTransparentEyeHighlight(materialData) && alphaBlended;
#endif
    // Eye highlight artwork is a compositing layer, not a second PBR shell.
    // Keeping it in straight color here lets the shared transparent return
    // premultiply exactly once below.
    float3 finalColor = transparentEyeHighlight
        ? HikariDisplayReferredToRadiance(albedo.rgb, gViewExposure)
        : ApplyFog(shadedColor + emissive, input.worldPosWS);
#if HIKARI_FORWARD_ENABLE_MATERIAL_FX
    if (!neutralClay &&
        !costNoMaterialExtras &&
        hasStaticMaterialFx)
    {
        finalColor = HikariApplyStaticMaterialFx(
            finalColor,
            input.worldPosWS,
            geometricNormal,
            n,
            v,
            input.position,
            gTimeParams.x,
            surfaceFeatureData);
    }
#endif
#if HIKARI_FORWARD_REFLECTION_CAPTURE
    bool reflectionSupported = !neutralClay && (gDebugView == 0u || gDebugView == 26u || gDebugView == 27u) && !alphaBlended &&
        (materialData.materialFlags & MATERIAL_UNLIT) == 0u &&
        (!programMaterials || HikariMaterialUsesStandardPbrLighting(materialData));
#if HIKARI_FORWARD_ENABLE_MATERIAL_FX
    reflectionSupported = reflectionSupported && !hasStaticMaterialFx;
#endif
    HikariAttenuateReflectionContribution(fallbackSpecular, specularResponse,
        1.0f - HikariForwardFogFactor(input.worldPosWS), reflectionSupported);
    // 散乱は霧の手前で起きる。合成が霧の後なので、霧で減った分だけ差分も減らす。半透明の面は散らさない。
    subsurface = alphaBlended ? 0.0f.xxxx
        : float4(subsurface.rgb * (1.0f - HikariForwardFogFactor(input.worldPosWS)), subsurface.a);
#endif
    return HikariPreExposeView(float4(
        alphaBlended ? finalColor * albedo.a : finalColor,
        albedo.a));
}

#if HIKARI_FORWARD_REFLECTION_CAPTURE
HikariForwardReflectionOutput main(PSInput input)
{
    HikariForwardReflectionOutput result;
    result.color = HikariShadeForwardWithReflections(input, result.fallbackSpecular, result.specularResponse,
        result.subsurface);
    return result;
}
#endif

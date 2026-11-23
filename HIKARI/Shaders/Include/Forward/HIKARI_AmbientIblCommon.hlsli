#ifndef HIKARI_AMBIENT_IBL_COMMON_HLSLI
#define HIKARI_AMBIENT_IBL_COMMON_HLSLI

#include "Include/Surface/HIKARI_SurfacePartition.hlsli"

struct HikariAmbientIblLobes
{
    float3 diffuse;
    float3 specular;
    float3 specularResponse;
};

HikariPbrShadingContext HikariBuildForwardPbrShadingContext(
    float3 baseColor, float metallic, float roughness, float3 specularColor,
    float specularFactor, float3 normal, float3 view, float clearCoat = 0.0f, float clearCoatRoughness = 0.04f)
{
    HikariPbrShadingContext context = HikariBuildPbrShadingContext(
        baseColor, metallic, roughness, specularColor, specularFactor, normal, view);
    HikariApplyEnvironmentBrdf(context);
    HikariApplyClearCoat(context, clearCoat, clearCoatRoughness);
    return context;
}

#if HIKARI_SURFACE_LIGHTING == HIKARI_SURFACE_LIGHTING_MASS
// 大量配置の面の探針の値（PS の入口で頂点の出力から写す）。
static float4 gMassProbeUp;
static float4 gMassProbeDown;
static float2 gMassProbeSky;
#elif HIKARI_SURFACE_LIGHTING != HIKARI_SURFACE_LIGHTING_LIGHTMAP
// 角色卡通の面が mesh shader で頂点ごとに読んだ環境の拡散光（HIKARI_FORWARD_VERTEX_GI_INTERPOLANTS。PS の入口で
// 頂点の出力から写す）。写さない着色器（mesh shader 自身を含む）では 0 のままで、逐画素で探針を読む。
static float4 gVertexGiDiffuse;
static float4 gVertexGiAverage;
#endif

// skyVisibility は空の見える割合（動的 GI と光照贴图が知る。他は 1）。surfaceLightmap.rgb は焼き込んだ E/pi、
// a は焼き込んだ空の見える割合。sampleProbes を偽にすると動的 GI と焼き込み probe を読まず、固定の環境光と空の拡散光
// だけにする（前向きの診断モードが probe の読み出し費用を測る）。
float3 HikariResolveSurfaceDiffuseIrradiance(float3 worldPos, float3 geometricNormal, float3 n, float3 v,
    float4 surfaceLightmap, float surfaceLightmapWeight, out float skyVisibility, bool sampleProbes = true)
{
#if HIKARI_SURFACE_LIGHTING == HIKARI_SURFACE_LIGHTING_LIGHTMAP
    // 光照贴图の面だけを描く PSO。重みは必ず 1 で、探針の命令を持たない。
    skyVisibility = saturate(surfaceLightmap.a);
    return surfaceLightmap.rgb;
#elif HIKARI_SURFACE_LIGHTING == HIKARI_SURFACE_LIGHTING_MASS
    // mesh shader が meshlet ごとに読んだ上向きと下向きを法線で混ぜる。大量配置に光照贴图は無い。
    const float upward = saturate(n.y * 0.5f + 0.5f);
    const float4 massProbes = lerp(gMassProbeDown, gMassProbeUp, upward);
    skyVisibility = lerp(gMassProbeSky.y, gMassProbeSky.x, upward);
    [branch] if (massProbes.a >= 1.0f)
        return massProbes.rgb;
    return massProbes.rgb + (gAmbientColor.rgb * gAmbientIntensity + HikariEvaluateSkyDiffuseIrradiance(n)) *
        (1.0f - massProbes.a);
#else
    skyVisibility = 1.0f;
    const float weight = saturate(surfaceLightmapWeight);
    // Lightmap の全面 coverage は下位 provider を置換する。有効な黒も維持する。光照贴图の面も空の反射を遮る
    // （以前は 1 のままで、室内の床や壁に空が映り、Cycles より 2–5 割明るく青かった）。
    [branch]
    if (weight >= 1.0f)
    {
        skyVisibility = saturate(surfaceLightmap.a);
        return surfaceLightmap.rgb;
    }
    [branch] if (sampleProbes && gVertexGiAverage.a > 0.5f)
    {
        skyVisibility = lerp(gVertexGiDiffuse.a, saturate(surfaceLightmap.a), weight);
        return lerp(gVertexGiDiffuse.rgb, surfaceLightmap.rgb, weight);
    }
    float4 probes = 0.0f.xxxx;
    [branch] if (sampleProbes)
        probes = HikariResolveLightProbeDiffuse(worldPos, geometricNormal, n, v, skyVisibility);
    skyVisibility = lerp(skyVisibility, saturate(surfaceLightmap.a), weight);
    [branch] if (probes.a >= 1.0f)
        return lerp(probes.rgb, surfaceLightmap.rgb, weight);
    // 固定の環境光（中立の確認表示だけが使う）と空の拡散光。
    float3 diffuse = gAmbientColor.rgb * gAmbientIntensity + HikariEvaluateSkyDiffuseIrradiance(n);
    diffuse = probes.rgb + diffuse * (1.0f - probes.a);
    return lerp(diffuse, surfaceLightmap.rgb, weight);
#endif
}

// 全方向の平均の拡散光 E/pi。6 軸の平均は球面調和の 0 次（2 次までの方向の成分は消える）と同じで法線に依らない。
// 角色卡通の平らな補光が使う。
float3 HikariEvaluateAverageDiffuseIrradiance(float3 worldPos, float3 v, float4 surfaceLightmap,
    float surfaceLightmapWeight, bool sampleProbes = true)
{
#if HIKARI_SURFACE_LIGHTING != HIKARI_SURFACE_LIGHTING_LIGHTMAP && HIKARI_SURFACE_LIGHTING != HIKARI_SURFACE_LIGHTING_MASS
    [branch] if (sampleProbes && gVertexGiAverage.a > 0.5f)
    {
        const float weight = saturate(surfaceLightmapWeight);
        return weight >= 1.0f ? surfaceLightmap.rgb : lerp(gVertexGiAverage.rgb, surfaceLightmap.rgb, weight);
    }
#endif
    const float3 axes[6] = {
        float3(1.0f, 0.0f, 0.0f), float3(-1.0f, 0.0f, 0.0f),
        float3(0.0f, 1.0f, 0.0f), float3(0.0f, -1.0f, 0.0f),
        float3(0.0f, 0.0f, 1.0f), float3(0.0f, 0.0f, -1.0f)};
    float3 sum = 0.0f.xxx;
    [unroll] for (uint axis = 0u; axis < 6u; ++axis)
    {
        float skyVisibility;
        sum += HikariResolveSurfaceDiffuseIrradiance(worldPos, axes[axis], axes[axis], v, surfaceLightmap,
            surfaceLightmapWeight, skyVisibility, sampleProbes);
    }
    return sum / 6.0f;
}

// sampleProbes / sampleReflection を偽にすると、probe の読み出し（上の関数）と環境の鏡面反射を省く。前向きの診断モードが
// それぞれの費用を測るための引数で、通常の描画は既定の真のまま。
// nearField は近場の GI（rgb 照り返し E/pi、a 可視性）。探針の間接光は近場で塞がれなかった分だけ届き、塞いだ物の
// 照り返しがそれに代わる。光照贴图の面は焼き込みが近くの遮蔽と照り返しを含むので近場を重ねない。
HikariAmbientIblLobes HikariEvaluateAmbientIblLobes(
    HikariPbrShadingContext context,
    float occlusion,
    float4 nearField,
    float3 worldPos,
    float3 geometricNormal,
    float4 surfaceLightmap,
    float surfaceLightmapWeight,
    bool sampleProbes = true,
    bool sampleReflection = true)
{
    const float3 baseColor = context.baseColor;
    const float roughness = context.roughness;
    const float3 n = context.normal;
    const float3 v = context.view;
    const float3 kD = context.diffuseEnergyWeight;

    float skyVisibility;
    const float3 diffuseIbl = HikariResolveSurfaceDiffuseIrradiance(
        worldPos, geometricNormal, n, v, surfaceLightmap, surfaceLightmapWeight, skyVisibility, sampleProbes);
#if HIKARI_SURFACE_LIGHTING == HIKARI_SURFACE_LIGHTING_LIGHTMAP
    const float nearWeight = 0.0f;
#else
    const float nearWeight = saturate(gSsaoDiffuseStrength) * (1.0f - saturate(surfaceLightmapWeight));
#endif
    const float visibility = lerp(1.0f, saturate(nearField.a), nearWeight);
    float3 diffuse =
        kD * baseColor * (diffuseIbl * visibility + nearField.rgb * nearWeight);

    // 空が遮られた所では空の反射の代わりに周囲の照り返し（拡散の E/pi）を映す（Lagarde の鏡面遮蔽）。
    const float skyOcclusion = saturate(pow(context.ndotView + skyVisibility, exp2(-16.0f * roughness - 1.0f)) -
        1.0f + skyVisibility);
    float3 specular = 0.0f.xxx;
    [branch] if (sampleReflection)
        specular = HikariSampleEnvironmentReflection(
            worldPos, normalize(reflect(-v, n)), roughness, skyOcclusion, diffuseIbl) * context.environmentSpecularResponse;
    float3 specularResponse = context.environmentSpecularResponse;
    if (context.clearCoat > 0.0f)
    {
        // コートの環境反射。基底の応答は HikariApplyClearCoat で既にコートの Fresnel 分だけ減っている。
        const float2 coatBrdf = HikariAnalyticEnvBrdf(context.ndotView, context.clearCoatRoughness);
        const float coatResponse = (HIKARI_CLEAR_COAT_F0 * coatBrdf.x + coatBrdf.y) * context.clearCoat;
        [branch] if (sampleReflection)
            specular += HikariSampleEnvironmentReflection(worldPos, normalize(reflect(-v, n)),
                context.clearCoatRoughness, skyOcclusion, diffuseIbl) * coatResponse;
        specularResponse += coatResponse.xxx;
    }

    const float materialAo = saturate(occlusion);
    const float specularAo = lerp(
        1.0f,
        materialAo * visibility,
        saturate(roughness * roughness) *
            saturate(gSsaoSpecularStrength));
    HikariAmbientIblLobes result;
    result.diffuse = diffuse * materialAo;
    result.specular = specular * specularAo;
    result.specularResponse = specularResponse * specularAo;
    return result;
}

float3 HikariEvaluateAmbientIbl(
    HikariPbrShadingContext context,
    float occlusion,
    float4 nearField,
    float3 worldPos,
    float3 geometricNormal,
    float4 surfaceLightmap,
    float surfaceLightmapWeight)
{
    const HikariAmbientIblLobes lobes = HikariEvaluateAmbientIblLobes(
        context, occlusion, nearField, worldPos, geometricNormal, surfaceLightmap, surfaceLightmapWeight);
    return lobes.diffuse + lobes.specular;
}

#endif

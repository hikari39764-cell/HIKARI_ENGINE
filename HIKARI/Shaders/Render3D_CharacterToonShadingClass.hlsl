// 角色卡通の着色の類。公开着色层（HIKARI/ShadingClass.hlsli）だけで書く模块の類の原文で、HIKARI.CharacterKit へ移す
// までは引擎が烹饪して使う（目录の Render3D_GpuDrivenModule*PS）。名前は Toon で始め、引擎の名前と重ねない。
//
// 式は Blender の卡通描画の節点と対：
//   受光の法線 N' = lerp(N, normalize(位置 − 頭の中心), 球面の度合い)（顔の凹凸を受光から消す）
//   光の量 I = N'·L × lerp(1, 影, 影を受ける度合い)、明るさの重み f = 直線の段（I が閾値から閾値 + 幅）
//   卡通色 = 基本色 × lerp(暗面色, 明面色, f) + 補光
//   補光 = lerp(環境の拡散光, 基本色 × 全方向の平均の環境光, 平らさ) × 補光色 × 補光の強さ
//     （平らさ 1 で法線に依らない一様な持ち上げ。Blender の Ambient の加算、MToon の GI Equalization と同じ考え）
//   縁の重み k = 直線の段（facing が縁の閾値から閾値 + 縁の幅）× max(0, N·縁の向き) × 縁の強さ、
//     facing = 1 − |N·V|^e（Layer Weight の Facing、e は Blend b から b < 0.5 ? 2b : 0.5 / (1 − b)）
//   表示色 = Screen(卡通色, 縁の色 × k) = c + 縁の色 × k × (1 − c)
// 顔の SDF（貼り図がある時、主光だけ）：f = lerp(f, smoothstep(t − w, t + w, sdf) × 影, 度合い)、
//   t = saturate(0.5 + ずらし − 正面の光 × 0.5)（光が真正面で 0、真横で 0.5、背後で 1）
// 縁の光は受光の法線でなく本来の法線 N を使う（Blender も縁は形の法線）。主光は暗部も暗面色で塗り、局所光は明部だけを
// 足して暗面色を二重に足さない。鏡面と IBL の鏡面は無い。
#include "HIKARI/ShadingClass.hlsli"
#include "HIKARI/ShaderLib.hlsli"

// 類の位（材質の shadingFeatures）。
static const uint TOON_FEATURE_FRESNEL_RIM = 1u << 0u;
// 資源の槽（材質 program の応答の資源の並び）。
static const uint TOON_RESOURCE_FACE_SDF = 3u;
static const uint TOON_RESOURCE_MASK = 4u;

struct ToonParameters
{
    float3 shadowColor;
    float threshold;
    float3 litColor;
    float softness;
    float3 fillColor;
    float fillStrength;
    float3 rimColor;
    float rimStrength;
    float3 rimDirection; // 世界空間。0 なら向きの重みを掛けない（全周の縁）
    float rimWidth;      // facing の閾値
    float rimSoftness;
    float rimFacingBlend;
    float receiveShadow;   // 1 で投影を受ける、0 で受けない（顔の髪の影や凹凸の影を消す）
    float faceSphere;      // 受光の法線を頭の球へ寄せる度合い。0 で使わない
    float fillFlatness;    // 補光を法線に依らない平均の環境光へ寄せる度合い（0 で法線どおり、1 で一様）
    float faceSdf;         // 主光の明部を顔の SDF の貼り図で決める度合い（0 で使わない）
    float faceSdfSoftness; // SDF の境の幅
    float faceSdfOffset;   // SDF の閾値のずらし
    float faceSdfFlipU;    // 1 で貼り図の左右を逆に読む（描き方の向きの違いを合わせる）
};

// 値は引数の塊の槽 30〜37（材質の節点の静的な求値と同じ並び）。頭の中心は槽 36 の xyz で、錨点として網格着色器が
// 蒙皮する（HikariShadingAnchor）。
ToonParameters ToonLoadParameters()
{
    const float4 shadow = HikariShadingParameter(30u, float4(0.50f, 0.47f, 0.74f, 0.30f));
    const float4 lit = HikariShadingParameter(31u, float4(1.0f, 0.97f, 0.98f, 0.025f));
    const float4 fill = HikariShadingParameter(32u, 1.0f.xxxx);
    const float4 rim = HikariShadingParameter(33u, float4(1.0f, 0.45f, 0.82f, 0.9f));
    const float4 rimDirection = HikariShadingParameter(34u, float4(0.8f, 0.4f, -0.45f, 0.55f));
    const float4 shape = HikariShadingParameter(35u, float4(0.04f, 0.35f, 1.0f, 0.0f));
    const float4 face = HikariShadingParameter(36u, float4(0.0f, 0.0f, 0.0f, 1.0f));
    const float4 faceSdf = HikariShadingParameter(37u, float4(0.0f, 0.02f, 0.0f, 0.0f));
    ToonParameters toon;
    toon.shadowColor = shadow.rgb;
    toon.threshold = shadow.w;
    toon.litColor = lit.rgb;
    toon.softness = lit.w;
    toon.fillColor = fill.rgb;
    toon.fillStrength = fill.w;
    toon.rimColor = rim.rgb;
    toon.rimStrength = rim.w;
    toon.rimDirection = rimDirection.xyz;
    toon.rimWidth = rimDirection.w;
    toon.rimSoftness = shape.x;
    toon.rimFacingBlend = shape.y;
    toon.receiveShadow = shape.z;
    toon.faceSphere = shape.w;
    toon.fillFlatness = face.w;
    toon.faceSdf = faceSdf.x;
    toon.faceSdfSoftness = faceSdf.y;
    toon.faceSdfOffset = faceSdf.z;
    toon.faceSdfFlipU = faceSdf.w;
    return toon;
}

// 受光に使う法線。center は蒙皮して世界へ移した頭の中心。
float3 ToonLightingNormal(ToonParameters toon, float3 normal, float3 position, float3 center)
{
    const float3 offset = position - center;
    const float distance = length(offset);
    if (toon.faceSphere <= 0.0f || distance < 1.0e-5f)
        return normal;
    return normalize(lerp(normal, offset / distance, saturate(toon.faceSphere)));
}

// 光源一つぶんの光の量 I。visibility はその光源の影（1 で照らされる）。
float ToonLightAmount(ToonParameters toon, float3 lightingNormal, float3 toLight, float visibility)
{
    return dot(lightingNormal, toLight) * lerp(1.0f, visibility, saturate(toon.receiveShadow));
}

// I から明部の重み f。
float ToonLitWeight(ToonParameters toon, float lightAmount)
{
    return saturate((lightAmount - toon.threshold) / max(toon.softness, 0.0001f));
}

// 顔の SDF の明部の重み。sdf は光の来る側で左右を合わせて引いた貼り図の値、forwardLight は頭の水平面へ落とした
// 光と顔の正面の内積。
float ToonFaceSdfWeight(ToonParameters toon, float sdf, float forwardLight)
{
    const float threshold = saturate(0.5f + toon.faceSdfOffset - forwardLight * 0.5f);
    const float width = max(toon.faceSdfSoftness, 0.0001f);
    return smoothstep(threshold - width, threshold + width, sdf);
}

// 顔の SDF の貼り図を引く。頭の基準（蒙皮した模型の +X を右、+Z を前）の水平面へ光を落とし、光が右からなら u のまま、
// 左からなら u を返す（faceSdfFlipU で逆）。貼り図か頭の基準が無ければ負を返す。
float ToonSampleFaceSdf(ToonParameters toon, float2 uv, float3 lightDirection, out float forwardLight)
{
    forwardLight = 0.0f;
    const float3 characterRight = HikariShadingCharacterRight();
    if (!HikariShadingHasTexture(TOON_RESOURCE_FACE_SDF) || dot(characterRight, characterRight) < 1.0e-5f)
    {
        return -1.0f;
    }
    const float3 right = normalize(characterRight);
    const float3 characterForward = HikariShadingCharacterForward();
    float3 forward = characterForward - right * dot(right, characterForward);
    if (dot(forward, forward) < 1.0e-5f)
    {
        return -1.0f;
    }
    forward = normalize(forward);
    const float3 up = normalize(cross(forward, right));
    float3 planarLight = lightDirection - up * dot(lightDirection, up);
    planarLight = dot(planarLight, planarLight) > 1.0e-5f ? normalize(planarLight) : forward;
    forwardLight = dot(planarLight, forward);
    const bool fromRight = dot(planarLight, right) >= 0.0f;
    float2 faceUv = uv;
    faceUv.x = fromRight != (toon.faceSdfFlipU > 0.5f) ? faceUv.x : 1.0f - faceUv.x;
    return HikariShadingTextureClamp(TOON_RESOURCE_FACE_SDF, saturate(faceUv), 0.5f.xxxx).r;
}

// 光源一つぶんの拡散。radiance は影図の影を含まない輝度、stylizedVisibility は演出の強さを掛けた影。
float3 ToonDirectDiffuse(ToonParameters toon, float3 baseColor, float3 lightingNormal, float3 toLight, float3 radiance,
    float stylizedVisibility, float2 uv, bool primaryLight)
{
    // 影は光の量 I に入る。放射輝度には掛けない（暗部は暗面色で塗る）。
    float lit = ToonLitWeight(toon, ToonLightAmount(toon, lightingNormal, toLight, stylizedVisibility));
    // 主光は顔の SDF が明部を決められる（影を受ける度合いは法線の時と同じく掛ける）。
    [branch] if (primaryLight && toon.faceSdf > 0.0f)
    {
        float forwardLight;
        const float sdf = ToonSampleFaceSdf(toon, uv, toLight, forwardLight);
        if (sdf >= 0.0f)
        {
            const float shadow = lerp(1.0f, stylizedVisibility, saturate(toon.receiveShadow));
            lit = lerp(lit, ToonFaceSdfWeight(toon, sdf, forwardLight) * shadow, saturate(toon.faceSdf));
        }
    }
    const float3 tone = primaryLight ? lerp(toon.shadowColor, toon.litColor, lit) : toon.litColor * lit;
    return baseColor * tone * radiance / HIKARI_PI;
}

// 補光：場面の環境拡散光（基本色を含む）を補光色と強さで染める。flatAmbientDiffuse は基本色 × 全方向の平均の環境光。
float3 ToonFill(ToonParameters toon, float3 ambientDiffuse, float3 flatAmbientDiffuse)
{
    return lerp(ambientDiffuse, flatAmbientDiffuse, saturate(toon.fillFlatness)) * toon.fillColor *
        max(toon.fillStrength, 0.0f);
}

// 縁の重み k（0 以上）。
float ToonRimWeight(ToonParameters toon, float3 normal, float3 view)
{
    const float blend = clamp(toon.rimFacingBlend, 0.0f, 0.99999f);
    const float exponent = max(blend < 0.5f ? 2.0f * blend : 0.5f / (1.0f - blend), 0.0001f);
    const float facing = 1.0f - pow(max(abs(dot(normal, view)), 1.0e-6f), exponent);
    const float band = saturate((facing - toon.rimWidth) / max(toon.rimSoftness, 0.0001f));
    const float directionLength = length(toon.rimDirection);
    const float alignment =
        directionLength > 1.0e-4f ? max(0.0f, dot(normal, toon.rimDirection / directionLength)) : 1.0f;
    return band * alignment * max(toon.rimStrength, 0.0f);
}

// 表示上の卡通色 cel に縁の光を Screen 合成するときの付加項（表示参照）。k は 0..1 に収める。cel が 1 を超える所は
// 足さない（Blender は引くが、表示で 1 に切られて同じ見た目になる）。
float3 ToonRim(ToonParameters toon, float3 normal, float3 view, float3 cel)
{
    return toon.rimColor * saturate(ToonRimWeight(toon, normal, view)) * max(1.0f - cel, 0.0f);
}

// Fresnel の縁の光（材質の FresnelRim 節点。槽 6 の色と強さ、槽 7 の Power・幅・光への揃え）。遮罩の貼り図の b が掛かる。
float3 ToonFresnelRim(float3 normal, float3 view, float3 sunDirection, float2 uv)
{
    const float4 color = HikariShadingParameter(6u, float4(0.55f, 0.68f, 1.0f, 1.0f));
    const float4 control = HikariShadingParameter(7u, float4(4.0f, 0.22f, 1.0f, 0.0f));
    const float4 mask = HikariShadingTextureWrap(TOON_RESOURCE_MASK, uv, 1.0f.xxxx);
    const float viewEdge = 1.0f - saturate(dot(normal, view));
    const float width = max(saturate(control.y), 0.001f);
    // 幅が見える縁の帯を決め、Power はその帯の中の形だけを変える。
    const float band = smoothstep(1.0f - width, 1.0f, viewEdge);
    const float rim = pow(saturate(band), max(0.1f, control.x * 0.25f));
    const float lightAlignment = lerp(1.0f, saturate(dot(normal, sunDirection)), saturate(control.z));
    return color.rgb * color.w * rim * lightAlignment * mask.b;
}

HikariShadingResponse HikariShadeClass(HikariShadingSurface surface)
{
    const ToonParameters toon = ToonLoadParameters();
    // 受光の法線（顔は頭の球へ寄せる）。
    const float3 lightingNormal = ToonLightingNormal(toon, surface.normal, surface.worldPosition, HikariShadingAnchor());
    HikariShadingResponse response = (HikariShadingResponse)0;
    response.directDiffuse = ToonDirectDiffuse(toon, surface.baseColor, lightingNormal, HikariShadingSunDirection(),
        HikariShadingSunRadiance(), HikariShadingShadowStrength(HikariShadingSunVisibility()), surface.uv, true);
    const HikariShadingLightList lights = HikariShadingLocalLights();
    [loop] for (uint lightIndex = 0u; lightIndex < lights.count; ++lightIndex)
    {
        HikariShadingLight light;
        if (!HikariShadingLocalLight(lights, lightIndex, light))
            continue;
        response.directDiffuse += ToonDirectDiffuse(toon, surface.baseColor, lightingNormal, light.direction,
            light.radiance, HikariShadingShadowStrength(light.visibility), surface.uv, false);
    }
    // 補光（IBL の鏡面は足さない）。平らな補光は平らさが 0 の材質では読まない。
    float3 flatAmbientDiffuse = HikariShadingAmbientDiffuse();
    [branch] if (toon.fillFlatness > 0.0f)
        flatAmbientDiffuse = surface.baseColor * HikariShadingAverageAmbient();
    response.indirect = ToonFill(toon, HikariShadingAmbientDiffuse(), flatAmbientDiffuse);
    if ((HikariShadingFeatures() & TOON_FEATURE_FRESNEL_RIM) != 0u)
        response.additive += ToonFresnelRim(surface.normal, surface.view, HikariShadingSunDirection(), surface.uv);
    // 縁の光は表示上の卡通色に Screen 合成する。
    response.additive += ToonRim(toon, surface.normal, surface.view,
        HikariShadingRadianceToDisplay(response.directDiffuse + response.indirect));
    return response;
}

#include "HIKARI/ShadingClassForward.hlsli"

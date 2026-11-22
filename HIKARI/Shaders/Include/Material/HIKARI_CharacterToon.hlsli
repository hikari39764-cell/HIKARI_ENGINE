#ifndef HIKARI_CHARACTER_TOON_INCLUDED
#define HIKARI_CHARACTER_TOON_INCLUDED

// 角色卡通の着色（純関数）。材質データも場面の定数も読まず、引数だけで値が決まる。
// 材質の着色器（HIKARI_StylizedMaterial）と ShaderPlayground の試験が同じ関数を通す。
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
// 縁の光は受光の法線でなく本来の法線 N を使う（Blender も縁は形の法線）。
struct HikariCharacterToonParameters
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
    float receiveShadow; // 1 で投影を受ける、0 で受けない（顔の髪の影や凹凸の影を消す）
    float faceSphere;    // 受光の法線を頭の球へ寄せる度合い。0 で使わない
    float3 faceCenter;   // 頭の中心（模型の束縛姿勢の空間）。頂点と同じ関節で蒙皮して画素へ渡す
    float fillFlatness;  // 補光を法線に依らない平均の環境光へ寄せる度合い（0 で法線どおり、1 で一様）
    float faceSdf;         // 主光の明部を顔の SDF の貼り図で決める度合い（0 で使わない）
    float faceSdfSoftness; // SDF の境の幅
    float faceSdfOffset;   // SDF の閾値のずらし
    float faceSdfFlipU;    // 1 で貼り図の左右を逆に読む（描き方の向きの違いを合わせる）
};

// 受光に使う法線。center は蒙皮して世界へ移した頭の中心。
float3 HikariCharacterToonLightingNormal(
    HikariCharacterToonParameters toon, float3 normal, float3 position, float3 center)
{
    const float3 offset = position - center;
    const float distance = length(offset);
    if (toon.faceSphere <= 0.0f || distance < 1.0e-5f)
        return normal;
    return normalize(lerp(normal, offset / distance, saturate(toon.faceSphere)));
}

// 光源一つぶんの光の量 I。visibility はその光源の影（1 で照らされる）。
float HikariCharacterToonLightAmount(
    HikariCharacterToonParameters toon, float3 lightingNormal, float3 toLight, float visibility)
{
    return dot(lightingNormal, toLight) * lerp(1.0f, visibility, saturate(toon.receiveShadow));
}

// I から明部の重み f。
float HikariCharacterToonLitWeight(HikariCharacterToonParameters toon, float lightAmount)
{
    return saturate((lightAmount - toon.threshold) / max(toon.softness, 0.0001f));
}

// 顔の SDF の明部の重み。sdf は光の来る側で左右を合わせて引いた貼り図の値、forwardLight は頭の水平面へ落とした
// 光と顔の正面の内積。
float HikariCharacterToonFaceSdfWeight(HikariCharacterToonParameters toon, float sdf, float forwardLight)
{
    const float threshold = saturate(0.5f + toon.faceSdfOffset - forwardLight * 0.5f);
    const float width = max(toon.faceSdfSoftness, 0.0001f);
    return smoothstep(threshold - width, threshold + width, sdf);
}

// 光源一つぶんの拡散の色の係数（放射輝度と 1/π を掛ける前）。lit は明部の重み f。主光は暗部も暗面色で塗り、
// 局所光は明部だけを足して暗面色を二重に足さない。
float3 HikariCharacterToonDiffuseTone(HikariCharacterToonParameters toon, float lit, bool primaryLight)
{
    return primaryLight ? lerp(toon.shadowColor, toon.litColor, lit) : toon.litColor * lit;
}

// 補光：場面の環境拡散光（基本色を含む）を補光色と強さで染める。flatAmbientDiffuse は基本色 × 全方向の平均の
// 環境光（法線・遮蔽・Fresnel に依らない）。
float3 HikariCharacterToonFill(HikariCharacterToonParameters toon, float3 ambientDiffuse, float3 flatAmbientDiffuse)
{
    return lerp(ambientDiffuse, flatAmbientDiffuse, saturate(toon.fillFlatness)) * toon.fillColor *
        max(toon.fillStrength, 0.0f);
}

// 縁の重み k（0 以上）。
float HikariCharacterToonRimWeight(HikariCharacterToonParameters toon, float3 normal, float3 view)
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

// 表示上の卡通色 cel に縁の光を Screen 合成するときの付加項（表示参照）。k は Mix 節点の係数と同じく
// 0..1 に収める。cel が 1 を超える所は足さない（Blender は引くが、表示で 1 に切られて同じ見た目になる）。
float3 HikariCharacterToonRim(HikariCharacterToonParameters toon, float3 normal, float3 view, float3 cel)
{
    return toon.rimColor * saturate(HikariCharacterToonRimWeight(toon, normal, view)) * max(1.0f - cel, 0.0f);
}

#endif

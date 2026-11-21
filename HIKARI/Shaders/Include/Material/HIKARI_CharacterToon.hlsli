#ifndef HIKARI_CHARACTER_TOON_INCLUDED
#define HIKARI_CHARACTER_TOON_INCLUDED

// 角色卡通の着色（純関数）。材質データも場面の定数も読まず、引数だけで値が決まる。
// 材質の着色器（HIKARI_StylizedMaterial）と ShaderPlayground の試験が同じ関数を通す。
// 式は Blender の卡通描画の節点と対：
//   光の量 I = N·L × 影、明るさの重み f = 直線の段（I が閾値から閾値 + 幅）
//   卡通色 = 基本色 × lerp(暗面色, 明面色, f) + 基本色 × 環境光 × 補光色 × 補光の強さ
//   縁の重み k = 直線の段（facing が縁の閾値から閾値 + 縁の幅）× max(0, N·縁の向き) × 縁の強さ、
//     facing = 1 − |N·V|^e（Layer Weight の Facing、e は Blend b から b < 0.5 ? 2b : 0.5 / (1 − b)）
//   表示色 = Screen(卡通色, 縁の色 × k) = c + 縁の色 × k × (1 − c)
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
};

// I から明部の重み f。
float HikariCharacterToonLitWeight(HikariCharacterToonParameters toon, float lightAmount)
{
    return saturate((lightAmount - toon.threshold) / max(toon.softness, 0.0001f));
}

// 光源一つぶんの拡散の色の係数（放射輝度と 1/π を掛ける前）。主光は暗部も暗面色で塗り、
// 局所光は明部だけを足して暗面色を二重に足さない。
float3 HikariCharacterToonDiffuseTone(HikariCharacterToonParameters toon, float lightAmount, bool primaryLight)
{
    const float lit = HikariCharacterToonLitWeight(toon, lightAmount);
    return primaryLight ? lerp(toon.shadowColor, toon.litColor, lit) : toon.litColor * lit;
}

// 補光：場面の環境拡散光（基本色を含む）を補光色と強さで染める。
float3 HikariCharacterToonFill(HikariCharacterToonParameters toon, float3 ambientDiffuse)
{
    return ambientDiffuse * toon.fillColor * max(toon.fillStrength, 0.0f);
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

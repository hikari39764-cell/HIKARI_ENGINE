#ifndef HIKARI_CHARACTER_TOON_MATERIAL_INCLUDED
#define HIKARI_CHARACTER_TOON_MATERIAL_INCLUDED

#include "Include/Material/HIKARI_MaterialProgramData.hlsli"
#include "Include/Material/HIKARI_CharacterToon.hlsli"

// 角色卡通の値は応答の枠 30〜37（C++ の HIKARI_MaterialProgramStaticEvaluator と同じ並び）。
// 画素の着色と、頭の中心を蒙皮する頂点・網目の段の両方が読む。
HikariCharacterToonParameters HikariLoadCharacterToonParameters(HikariMeshMaterialData materialData)
{
    const float4 shadow = HikariLoadMaterialProgramParameter(materialData, 30u, float4(0.50f, 0.47f, 0.74f, 0.30f));
    const float4 lit = HikariLoadMaterialProgramParameter(materialData, 31u, float4(1.0f, 0.97f, 0.98f, 0.025f));
    const float4 fill = HikariLoadMaterialProgramParameter(materialData, 32u, 1.0f.xxxx);
    const float4 rim = HikariLoadMaterialProgramParameter(materialData, 33u, float4(1.0f, 0.45f, 0.82f, 0.9f));
    const float4 rimDirection =
        HikariLoadMaterialProgramParameter(materialData, 34u, float4(0.8f, 0.4f, -0.45f, 0.55f));
    const float4 shape = HikariLoadMaterialProgramParameter(materialData, 35u, float4(0.04f, 0.35f, 1.0f, 0.0f));
    const float4 face = HikariLoadMaterialProgramParameter(materialData, 36u, float4(0.0f, 0.0f, 0.0f, 1.0f));
    const float4 faceSdf = HikariLoadMaterialProgramParameter(materialData, 37u, float4(0.0f, 0.02f, 0.0f, 0.0f));
    HikariCharacterToonParameters toon;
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
    toon.faceCenter = face.xyz;
    toon.fillFlatness = face.w;
    toon.faceSdf = faceSdf.x;
    toon.faceSdfSoftness = faceSdf.y;
    toon.faceSdfOffset = faceSdf.z;
    toon.faceSdfFlipU = faceSdf.w;
    return toon;
}

// 頭の中心（束縛姿勢の模型空間）。角色卡通で球面の受光を使う材質だけが持ち、他は原点。
float3 HikariLoadCharacterToonFaceCenter(HikariMeshMaterialData materialData)
{
    if ((HikariStylizedFeatures(materialData) & HIKARI_STYLIZED_CHARACTER_TOON) == 0u)
        return 0.0f.xxx;
    const HikariCharacterToonParameters toon = HikariLoadCharacterToonParameters(materialData);
    return toon.faceSphere > 0.0f ? toon.faceCenter : 0.0f.xxx;
}

#endif

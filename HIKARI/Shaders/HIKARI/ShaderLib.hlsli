#ifndef HIKARI_SHADER_LIB_HLSLI
#define HIKARI_SHADER_LIB_HLSLI

// 着色器の共通関数ライブラリ（公开着色层）。エンジンの着色器、プロジェクトの着色器、ShaderPlayground が同じものを
// 使う（項目・模块は "HIKARI/ShaderLib.hlsli" として include する）。どれも引数だけで計算し、エンジンの定数バッファや
// テクスチャを読まないので、束縛の文脈（HIKARI/ShaderContext.hlsli）を持たず、どの入口の头とも一緒に使える。
//
//   哈希と噪声  Include/Math/HIKARI_Noise.hlsli（周期付きの値・勾配・細胞噪声）、
//               Include/Post/HIKARI_PostHash.hlsli（HikariHash12、IGN）
//   有限値      Include/Math/HIKARI_FiniteMath.hlsli
//   PBR         Include/HIKARI_PbrCommon.hlsli（GGX、Fresnel、拡散と鏡面）
//   曲線        Include/Lib/HIKARI_LibCurves.hlsli（remap、bias/gain、緩急、脈、量子化）
//   UV          Include/Lib/HIKARI_LibUv.hlsli（回転、極座標、序列、ねじり）
//   形          Include/Lib/HIKARI_LibShapes.hlsli（2D/3D の SDF と合わせ方）
//   色          Include/Lib/HIKARI_LibColor.hlsli（sRGB、HSV、彩度とコントラスト、合成）
//   光          Include/Lib/HIKARI_LibLighting.hlsli（Lambert、半 Lambert、包み込み、縁、卡通の段、MatCap）
//   抖動        Include/Lib/HIKARI_LibDither.hlsli（Bayer）
//
// 新しく書く着色器はここを使う。水面、絵画風の殻、
// 後処理の風格化（HikariStylizeValueNoise）、後処理の彩度（Rec.601 の HikariPostLuma / HikariApplySaturation）、
// 雲（範囲 0 を避ける HikariCloudRemap）にある似た関数は計算が少しずつ違い、合わせると既存の見た目が変わるので、
// それぞれの場所に残している。
#include "Include/Math/HIKARI_Noise.hlsli" // HIKARI_PUBLIC
#include "Include/Math/HIKARI_FiniteMath.hlsli" // HIKARI_PUBLIC
#include "Include/Post/HIKARI_PostHash.hlsli" // HIKARI_PUBLIC
#include "Include/Lib/HIKARI_LibCurves.hlsli" // HIKARI_PUBLIC
#include "Include/Lib/HIKARI_LibUv.hlsli" // HIKARI_PUBLIC
#include "Include/Lib/HIKARI_LibShapes.hlsli" // HIKARI_PUBLIC
#include "Include/Lib/HIKARI_LibColor.hlsli" // HIKARI_PUBLIC
#include "Include/Lib/HIKARI_LibLighting.hlsli" // HIKARI_PUBLIC
#include "Include/Lib/HIKARI_LibDither.hlsli" // HIKARI_PUBLIC

#endif

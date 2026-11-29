#ifndef HIKARI_POST_EFFECT_HLSLI
#define HIKARI_POST_EFFECT_HLSLI

// 項目の後処理（.hposteffect の着色器）の入口。束縛の合同は ../Include/Post/HIKARI_PostEffectInterface.hlsli で、
// その中身の哈希が .hshader の engineInterface.hash（HIKARI_PostEffectShaderContract.h）。
// 使えるもの：b0 の共通値（gTime、gIntensity、gUser など）と入力の構造体 HikariPostEffectInput、哈希関数
// （HikariHash12、IGN）、.hposteffect で inputs:["SurfaceFeatureMask"] を宣言した時の面の分類（HikariPostHasGroup など、t2）、
// inputs:["SceneDepth"] を宣言した時の不透明の深度（HikariPostSceneDepth・HikariPostReadInverseDepth、t1）、
// inputs:["ScreenLayers"] を宣言した時の着色の類の屏幕深度层（HikariPostScreenLayers・HikariPostScreenLayerDepth、t3）。
// 宣言していない入力の貼り図を使う着色器は読み込みで拒まれる。
// 場面の色（t0）と標本器（s0）は着色器が自分で宣言して必ず使う（使わないと外され、合同の「b0・t0・s0」を満たさない）。
#include "ShaderContext.hlsli"
#if defined(HIKARI_SHADER_CONTEXT) && HIKARI_SHADER_CONTEXT != HIKARI_SHADER_CONTEXT_POST_EFFECT
#error "HIKARI/PostEffect.hlsli cannot share a shader with another binding-context header (see HIKARI/ShaderContext.hlsli)"
#endif
#define HIKARI_SHADER_CONTEXT HIKARI_SHADER_CONTEXT_POST_EFFECT

#include "../Include/Post/HIKARI_PostEffectInterface.hlsli" // HIKARI_PUBLIC
#include "../Include/Post/HIKARI_PostHash.hlsli" // HIKARI_PUBLIC
#include "../Include/Post/HIKARI_PostSurfaceMask.hlsli" // HIKARI_PUBLIC
#include "../Include/Post/HIKARI_PostSurfaceInputs.hlsli" // HIKARI_PUBLIC
#include "../Include/Post/HIKARI_PostScreenLayers.hlsli" // HIKARI_PUBLIC

#endif

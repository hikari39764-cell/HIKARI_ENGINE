#ifndef HIKARI_PROJECT_FULLSCREEN_HLSLI
#define HIKARI_PROJECT_FULLSCREEN_HLSLI

#include "ShaderContext.hlsli"
#if defined(HIKARI_SHADER_CONTEXT) && HIKARI_SHADER_CONTEXT != HIKARI_SHADER_CONTEXT_FULLSCREEN
#error "HIKARI/Fullscreen.hlsli cannot share a shader with another binding-context header (see HIKARI/ShaderContext.hlsli)"
#endif
#define HIKARI_SHADER_CONTEXT HIKARI_SHADER_CONTEXT_FULLSCREEN

#include "../Include/Post/HIKARI_ScreenReadability.hlsli"

Texture2D<float4> HikariProjectInput : register(t0);
SamplerState HikariProjectLinearClamp : register(s0);

struct HikariProjectFullscreenVertex {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

#endif

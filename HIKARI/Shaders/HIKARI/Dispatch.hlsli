#ifndef HIKARI_PROJECT_DISPATCH_HLSLI
#define HIKARI_PROJECT_DISPATCH_HLSLI

#include "ShaderContext.hlsli"
#if defined(HIKARI_SHADER_CONTEXT) && HIKARI_SHADER_CONTEXT != HIKARI_SHADER_CONTEXT_DISPATCH
#error "HIKARI/Dispatch.hlsli cannot share a shader with another binding-context header (see HIKARI/ShaderContext.hlsli)"
#endif
#define HIKARI_SHADER_CONTEXT HIKARI_SHADER_CONTEXT_DISPATCH

#define HIKARI_PROJECT_DISPATCH_THREADS_X 8
#define HIKARI_PROJECT_DISPATCH_THREADS_Y 8
#define HIKARI_PROJECT_DISPATCH_THREADS_Z 1

cbuffer HikariProjectDispatchParams : register(b0)
{
    uint gHikariDispatchWidth;
    uint gHikariDispatchHeight;
    uint gHikariDispatchFrameIndex;
    uint gHikariDispatchReserved;
};

Texture2D<float4> gHikariDispatchInput : register(t0);
RWTexture2D<float4> gHikariDispatchOutput : register(u0);

bool HikariProjectDispatchInBounds(uint2 pixel)
{
    return pixel.x < gHikariDispatchWidth &&
        pixel.y < gHikariDispatchHeight;
}

#endif

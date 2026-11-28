#ifndef HIKARI_SHADING_CLASS_FORWARD_HLSLI
#define HIKARI_SHADING_CLASS_FORWARD_HLSLI

// 着色の類の原文の最後に include する：引擎の前向き不透明の PS の本体（入口 main）。HikariShadeClass はこの前に定義する。
#if !defined(HIKARI_SHADING_CLASS_HLSLI)
#error "include HIKARI/ShadingClass.hlsli first"
#endif
#include "../Render3D_StaticPS.hlsl"

#endif

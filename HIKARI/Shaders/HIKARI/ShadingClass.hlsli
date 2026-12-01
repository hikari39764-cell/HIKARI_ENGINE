#ifndef HIKARI_SHADING_CLASS_HLSLI
#define HIKARI_SHADING_CLASS_HLSLI

// 着色の類：模块が引擎の前向き不透明の着色へ足す光の応答。材質の着色の類が模块の類の面だけを、引擎がこの原文から
// 編んだ前向きの PSO で描く（標準 PBR・風格化の経路は持たない）。原文の形（文件が編訳の根）：
//   #include "HIKARI/ShadingClass.hlsli"
//   … 類の定数と関数 …
//   HikariShadingResponse HikariShadeClass(HikariShadingSurface surface) { … }
//   #include "HIKARI/ShadingClassForward.hlsli"   // 最後。ここから引擎の前向きの PS の本体が続く
// 変体の宏（HIKARI_MATERIAL_CLASS・HIKARI_SURFACE_LIGHTING など）は引擎が編訳の引数で決め、原文では決めない。原文の
// #define は後ろの引擎の本体にも効くので、宏は使わず static const にする。
// 応答の拡散・鏡面・間接は線形の輝度、付加項は表示参照の色（縁の光など。露出に依らず同じ明るさで足す）。霧・自発光・
// 事前露出は引擎が掛ける。類の値は材質の引数の塊の槽と資源の槽から読む。槽 10 と 19 は引擎（描線・顔に落ちる髪の影）
// が読み、槽 36 の xyz は錨点（材質の実例の印 ShadingAnchor を持つ時、網格着色器が蒙皮する）。
#include "ShaderContext.hlsli"
#if defined(HIKARI_SHADER_CONTEXT) && HIKARI_SHADER_CONTEXT != HIKARI_SHADER_CONTEXT_SHADING_CLASS
#error "HIKARI/ShadingClass.hlsli cannot share a shader with another binding-context header (see HIKARI/ShaderContext.hlsli)"
#endif
#define HIKARI_SHADER_CONTEXT HIKARI_SHADER_CONTEXT_SHADING_CLASS
#if !defined(HIKARI_BINDLESS_MESH_PASS) || !defined(HIKARI_MATERIAL_CLASS) || !defined(HIKARI_SURFACE_LIGHTING) ||    \
    !defined(HIKARI_SURFACE_PARTITION) || !defined(HIKARI_FORWARD_COST_MODE_STATIC) ||                                 \
    !defined(HIKARI_FORWARD_ENABLE_MATERIAL_FX) || !defined(HIKARI_FORWARD_MESHLET_SURFACE_FEATURES) ||                \
    !defined(HIKARI_FORCE_SURFACE_GPU_SCENE_PIXEL)
#error "HIKARI/ShadingClass.hlsli is compiled by the engine with the forward variant macros"
#endif
#include "../Include/Forward/HIKARI_ShadingClassFrame.hlsli"
#if HIKARI_MATERIAL_CLASS != HIKARI_MATERIAL_CLASS_MODULE
#error "a shading class is compiled only for the module material class"
#endif

// 類の関数へ渡す面。
struct HikariShadingSurface
{
    float3 baseColor;       // 線形。貼り図・式・貼り紙（decal）を通した色
    float opacity;
    float3 normal;          // 着色の法線（法線図・式・貼り紙を含む）
    float3 geometricNormal; // 幾何の法線（双面の裏でも裏返さない）
    float3 view;            // 面から相机への単位の向き
    float3 worldPosition;
    float2 pixelPosition;   // SV_POSITION.xy（描画の解像度の画素）
    float2 uv;              // 第 1 の UV
    float2 uv1;             // 第 2 の UV（光照贴图と同じ。無い網格では 0）
    float4 tangent;         // 世界の接線（xyz 正規化）と従接線の符号（w = ±1）
    bool isFrontFace;       // 表から見ている（双面の材質で裏を区別する）
};

// 類の関数の結果。
struct HikariShadingResponse
{
    float3 directDiffuse;
    float3 directSpecular;
    float3 indirect;
    float3 additive; // 表示参照の色
};

// ---- 材質 ----
// 類の位（材質の shadingFeatures。意味は類が決める）。
uint HikariShadingFeatures()
{
    return gHikariShadingClassFrame.material.shadingFeatures;
}
// 引数の塊の槽（槽が無ければ fallback）。
float4 HikariShadingParameter(uint slot, float4 fallback)
{
    return HikariLoadMaterialProgramParameter(gHikariShadingClassFrame.material, slot, fallback);
}
// 資源の槽に貼り図があるか。
bool HikariShadingHasTexture(uint slot)
{
    return HikariLoadMaterialProgramResource(gHikariShadingClassFrame.material, slot) !=
        HIKARI_INVALID_TEXTURE_DESCRIPTOR_INDEX;
}
// 資源の槽の貼り図を線形・繰り返し（Wrap）か線形・端で止める（Clamp）で引く。貼り図が無ければ fallback。
float4 HikariShadingTextureWrap(uint slot, float2 uv, float4 fallback)
{
    return HikariSampleMaterialProgramTexture(gHikariShadingClassFrame.material, slot, gLinearWrap, uv, fallback);
}
float4 HikariShadingTextureClamp(uint slot, float2 uv, float4 fallback)
{
    return HikariSampleMaterialProgramTexture(gHikariShadingClassFrame.material, slot, gLinearClamp, uv, fallback);
}
// 同じく mip を決めて引く（lod は mip の段。0 が原寸）と、原寸の大きさ（画素。貼り図が無ければ 0）。
float4 HikariShadingTextureWrapLevel(uint slot, float2 uv, float lod, float4 fallback)
{
    return HikariShadingClassSampleLevel(HikariLoadMaterialProgramResource(gHikariShadingClassFrame.material, slot),
        gLinearWrap, uv, lod, fallback);
}
float4 HikariShadingTextureClampLevel(uint slot, float2 uv, float lod, float4 fallback)
{
    return HikariShadingClassSampleLevel(HikariLoadMaterialProgramResource(gHikariShadingClassFrame.material, slot),
        gLinearClamp, uv, lod, fallback);
}
float2 HikariShadingTextureSize(uint slot)
{
    return HikariShadingClassTextureSize(
        HikariLoadMaterialProgramResource(gHikariShadingClassFrame.material, slot));
}

// ---- 基本色と遮蔽の貼り図（材質の色を掛けない線形の値。局所の平均・色で分ける遮罩などに）----
// surface.baseColor は貼り図 × 材質の色 × 式・貼り紙を通した色。こちらは貼り図そのもの。
bool HikariShadingHasBaseColorTexture()
{
    return gHikariShadingClassFrame.material.hasBaseColorTexture != 0u;
}
// 材質の基本色の係数（線形、a は不透明度）。
float4 HikariShadingBaseColorFactor()
{
    return gHikariShadingClassFrame.material.baseColor;
}
// この画素の基本色の貼り図の UV（材質の UV の組・変換・回転を掛けた後）。
float2 HikariShadingBaseColorUv()
{
    return HikariResolveMaterialUv(gHikariShadingClassFrame.material, HIKARI_MATERIAL_UV_BASE_COLOR,
        gHikariShadingClassFrame.uv, gHikariShadingClassFrame.uv1);
}
// 基本色の貼り図を mip を決めて引く（貼り図が無ければ 1）と、原寸の大きさ（画素）。
float4 HikariShadingBaseColorTextureLevel(float2 uv, float lod)
{
    return HikariShadingClassSampleLevel(gHikariShadingClassFrame.material.baseColorTextureDescriptorIndex,
        gLinearWrap, uv, lod, 1.0f.xxxx);
}
float2 HikariShadingBaseColorTextureSize()
{
    return HikariShadingClassTextureSize(gHikariShadingClassFrame.material.baseColorTextureDescriptorIndex);
}
// 遮蔽（AO）の貼り図の r（材質の遮蔽の強さを掛けない。貼り図が無ければ 1）。
float HikariShadingOcclusionTexture()
{
    const float2 uv = HikariResolveMaterialUv(gHikariShadingClassFrame.material, HIKARI_MATERIAL_UV_OCCLUSION,
        gHikariShadingClassFrame.uv, gHikariShadingClassFrame.uv1);
    return HikariSampleMaterialTexture(gHikariShadingClassFrame.material.occlusionTextureDescriptorIndex,
        gLinearWrap, uv, 1.0f.xxxx).r;
}

// ---- 太陽（方向光）----
// 面から太陽への単位の向き。
float3 HikariShadingSunDirection()
{
    return gHikariShadingClassFrame.sunDirection;
}
// 太陽の輝度（色 × 強さ × 雲と流体の烟の影）。影図の影は含まない。
float3 HikariShadingSunRadiance()
{
    return gHikariShadingClassFrame.sunRadiance;
}
// 太陽の見え方（影図・接触影・光追の影。1 で照らされる）。
float HikariShadingSunVisibility()
{
    return gHikariShadingClassFrame.sunVisibility;
}
// 影の演出の強さ（RenderStyle）を見え方へ掛けた値。風格化の応答はこれで影を薄める（物理の見え方とは別）。
float HikariShadingShadowStrength(float visibility)
{
    return HikariStylizedShadowFactor(visibility);
}

// ---- 局所光（点光・聚光）----
struct HikariShadingLight
{
    float3 direction;  // 面から光への単位の向き
    float3 radiance;   // 距離の減衰・光の形・投影の貼り図を含む輝度
    float visibility;  // 影図の見え方（1 で照らされる）
};
// 画素の光の束（候補の局所光の並び）。
struct HikariShadingLightList
{
    uint first;
    uint count;
};
// 画素に届く局所光を順に見る（届かない候補は false）：
//   const HikariShadingLightList lights = HikariShadingLocalLights();
//   [loop] for (uint i = 0u; i < lights.count; ++i)
//   {
//       HikariShadingLight light;
//       if (!HikariShadingLocalLight(lights, i, light))
//           continue;
//       …
//   }
HikariShadingLightList HikariShadingLocalLights()
{
    const uint2 cluster = HikariResolveLocalLightCluster(
        gHikariShadingClassFrame.pixelPosition, HikariCameraViewDepth(gHikariShadingClassFrame.worldPosition));
    HikariShadingLightList lights;
    lights.first = cluster.x;
    lights.count = cluster.y;
    return lights;
}
bool HikariShadingLocalLight(HikariShadingLightList lights, uint index, out HikariShadingLight light)
{
    light = (HikariShadingLight)0;
    const uint lightIndex = gHikariLocalLightClusterIndices[lights.first + index];
    HikariLocalLightSample lightSample;
    if (!HikariResolveLocalLightSample(gHikariLocalLights[lightIndex], gHikariShadingClassFrame.worldPosition,
            lightSample))
    {
        return false;
    }
    HikariApplyLocalLightTextures(gHikariLocalLights[lightIndex], lightSample);
    light.direction = lightSample.directionToLight;
    light.radiance = lightSample.radiance;
    light.visibility = SampleLocalLightVisibility(gHikariLocalLights[lightIndex],
        gHikariShadingClassFrame.worldPosition, gHikariShadingClassFrame.geometricNormal,
        gHikariShadingClassFrame.receiveShadow);
    return true;
}

// ---- 環境 ----
// 環境の拡散光（探針・光照贴图・頂点の GI。基本色と遮蔽を含む）と鏡面（IBL・反射）。
float3 HikariShadingAmbientDiffuse()
{
    return gHikariShadingClassFrame.ambientDiffuse;
}
float3 HikariShadingAmbientSpecular()
{
    return gHikariShadingClassFrame.ambientSpecular;
}
// 全方向の平均の環境の拡散光（法線・遮蔽・基本色に依らない。基本色を掛けると一様な持ち上げになる）。
float3 HikariShadingAverageAmbient()
{
    return HikariEvaluateAverageDiffuseIrradiance(gHikariShadingClassFrame.worldPosition, gHikariShadingClassFrame.view,
        gHikariShadingClassFrame.lightmap, gHikariShadingClassFrame.lightmapWeight,
        gHikariShadingClassFrame.lightProbes);
}

// ---- 角色の基準（蒙皮した網格の向きと錨点）----
// 模型の +X（右）と +Z（前）を頂点の関節で蒙皮した世界の向き（正規化済み）。
float3 HikariShadingCharacterRight()
{
    return gHikariShadingClassFrame.characterRight;
}
float3 HikariShadingCharacterForward()
{
    return gHikariShadingClassFrame.characterForward;
}
// 錨点（槽 36 の xyz を頂点の関節で蒙皮した世界の位置。材質が錨点を使わなければ模型の原点）。
float3 HikariShadingAnchor()
{
    return gHikariShadingClassFrame.anchor;
}

// ---- 画面 ----
// 描画の解像度（画素）と 1 画素の大きさ（UV）。画面の UV は左上 (0, 0)、右下 (1, 1)。
float2 HikariShadingRenderSize()
{
    return gScreenParams.xy;
}
float2 HikariShadingTexelSize()
{
    return gScreenParams.zw;
}
float2 HikariShadingScreenUv()
{
    return gHikariShadingClassFrame.pixelPosition * gScreenParams.zw;
}
// 面の視深度（相机の前向きの軸に沿った距離、正の値）。
float HikariShadingViewDepth()
{
    return HikariCameraViewDepth(gHikariShadingClassFrame.worldPosition);
}

// ---- 屏幕深度层 ----
// 類が層を書くと登記した時（GameProjectShadingClassDesc::screenLayers）、引擎は前向き不透明の前に類の面だけを描き、
// 層ごとに最も近い面の深度を残す。類は次の関数を定義する（第 i 位 = 第 i 層に入れる、層は 0〜3）：
//   uint HikariShadeClassScreenLayers(HikariShadingSurface surface)
// この関数は層を描く変体で呼ばれ、光・影・環境・層そのものは読めない（面・材質・相机・物体・時間は読める）。
// この視点に屏幕深度层があるか。主の視点と編集器の交互の視点（工具の預覧・capture_views）は類が層を書くと登記した時に
// 持ち、反射探针・場面の捕獲・層を書く面の無い視点は持たない。層の無い視点では下の関数が全部 0 を返すので、
// 「層の上に面が無い（輪郭の外）」と区別したい類（深度の縁光・層を辿る影など）はこれで分ける。
bool HikariShadingHasScreenLayers()
{
    return HikariHasScreenLayers();
}
// 画面の uv（左上 0、右下 1。範囲外は端の画素）で 4 層の視深度を読む（0 = その画素にその層の面が無い。層を
// 書かない類・層の無い視点では全部 0）。点で読む（補間しない）。
float4 HikariShadingScreenLayers(float2 uv)
{
    const float4 inverseDepth = HikariLoadScreenLayers(int2(floor(uv * gScreenParams.xy)));
    return float4(inverseDepth.x > 0.0f ? 1.0f / inverseDepth.x : 0.0f,
        inverseDepth.y > 0.0f ? 1.0f / inverseDepth.y : 0.0f, inverseDepth.z > 0.0f ? 1.0f / inverseDepth.z : 0.0f,
        inverseDepth.w > 0.0f ? 1.0f / inverseDepth.w : 0.0f);
}
float HikariShadingScreenLayerDepth(uint layer, float2 uv)
{
    const float4 depths = HikariShadingScreenLayers(uv);
    return layer == 0u ? depths.x : layer == 1u ? depths.y : layer == 2u ? depths.z : depths.w;
}

// ---- 重ね ----
// 類が重ねを描くと登記した時（GameProjectShadingClassDesc::overlay）、引擎は前向き不透明の後に類の面のうち手前の面に
// 隠れた画素（深度が奥）だけをもう一度描く。類は次の関数を定義し、表示参照の色と不透明度（0 で描かない）を返す：
//   float4 HikariShadeClassOverlay(HikariShadingSurface surface)
// 層を描く変体と同じく光・影・環境は読めない（面・材質・相机・物体・時間・屏幕深度层は読める）。前髪の向こうの眉眼を
// 透かす時は、屏幕深度层と場面の深度で手前の面が何かを確かめて不透明度を決める。
// 静止した網格（蒙皮・形態目標の無いもの）が丸ごと隠れた時は、前向きの可視の判定で外れて重ねも描かれないことがある。

// ---- 描線の色 ----
// 類が描線の色を決めると登記した時（GameProjectShadingClassDesc::outline）、引擎は幾何の描線（材質の描線の節点がある
// 面の裏面の殻）を描いた後、類の面の殻をもう一度描いて色を塗り替える。類は次の関数を定義し、表示参照の色を返す
// （a が 0 ならその画素は引擎の描線の色のまま。描くか・太さは材質の描線の節点が決める）：
//   float4 HikariShadeClassOutline(HikariShadingSurface surface)
// 面の値は殻を広げる前の位置のもの（殻は画面の上で広げる）。殻の画素の位置は HikariShadingScreenUv で読む。光・影・環境
// は読めない（面・材質・相机・物体・時間・屏幕深度层は読める）。前向き不透明の類の面だけが塗り替わる。

// 重ねの変体で：画面の uv にある不透明の面（場面の深度。類の面も他の面も）の視深度。何も無ければ 0。他の変体では 0。
float HikariShadingSceneDepth(float2 uv)
{
#if defined(HIKARI_SHADING_CLASS_OVERLAY_PASS) && HIKARI_SHADING_CLASS_OVERLAY_PASS
    const int2 size = int2(gScreenParams.xy);
    const int2 pixel = clamp(int2(floor(uv * gScreenParams.xy)), int2(0, 0), size - 1);
    const float device = gSceneDepthTex.Load(int3(pixel, 0)).r;
    if (device >= 1.0f)
        return 0.0f;
    const float4 world = mul(gInvViewProj, float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, device, 1.0f));
    return HikariCameraViewDepth(world.xyz / world.w);
#else
    return 0.0f;
#endif
}

// ---- 相机 ----
// 位置と向き（世界の単位ベクトル。右・上・前。TAA の揺らしに依らない）。
float3 HikariShadingCameraPosition()
{
    return gCameraPos.xyz;
}
float3 HikariShadingCameraRight()
{
    return normalize(mul(gInvViewProj, float4(1.0f, 0.0f, 0.0f, 0.0f)).xyz);
}
float3 HikariShadingCameraUp()
{
    return normalize(mul(gInvViewProj, float4(0.0f, 1.0f, 0.0f, 0.0f)).xyz);
}
float3 HikariShadingCameraForward()
{
    // 透視でも平行投影でも、前向きは右と上の外積（右手系、相机は -Z を見る）。
    return normalize(cross(HikariShadingCameraUp(), HikariShadingCameraRight()));
}
bool HikariShadingIsOrthographic()
{
    return dot(gViewProj[3].xyz, gViewProj[3].xyz) < 1.0e-12f;
}
// 透視：視深度 1 での画面の半分の広さ（x = 横、y = 縦。tan(視野角 / 2)）。平行投影：画面の半分の広さ（世界の単位）。
float2 HikariShadingHalfExtent()
{
    return float2(length(mul(gInvViewProj, float4(1.0f, 0.0f, 0.0f, 0.0f)).xyz),
        length(mul(gInvViewProj, float4(0.0f, 1.0f, 0.0f, 0.0f)).xyz));
}
// 世界の向きを視空間の向きへ（x 右、y 上、z 相机の方へ。three.js などの視空間と同じ）。
float3 HikariShadingWorldToViewDirection(float3 direction)
{
    return float3(dot(direction, HikariShadingCameraRight()), dot(direction, HikariShadingCameraUp()),
        -dot(direction, HikariShadingCameraForward()));
}
float3 HikariShadingViewToWorldDirection(float3 direction)
{
    return direction.x * HikariShadingCameraRight() + direction.y * HikariShadingCameraUp() -
        direction.z * HikariShadingCameraForward();
}
// 世界の位置を画面の UV へ（描画と同じ揺らしの投影。相机の後ろは false）。viewDepth に視深度を返す。
bool HikariShadingWorldToScreenUv(float3 worldPosition, out float2 uv, out float viewDepth)
{
    const float4 clip = mul(gViewProj, float4(worldPosition, 1.0f));
    viewDepth = HikariCameraViewDepth(worldPosition);
    uv = float2(0.5f, 0.5f);
    if (clip.w <= 1.0e-6f)
        return false;
    uv = clip.xy / clip.w * float2(0.5f, -0.5f) + 0.5f;
    return true;
}
// 視深度 depth の所で世界の 1 単位が何画素になるか（縦。平行投影は深度に依らない）。
float HikariShadingPixelsPerUnit(float depth)
{
    const float halfHeight = HikariShadingHalfExtent().y;
    return HikariShadingIsOrthographic() ? gScreenParams.y / (2.0f * halfHeight)
                                         : gScreenParams.y / (2.0f * halfHeight * max(depth, 1.0e-4f));
}

// ---- 物体 ----
// 物体の世界の行列（列ベクトル。蒙皮の関節ではなく物体そのもの）、原点、左上 3×3（列が物体の X・Y・Z 軸で拡大を
// 含む。mul(axes, 局所の向き) で世界の向き）、軸ごとの拡大。
float4x4 HikariShadingObjectWorld()
{
    return HikariGetMeshObjectDataForPixel(gHikariShadingClassFrame.objectDataIndex,
        gHikariShadingClassFrame.surfaceGpuSceneIndex).world;
}
float3 HikariShadingObjectPosition()
{
    const float4x4 world = HikariShadingObjectWorld();
    return float3(world._14, world._24, world._34);
}
float3x3 HikariShadingObjectAxes()
{
    const float4x4 world = HikariShadingObjectWorld();
    return float3x3(world._11, world._12, world._13, world._21, world._22, world._23, world._31, world._32, world._33);
}
float3 HikariShadingObjectScale()
{
    const float4x4 world = HikariShadingObjectWorld();
    return float3(length(float3(world._11, world._21, world._31)), length(float3(world._12, world._22, world._32)),
        length(float3(world._13, world._23, world._33)));
}

// ---- 時間 ----
// 遊戯の時間（秒。固定の歩みの補間付き。止めると止まり、無頭の実行でも決まった値）と、その歩みの幅。
float HikariShadingTime()
{
    return gSimulationTimeParams.x;
}
float HikariShadingTimeStep()
{
    return gSimulationTimeParams.y;
}
// 実の経過時間（秒。止めても進む。編集器の表示の揺れなど）と、その帧の幅。
float HikariShadingRealTime()
{
    return gTimeParams.x;
}
float HikariShadingRealDeltaTime()
{
    return gTimeParams.y;
}

// ---- 露出 ----
// 線形の輝度と、この視点の表示参照の色の換算。
float3 HikariShadingRadianceToDisplay(float3 radiance)
{
    return HikariRadianceToDisplayReferred(radiance, gViewExposure);
}
float3 HikariShadingDisplayToRadiance(float3 color)
{
    return HikariDisplayReferredToRadiance(color, gViewExposure);
}

#endif

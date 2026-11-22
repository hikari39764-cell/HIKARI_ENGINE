#ifndef HIKARI_MESH_PASS_RESOURCES_HLSLI
#define HIKARI_MESH_PASS_RESOURCES_HLSLI

// 網格の通路の資源の索引表（MeshGraphics 根布局と模块表面、b13）。HIKARI_BINDLESS_MESH_PASS を定義した程序
// （目録の MeshGraphics の程序と RenderSurfaceRuntime が編む模块表面）だけが使う。各欄は着色器から見える
// CBV/SRV/UAV 記述子の堆の番号で、ResourceDescriptorHeap[] で引く。並びは C++ の
// MESHRENDERER::MeshPassResourceTable（HIKARI_MeshPassResourceTable.h）と同じ。変えたら両方を直す。
//
// 影・粒子・世界精灵などの根布局はまだ register で結ぶので、共用の頭文件はこの定義の有無で宣言を切り替える。
#if defined(HIKARI_BINDLESS_MESH_PASS)
struct HikariMeshPassResources
{
    uint shadowMap;
    uint skyCube;
    uint sceneDepth;
    uint sceneColor;
    uint iblIrradiance;
    uint iblPrefiltered;
    uint iblBrdfLut;
    uint reflectionProbe0;
    uint reflectionProbe1;
    uint ssao;
    // 光探針の SH 係数の Texture3D 9 枚の先頭（連続）。
    uint lightProbeSh0;
    uint lightProbeSh1;
    uint objectData;
    uint materialData;
    uint surfaceGpuScene;
    uint massRenderProxy;
    // 網格の可視性の 4 連続：遮蔽深度 SRV、計数 UAV、問い合わせ CBV、前フレームの深度 SRV。
    uint meshletVisibility;
    uint screenSpaceDepthPyramid;
    uint screenSpacePackedSurface;
    uint rayTracedShadow;
    // 海の周波数の 6 連続：変位 3 段、傾き 3 段。
    uint oceanSpectrum;
    uint screenSpaceTraceFlags;
    uint screenSpaceDepthPyramidMipCount;
    uint oceanSpectrumValid;
    uint oceanSpectrumResolution;
    // 以下は buffer の SRV と CBV（C++ の MeshFrameDescriptorRing が通路の束縛の時に作る）。
    uint cullingCamera;
    uint localLights;
    uint localLightClusterHeaders;
    uint localLightClusterIndices;
    uint materialProgramParameters;
    uint materialProgramResources;
    uint surfaceFeatureData;
    uint surfaceFeatureFloats;
    uint meshletVisibleRanges;
    // 変形の調色板（ByteAddressBuffer）。
    uint deformationPalettes;
};

ConstantBuffer<HikariMeshPassResources> gHikariMeshPass : register(b13);

// 表の欄の番号で資源を引く関数を作る。共用の頭文件は `#define gName Accessor()` で従来の名前のまま使わせる。
#define HIKARI_MESH_PASS_RESOURCE(ResourceType, accessor, field) \
    ResourceType accessor()                                      \
    {                                                            \
        ResourceType resource = ResourceDescriptorHeap[gHikariMeshPass.field]; \
        return resource;                                         \
    }
#endif

#endif

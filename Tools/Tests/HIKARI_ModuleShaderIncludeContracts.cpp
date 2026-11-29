// 模块の着色器（RenderSurface の面と計算）を実行時に編む経路の include の規則。
// 面：模块の根（原文のフォルダ）の头は引用符でも山括弧でも読め、引擎の头は公开着色层（HIKARI/…）だけ。
// 計算：原文の文字列だけで、include は一切使えない。
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <cstddef>

#include "Core/Content/HIKARI_EngineContentContext.h"
#include "Gfx/HIKARI_D3DBlobCompat.h"
#include "Gfx/HIKARI_ShaderCompiler.h"
#include "RenderContracts/Shader/HIKARI_RenderSurfaceShaderContract.h"
#include "RenderContracts/Shader/HIKARI_ShadingClassShaderContract.h"

#include <Windows.h>
#include <d3d12shader.h>
#include <dxcapi.h>
#include <wrl/client.h>

namespace {

// 公开着色层の HIKARI_SURFACE_CONSTANTS_BEGIN が宣言する b3 の位置と、引擎が書く C++ の並び
// （RenderSurfaceDrawConstants）が一致すること。DXC の反射で HLSL 側の位置を読む。
void CheckSurfaceConstantLayout(ID3DBlob* dxil) {
    using HIKARI::ASSETS::SHADER::RenderSurfaceDrawConstants;
    using Microsoft::WRL::ComPtr;
    const HMODULE compiler = LoadLibraryW(L"dxcompiler.dll");
    assert(compiler != nullptr);
    const auto create = reinterpret_cast<DxcCreateInstanceProc>(GetProcAddress(compiler, "DxcCreateInstance"));
    assert(create != nullptr);
    ComPtr<IDxcUtils> utils;
    assert(SUCCEEDED(create(CLSID_DxcUtils, IID_PPV_ARGS(utils.GetAddressOf()))));
    const DxcBuffer buffer{dxil->GetBufferPointer(), dxil->GetBufferSize(), 0u};
    ComPtr<ID3D12ShaderReflection> reflection;
    assert(SUCCEEDED(utils->CreateReflection(&buffer, IID_PPV_ARGS(reflection.GetAddressOf()))));
    ID3D12ShaderReflectionConstantBuffer* constants = reflection->GetConstantBufferByName("RenderSurfaceConstants");
    const auto offsetOf = [constants](const char* name) {
        D3D12_SHADER_VARIABLE_DESC desc{};
        assert(SUCCEEDED(constants->GetVariableByName(name)->GetDesc(&desc)));
        return static_cast<size_t>(desc.StartOffset);
    };
    assert(offsetOf("HikariSurfaceViewProjection") == offsetof(RenderSurfaceDrawConstants, viewProjection));
    assert(offsetOf("HikariSurfaceCameraPosition") == offsetof(RenderSurfaceDrawConstants, cameraPosition));
    assert(offsetOf("HikariSurfacePass") == offsetof(RenderSurfaceDrawConstants, pass));
    // 模块の値は引擎の分のすぐ後から（最初の模块の値の位置 = C++ の module 配列の位置）。
    assert(offsetOf("gModuleTint") == offsetof(RenderSurfaceDrawConstants, module));
}

} // namespace

void CheckModuleShaderIncludeContracts(const std::filesystem::path& testRoot) {
    using namespace HIKARI;
    namespace fs = std::filesystem;
    using Microsoft::WRL::ComPtr;
    auto& content = CONTENT::GetEngineContentContext();
    if (!content.IsOpen()) {
        assert(content.Open(HIKARI_CONTRACT_ENGINE_CONTENT_ROOT));
    }
    const fs::path shaders = testRoot / "ModuleShaders" / "Shaders";
    fs::create_directories(shaders);
    std::ofstream(shaders / "Local.hlsli") << "float4 ModuleLocalColor() { return float4(1, 0, 0, 1); }\n";
    std::ofstream(shaders / "Quoted.hlsli") << "float ModuleQuotedScale() { return 0.5f; }\n";
    std::ofstream(shaders / "Good.hlsl") << R"hlsl(
#include <Local.hlsli>
#include "Quoted.hlsli"
#include "HIKARI/Surface.hlsli"
HIKARI_SURFACE_CONSTANTS_BEGIN
    float gModuleTint;
HIKARI_SURFACE_CONSTANTS_END
#if defined(HIKARI_BINDLESS_MESH_PASS)
static const float kModuleBias = 0.0f;
#endif
float4 SurfaceForwardPS(float4 position : SV_POSITION) : SV_TARGET
{
    // 引擎の内部の宏の本体に出てくる名前（uv、normalWS など）や、二つ目以降の宣言の名前は自分の物として使える。
    float2 uv0 = position.xy, uv = position.yx;
    float3 normalWS, tangentWS;
    normalWS = float3(uv0, uv.x);
    tangentWS = normalWS.zyx;
    return HikariSurfacePackGeometry(normalWS + tangentWS, ModuleQuotedScale(), kModuleBias) * gModuleTint +
           ModuleLocalColor();
}
)hlsl";
    // ShaderLib.hlsli の転出は辿る：転出した头がさらに読み込んだ头（輝度、GGX）の名前も公开。
    std::ofstream(shaders / "Library.hlsl") << R"hlsl(
#include "HIKARI/ShaderLib.hlsli"
float4 SurfaceForwardPS(float4 position : SV_POSITION) : SV_TARGET
{
    return float4(HikariLuminance(position.xyz).xxx * HIKARI_PI, 1.0f);
}
)hlsl";
    // 比較の「>」の右の内部の名前は宣言と見ない（以前は型の引数の閉じと取り違えて素通りしていた）。
    std::ofstream(shaders / "InternalCompare.hlsl") << R"hlsl(
#include "HIKARI/Surface.hlsli"
float4 SurfaceForwardPS(float4 position : SV_POSITION) : SV_TARGET
{
    return position.x > gDirectionalIntensity ? 1.0f.xxxx : 0.0f.xxxx;
}
)hlsl";
    // 宏で作られる内部の資源の関数（HIKARI_MESH_PASS_RESOURCE の HikariMeshPassSceneColor）も内部の名前。
    std::ofstream(shaders / "InternalAccessor.hlsl") << R"hlsl(
#include "HIKARI/Surface.hlsli"
float4 SurfaceForwardPS(float4 position : SV_POSITION) : SV_TARGET
{
    return HikariMeshPassSceneColor().Load(int3(position.xy, 0));
}
)hlsl";
    std::ofstream(shaders / "Internal.hlsl") << R"hlsl(
#include "Include/Forward/HIKARI_ForwardCommon.hlsli"
float4 SurfaceForwardPS(float4 position : SV_POSITION) : SV_TARGET { return gAmbientColor; }
)hlsl";
    // 公开层の头だけを include しても、それが内部で読み込んだ头の名前（ここでは方向光の大域）は使えない。
    std::ofstream(shaders / "InternalName.hlsl") << R"hlsl(
#include "HIKARI/Surface.hlsli"
float4 SurfaceForwardPS(float4 position : SV_POSITION) : SV_TARGET { return gDirectionalColor; }
)hlsl";
    constexpr const wchar_t* defines[] = {L"HIKARI_BINDLESS_MESH_PASS=1"};
    std::string error;
    ComPtr<ID3DBlob> blob;
    if (!GFX::CompileModuleShaderFileSm6(shaders / "Good.hlsl", "SurfaceForwardPS", L"ps_6_6", defines,
                                         blob.GetAddressOf(), error)) {
        std::fprintf(stderr, "module surface shader failed: %s\n", error.c_str());
        assert(false);
    }
    assert(blob != nullptr && blob->GetBufferSize() > 0u);
    CheckSurfaceConstantLayout(blob.Get());

    blob.Reset();
    assert(!GFX::CompileModuleShaderFileSm6(shaders / "Internal.hlsl", "SurfaceForwardPS", L"ps_6_6", defines,
                                            blob.GetAddressOf(), error));
    assert(error.find("public layer HIKARI/") != std::string::npos);

    blob.Reset();
    assert(!GFX::CompileModuleShaderFileSm6(shaders / "InternalName.hlsl", "SurfaceForwardPS", L"ps_6_6", defines,
                                            blob.GetAddressOf(), error));
    assert(error.find("engine-internal names") != std::string::npos &&
           error.find("gDirectionalColor") != std::string::npos);

    blob.Reset();
    if (!GFX::CompileModuleShaderFileSm6(shaders / "Library.hlsl", "SurfaceForwardPS", L"ps_6_6", defines,
                                         blob.GetAddressOf(), error)) {
        std::fprintf(stderr, "shader library through the public layer failed: %s\n", error.c_str());
        assert(false);
    }
    for (const char* rejected : {"InternalCompare.hlsl", "InternalAccessor.hlsl"}) {
        blob.Reset();
        assert(!GFX::CompileModuleShaderFileSm6(shaders / rejected, "SurfaceForwardPS", L"ps_6_6", defines,
                                                blob.GetAddressOf(), error));
        assert(error.find("engine-internal names") != std::string::npos);
    }
    assert(error.find("HikariMeshPassSceneColor") != std::string::npos);

    const std::string compute = "#include \"HIKARI/ShaderLib.hlsli\"\n[numthreads(1, 1, 1)] void main() {}\n";
    blob.Reset();
    assert(!GFX::CompileModuleShaderSourceSm6(compute.data(), compute.size(), L"ModuleComputeContract", "main",
                                              L"cs_6_6", blob.GetAddressOf(), error));
    assert(error.find("module compute shaders cannot #include") != std::string::npos);

    // 公开层の头は一つずつ単独で編めること（DXC は呼ばれない関数の本体も検査するので、内部の头の変更で公开の包装が
    // 壊れたら引擎の試験でここが先に落ちる。模块が編む時まで気付かないことが無いように）。
    const fs::path publicLayer =
        fs::path(HIKARI_CONTRACT_ENGINE_CONTENT_ROOT) / "Shaders" / "HIKARI";
    // 着色の類は前向きの PS の変体の宏（引擎が決める。後端が実行時に編むのと同じ HIKARI_ShadingClassShaderContract.h
    // の宏）と、類の関数・最後の ShadingClassForward.hlsli と一緒にだけ編める。公开层の関数を全部使う類を、後端が編む
    // 6 つの変体（光の分割 3 つ × 反射の捕获の有無）で編む。
    std::ofstream(shaders / "PublicShadingClass.hlsl") << R"hlsl(
#include "HIKARI/ShadingClass.hlsli"
HikariShadingResponse HikariShadeClass(HikariShadingSurface surface)
{
    HikariShadingResponse response = (HikariShadingResponse)0;
    const float3 toAnchor = normalize(surface.worldPosition - HikariShadingAnchor() + 1.0e-4f);
    const float3 normal = normalize(lerp(surface.normal, toAnchor, HikariShadingParameter(35u, 0.0f.xxxx).w));
    const float sun = saturate(dot(normal, HikariShadingSunDirection()));
    response.directDiffuse = surface.baseColor * HikariShadingSunRadiance() * sun * HikariShadingSunVisibility();
    const HikariShadingLightList lights = HikariShadingLocalLights();
    [loop] for (uint i = 0u; i < lights.count; ++i)
    {
        HikariShadingLight light;
        if (HikariShadingLocalLight(lights, i, light))
            response.directDiffuse += surface.baseColor * light.radiance * HikariShadingShadowStrength(light.visibility);
    }
    response.directSpecular = HikariShadingAmbientSpecular() * 0.0f;
    response.indirect = HikariShadingAmbientDiffuse() + surface.baseColor * HikariShadingAverageAmbient();
    const float facing = dot(HikariShadingCharacterRight(), HikariShadingCharacterForward());
    const float sdf = HikariShadingHasTexture(3u) ? HikariShadingTextureClamp(3u, surface.uv, 0.5f.xxxx).r : facing;
    response.additive = HikariShadingParameter(30u, 0.0f.xxxx).rgb * HikariShadingTextureWrap(4u, surface.uv, 1.0f.xxxx).b;
    if ((HikariShadingFeatures() & 1u) != 0u)
        response.additive += HikariShadingRadianceToDisplay(HikariShadingDisplayToRadiance(sdf.xxx));
    // 画面・相机・物体・時間（NPR の入力）。
    float2 projected;
    float projectedDepth;
    const float3 offset = HikariShadingViewToWorldDirection(float3(1.0f, 0.0f, 0.0f)) * 0.01f;
    if (HikariShadingWorldToScreenUv(surface.worldPosition + offset, projected, projectedDepth))
        response.additive += (projected - HikariShadingScreenUv()).xyx * HikariShadingRenderSize().x * 1.0e-3f;
    const float3 viewLight = HikariShadingWorldToViewDirection(HikariShadingSunDirection());
    const float ppu = HikariShadingPixelsPerUnit(HikariShadingViewDepth()) * HikariShadingTexelSize().y;
    response.additive += viewLight * ppu * (HikariShadingIsOrthographic() ? 0.0f : 1.0f) *
        HikariShadingHalfExtent().x * dot(HikariShadingCameraForward(), surface.view) * 1.0e-3f;
    response.additive += mul(HikariShadingObjectAxes(), surface.tangent.xyz) * surface.tangent.w * 1.0e-3f +
        (HikariShadingObjectPosition() - HikariShadingCameraPosition()) * HikariShadingObjectScale() * 1.0e-6f;
    // 貼り図の mip と大きさ、基本色の貼り図そのもの、遮蔽。
    const float2 baseUv = HikariShadingBaseColorUv();
    const float baseLod = log2(max(HikariShadingBaseColorTextureSize().x, 1.0f) / 64.0f);
    response.additive += HikariShadingHasBaseColorTexture()
        ? HikariShadingBaseColorTextureLevel(baseUv, baseLod).rgb * HikariShadingBaseColorFactor().rgb * 1.0e-3f
        : 0.0f.xxx;
    response.additive += (HikariShadingTextureWrapLevel(3u, surface.uv, 2.0f, 0.0f.xxxx).rgb +
        HikariShadingTextureClampLevel(4u, surface.uv, 3.0f, 0.0f.xxxx).rgb) * HikariShadingTextureSize(3u).x * 1.0e-6f +
        HikariShadingOcclusionTexture() * 1.0e-3f;
    response.additive += frac(HikariShadingTime() + HikariShadingTimeStep() + HikariShadingRealTime() +
        HikariShadingRealDeltaTime()) * (surface.isFrontFace ? 1.0e-3f : 2.0e-3f) + surface.uv1.xyx * 1.0e-3f;
    // 屏幕深度层（偏移した所の角色の層の深度と比べる）。
    const float layerDepth = HikariShadingScreenLayerDepth(0u, HikariShadingScreenUv() + HikariShadingTexelSize() * 3.5f);
    response.additive += (layerDepth > 0.0f ? saturate(layerDepth - HikariShadingViewDepth()) : 1.0f) *
        HikariShadingScreenLayers(HikariShadingScreenUv()).yzw * 1.0e-3f;
    if (!HikariShadingHasScreenLayers())
        response.additive *= 0.5f;
    return response;
}
// 層を描く変体で呼ばれる（面・材質・相机・物体・時間は読める）。
uint HikariShadeClassScreenLayers(HikariShadingSurface surface)
{
    const uint face = HikariShadingParameter(29u, 0.0f.xxxx).x > 0.5f ? 4u : 0u;
    return 1u | face | (surface.isFrontFace ? 0u : 8u) | (HikariShadingHasBaseColorTexture() ? 2u : 0u);
}
// 描線の変体で呼ばれる（基本色の暗い色）。
float4 HikariShadeClassOutline(HikariShadingSurface surface)
{
    return float4(surface.baseColor * 0.2f, HikariShadingScreenLayerDepth(0u, HikariShadingScreenUv()) >= 0.0f ? 1.0f : 0.0f);
}
// 重ねの変体で呼ばれる（層も読める）。
float4 HikariShadeClassOverlay(HikariShadingSurface surface)
{
    const float behind = HikariShadingScreenLayerDepth(1u, HikariShadingScreenUv()) > 0.0f ? 0.8f : 0.0f;
    return float4(surface.baseColor, behind * surface.opacity);
}
#include "HIKARI/ShadingClassForward.hlsli"
)hlsl";
    const auto shadingClassDefines = [](size_t variant) {
        return ASSETS::SHADER::ShadingClassPixelVariantDefineList(
            static_cast<ASSETS::SHADER::ShadingClassPixelVariant>(variant));
    };
    for (size_t variant = 0u; variant < ASSETS::SHADER::kShadingClassPixelVariantCount; ++variant) {
        blob.Reset();
        if (!GFX::CompileModuleShaderFileSm6(shaders / "PublicShadingClass.hlsl", "main", L"ps_6_6",
                                             shadingClassDefines(variant), blob.GetAddressOf(), error)) {
            std::fprintf(stderr, "public shading-class headers do not compile in variant %zu: %s\n", variant,
                         error.c_str());
            assert(false);
        }
    }
    // 層も重ねも描かない類（HikariShadeClass だけ）は、層と重ねの変体を除く変体が編める。
    std::ofstream(shaders / "PublicShadingClassPlain.hlsl")
        << "#include \"HIKARI/ShadingClass.hlsli\"\n"
           "HikariShadingResponse HikariShadeClass(HikariShadingSurface surface)\n"
           "{\n    HikariShadingResponse response = (HikariShadingResponse)0;\n"
           "    response.directDiffuse = surface.baseColor;\n    return response;\n}\n"
           "#include \"HIKARI/ShadingClassForward.hlsli\"\n";
    for (size_t variant = 0u; variant < ASSETS::SHADER::kShadingClassPixelVariantCount; ++variant) {
        const auto kind = static_cast<ASSETS::SHADER::ShadingClassPixelVariant>(variant);
        if (kind == ASSETS::SHADER::ShadingClassPixelVariant::ScreenLayers ||
            kind == ASSETS::SHADER::ShadingClassPixelVariant::Overlay ||
            kind == ASSETS::SHADER::ShadingClassPixelVariant::Outline)
            continue;
        blob.Reset();
        if (!GFX::CompileModuleShaderFileSm6(shaders / "PublicShadingClassPlain.hlsl", "main", L"ps_6_6",
                                             shadingClassDefines(variant), blob.GetAddressOf(), error)) {
            std::fprintf(stderr, "a class without layers or overlay does not compile in variant %zu: %s\n", variant,
                         error.c_str());
            assert(false);
        }
    }
    // 事前の編訳の鍵は中身だけで決まる：同じ中身なら置き場所（編輯器の項目と遊戯の包）が違っても同じ <鍵>.dxil に
    // なり、類が include した头を一字変えれば別の鍵になる（古い結果を引かない）。
    {
        const fs::path copyRoot = shaders / "PrecompileCopy";
        fs::create_directories(copyRoot);
        const std::string classSource = "#include \"HIKARI/ShadingClass.hlsli\"\n#include \"PrecompileTint.hlsli\"\n"
                                        "HikariShadingResponse HikariShadeClass(HikariShadingSurface surface)\n"
                                        "{\n    HikariShadingResponse response = (HikariShadingResponse)0;\n"
                                        "    response.directDiffuse = surface.baseColor * PrecompileTint();\n"
                                        "    return response;\n}\n#include \"HIKARI/ShadingClassForward.hlsli\"\n";
        for (const fs::path& root : {shaders, copyRoot}) {
            std::ofstream(root / "PrecompileClass.hlsl") << classSource;
            std::ofstream(root / "PrecompileTint.hlsli") << "float3 PrecompileTint() { return float3(1, 1, 1); }\n";
        }
        const auto precompile = [&](const fs::path& source, const fs::path& output) {
            fs::remove_all(output);
            const std::vector<const wchar_t*> defines =
                ASSETS::SHADER::ShadingClassPixelVariantDefineList(ASSETS::SHADER::ShadingClassPixelVariant::Forward);
            if (!GFX::PrecompileModuleShaderFileSm6(source, "main", L"ps_6_6", defines, output, error)) {
                std::fprintf(stderr, "shading class precompile failed: %s\n", error.c_str());
                assert(false);
            }
            std::vector<std::string> names{};
            for (const fs::directory_entry& entry : fs::directory_iterator(output))
                names.push_back(entry.path().filename().string());
            assert(names.size() == 1u && fs::path(names.front()).extension() == ".dxil");
            return names.front();
        };
        const std::string original = precompile(shaders / "PrecompileClass.hlsl", shaders / "PrecompiledA");
        assert(precompile(copyRoot / "PrecompileClass.hlsl", shaders / "PrecompiledB") == original);
        std::ofstream(copyRoot / "PrecompileTint.hlsli") << "float3 PrecompileTint() { return float3(1, 1, 0.5); }\n";
        assert(precompile(copyRoot / "PrecompileClass.hlsl", shaders / "PrecompiledC") != original);
    }
    // 類の関数が無ければ編めない（類の原文が編訳の根で、前向きの本体が類の関数を呼ぶ）。
    std::ofstream(shaders / "PublicShadingClassMissing.hlsl")
        << "#include \"HIKARI/ShadingClass.hlsli\"\n#include \"HIKARI/ShadingClassForward.hlsli\"\n";
    blob.Reset();
    assert(!GFX::CompileModuleShaderFileSm6(shaders / "PublicShadingClassMissing.hlsl", "main", L"ps_6_6",
                                            shadingClassDefines(0u), blob.GetAddressOf(), error));

    size_t publicHeaders = 0u;
    for (const fs::directory_entry& entry : fs::directory_iterator(publicLayer)) {
        if (entry.path().extension() != ".hlsli") {
            continue;
        }
        if (entry.path().filename() == "ShadingClass.hlsli" || entry.path().filename() == "ShadingClassForward.hlsli") {
            ++publicHeaders;
            continue;
        }
        const fs::path stub = shaders / ("Public_" + entry.path().stem().string() + ".hlsl");
        std::ofstream(stub) << "#include \"HIKARI/" << entry.path().filename().string()
                            << "\"\nfloat4 PublicHeaderPS() : SV_TARGET { return 0.0f.xxxx; }\n";
        blob.Reset();
        if (!GFX::CompileModuleShaderFileSm6(stub, "PublicHeaderPS", L"ps_6_6", defines, blob.GetAddressOf(), error)) {
            std::fprintf(stderr, "public shader header %s does not compile on its own: %s\n",
                         entry.path().filename().string().c_str(), error.c_str());
            assert(false);
        }
        ++publicHeaders;
    }
    assert(publicHeaders >= 12u);

    const std::string plainCompute = "RWStructuredBuffer<uint> o : register(u0);\n"
                                     "[numthreads(1, 1, 1)] void main() { o[0] = 1u; }\n";
    blob.Reset();
    if (!GFX::CompileModuleShaderSourceSm6(plainCompute.data(), plainCompute.size(), L"ModuleComputeContract",
                                           "main", L"cs_6_6", blob.GetAddressOf(), error)) {
        std::fprintf(stderr, "module compute shader failed: %s\n", error.c_str());
        assert(false);
    }
}

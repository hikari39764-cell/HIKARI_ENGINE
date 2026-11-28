// 模块の着色器（RenderSurface の面と計算）を実行時に編む経路の include の規則。
// 面：模块の根（原文のフォルダ）の头は引用符でも山括弧でも読め、引擎の头は公开着色层（HIKARI/…）だけ。
// 計算：原文の文字列だけで、include は一切使えない。
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include "Core/Content/HIKARI_EngineContentContext.h"
#include "Gfx/HIKARI_D3DBlobCompat.h"
#include "Gfx/HIKARI_ShaderCompiler.h"

#include <wrl/client.h>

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
float4 SurfaceForwardPS(float4 position : SV_POSITION) : SV_TARGET
{
    return HikariSurfacePackGeometry(float3(0, 1, 0), ModuleQuotedScale(), 0.0f) * gModuleTint + ModuleLocalColor();
}
)hlsl";
    std::ofstream(shaders / "Internal.hlsl") << R"hlsl(
#include "Include/Forward/HIKARI_ForwardCommon.hlsli"
float4 SurfaceForwardPS(float4 position : SV_POSITION) : SV_TARGET { return gAmbientColor; }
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

    blob.Reset();
    assert(!GFX::CompileModuleShaderFileSm6(shaders / "Internal.hlsl", "SurfaceForwardPS", L"ps_6_6", defines,
                                            blob.GetAddressOf(), error));
    assert(error.find("public layer HIKARI/") != std::string::npos);

    const std::string compute = "#include \"HIKARI/ShaderLib.hlsli\"\n[numthreads(1, 1, 1)] void main() {}\n";
    blob.Reset();
    assert(!GFX::CompileModuleShaderSourceSm6(compute.data(), compute.size(), L"ModuleComputeContract", "main",
                                              L"cs_6_6", blob.GetAddressOf(), error));
    assert(error.find("module compute shaders cannot #include") != std::string::npos);

    const std::string plainCompute = "RWStructuredBuffer<uint> o : register(u0);\n"
                                     "[numthreads(1, 1, 1)] void main() { o[0] = 1u; }\n";
    blob.Reset();
    if (!GFX::CompileModuleShaderSourceSm6(plainCompute.data(), plainCompute.size(), L"ModuleComputeContract",
                                           "main", L"cs_6_6", blob.GetAddressOf(), error)) {
        std::fprintf(stderr, "module compute shader failed: %s\n", error.c_str());
        assert(false);
    }
}

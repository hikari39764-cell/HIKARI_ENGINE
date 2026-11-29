#pragma once

#include <string>
#include <string_view>

#include "RenderContracts/Shader/HIKARI_ShaderContract.h"

namespace HIKARI::ASSETS::SHADER {

inline constexpr std::string_view kPostEffectEngineInterfaceId = "HIKARI.PostEffect.Common";
inline constexpr std::string_view kPostEffectInterfaceDependency =
    "EngineSdk/Include/Post/HIKARI_PostEffectInterface.hlsli";
// 根の 3 番の表（t1 から）に並ぶ補助テクスチャの数。下の正規の表記の count と一致させる。
inline constexpr uint32_t kPostEffectAuxiliaryTextureCount = 3u;
inline constexpr ShaderContractIdentity kPostEffectContract{
    kPostEffectEngineInterfaceId,
    3u,
    "7082edc805606b1a36f367855cb1465cb11c8729fe94937cb376807ab19ca138",
    "HIKARI.PostQuad.Root",
    4u,
    "63634b66c74cb681283e2ff84e2e1ec497d398a84a179e7b4d1b79ba3d8e0756",
    "HIKARI.PostQuad.Root.v4|"
    "0:SRVTable(t0,space0,count1,Pixel)|"
    "1:CBV(b0,space0,Pixel)|"
    "2:Constants(b1,space0,count36,Pixel)|"
    "3:SRVTable(t1,space0,count3,Pixel)|"
    "StaticSampler(s0,space0,LinearClamp,Pixel)|"
    "Flags(AllowInputAssembler)",
};

inline ShaderAssetContractExpectation MakePostEffectShaderContract(
    ShaderRuntimeDeviceCapabilities availableCaps) noexcept {
    return MakeShaderContract(kPostEffectContract, availableCaps);
}

// 各 entry は b0/t0/s0 を必須とし、b1（読みやすさ定数）と t1〜t3（補助テクスチャ）を任意で持てる。
// 項目の後処理では t1 = 場面の深度、t2 = 特性マスク、t3 = 着色の類の屏幕深度层（.hposteffect の inputs で宣言したものだけ）。
inline bool ValidatePostEffectShaderArtifact(const ShaderCookedArtifact& artifact, std::string& outDiagnostic) {
    const ShaderAssetContractExpectation expected = MakePostEffectShaderContract(
        {artifact.requiredCaps.minimumShaderModel, artifact.requiredCaps.minimumRootSignatureVersion,
         artifact.requiredCaps.requiredFeatureMask});
    if (!MatchesShaderContract(artifact, expected) || artifact.entries.empty()) {
        outDiagnostic = "PostEffect artifact identity is invalid";
        return false;
    }
    if (!DependsOnShaderInterface(artifact, kPostEffectInterfaceDependency, expected.engineInterfaceHash)) {
        outDiagnostic = "PostEffect artifact is missing its canonical interface";
        return false;
    }
    constexpr uint32_t ps = ShaderStageMask(ShaderStage::Pixel);
    using Kind = ShaderResourceBindingKind;
    for (const ShaderCookedEntry& entry : artifact.entries) {
        uint32_t auxiliaryMask = 0u;
        uint32_t auxiliaryTextures = 0u;
        for (uint32_t reg = 1u; reg <= kPostEffectAuxiliaryTextureCount; ++reg) {
            for (const ShaderResourceBinding& binding : entry.bindings) {
                if (!MatchesBinding(binding, {Kind::ShaderResource, reg, ps})) {
                    continue;
                }
                if ((auxiliaryMask & (1u << reg)) != 0u) {
                    outDiagnostic = "Duplicate auxiliary post texture";
                    return false;
                }
                auxiliaryMask |= 1u << reg;
                ++auxiliaryTextures;
            }
        }
        const bool hasReadability = HasBinding(entry, {Kind::ConstantBuffer, 1u, ps});
        if (entry.entry.stage != ShaderStage::Pixel || entry.entry.profile != "ps_6_0" ||
            entry.bindings.size() != (hasReadability ? 4u : 3u) + auxiliaryTextures ||
            !HasBinding(entry, {Kind::ConstantBuffer, 0u, ps}) || !HasBinding(entry, {Kind::ShaderResource, 0u, ps}) ||
            !HasBinding(entry, {Kind::Sampler, 0u, ps})) {
            outDiagnostic = "PostEffect requires b0, t0, s0 with optional b1 and t1-t3";
            return false;
        }
    }
    outDiagnostic.clear();
    return true;
}

} // namespace HIKARI::ASSETS::SHADER

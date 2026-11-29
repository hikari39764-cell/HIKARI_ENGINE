#include "Vfx/Post/HIKARI_PostEffect.h"
#include "Vfx/Post/HIKARI_PostQuadDrawer.h"
#include "RenderContracts/Shader/HIKARI_BuiltinShaderArtifactResolver.h"
#include "RenderContracts/Shader/HIKARI_ShaderRegistryResolve.h"
#include "RenderContracts/Shader/HIKARI_PostEffectShaderContract.h"
#include <algorithm>
#include <span>
#include <string>
#include <utility>
#include <cstring>
#include <d3dx12.h>
#include "Diagnostics/HIKARI_DebugLogBuffer.h"
#include "Gfx/HIKARI_DynamicUploadBuffer.h"
#include "Gfx/HIKARI_ShaderDeviceCapabilities.h"

namespace HIKARI {
namespace POST {

GFX::Context PostEffect::context_{};

namespace {
// 全ての PostEffect が共有する定数の upload。フレームの枠ごとに一つ持ち、その枠の初めの描画で巻き戻す（その枠を前に
// 使ったフレームの GPU は、フレームの枠を使い回す前に終わっている）。描くたびに定数（CommonParams を 256 byte 揃えで 512 byte）を割り当て、頁が足りなければ
// 足すので、一フレームに描ける回数に上限は無い（泛光・柔光の mip ごとの描画や、視点や HDR の解決を何度重ねても良い）。
struct SharedConstantUploads {
    std::array<DX::DynamicUploadBuffer, GFX::kFrameResourceCount> uploads{};
    GFX::Context context{}; // 最後に描いた時の文脈（頁を作った装置と、手放す時の退役の列）
};
constexpr size_t kConstantPageBytes = 64u * 1024u;

SharedConstantUploads& GetSharedConstantUploads() {
    static SharedConstantUploads shared{};
    return shared;
}

// 頁を手放す。今の文脈と装置・退役の列が同じならその帧の fence まで遅らせ、違えば（装置を作り直した、退役の列が
// もう無い）すぐ放す（前の装置の仕事は残っていない）。
void ReleaseSharedConstantUploads(SharedConstantUploads& shared) {
    const GFX::Context& current = GFX::GetCurrentContext();
    const bool deferred = shared.context.device != nullptr && current.device == shared.context.device &&
                          current.deviceGeneration == shared.context.deviceGeneration &&
                          current.deferredReleaseQueue == shared.context.deferredReleaseQueue;
    for (DX::DynamicUploadBuffer& upload : shared.uploads) {
        upload.Finalize(deferred ? &shared.context : nullptr);
    }
    shared.context = {};
}
} // namespace

PostEffect::PostEffect() { ZeroMemory(&params_, sizeof(params_)); }

void PostEffect::UpdateContext(const GFX::Context& ctx) { context_ = ctx; }

PostEffect::~PostEffect() = default;

void PostEffect::ReleaseSharedConstants() { ReleaseSharedConstantUploads(GetSharedConstantUploads()); }

bool BuildPostEffectPasses(const PostEffectDefinition& definition, const AssetRegistry* registry,
                           std::vector<std::unique_ptr<PostEffect>>& passes) {
    std::vector<std::unique_ptr<PostEffect>> prepared;
    prepared.reserve(definition.passes.size());
    for (const auto& pass : definition.passes) {
        auto instance = std::make_unique<PostEffect>();
        if (!instance->LoadPixelShader(pass, registry, &definition))
            return false;
        prepared.push_back(std::move(instance));
    }
    passes = std::move(prepared);
    return !passes.empty();
}

bool PostEffect::LoadPixelShader(const PostEffectPass& pass, const AssetRegistry* registry,
                                 const PostEffectDefinition* effect) {
    const bool projectShader = !pass.shaderAssetGuid.value.empty();
    if (context_.device == nullptr || pass.entryId.empty() || pass.programId.empty() == !projectShader ||
        (projectShader && (registry == nullptr || !IsValidAssetGuid(pass.shaderAssetGuid.value)))) {
        DEBUGLOG::PushRenderError("[PostEffect][ERROR] Shader request is invalid.");
        return false;
    }
    const GFX::ShaderDeviceCapabilities capabilities = GFX::QueryShaderDeviceCapabilities(context_.device);
    const ASSETS::SHADER::ShaderAssetContractExpectation contract = ASSETS::SHADER::MakePostEffectShaderContract(
        {capabilities.shaderModel, capabilities.rootSignatureVersion, capabilities.featureMask});
    const ASSETS::SHADER::ShaderAssetEntryExpectation entry{pass.entryId, ASSETS::SHADER::ShaderStage::Pixel, "ps_6_0"};
    auto resolved = projectShader
                        ? ASSETS::SHADER::ResolveShaderAssetByGuid(*registry, pass.shaderAssetGuid, entry, contract)
                        : ASSETS::SHADER::ResolveBuiltinShaderEntry(pass.programId, entry, contract);
    std::string diagnostic{};
    const ASSETS::SHADER::ShaderCookedArtifact* artifact = resolved ? resolved.lease.GetArtifact() : nullptr;
    if (!resolved || artifact == nullptr || !ASSETS::SHADER::ValidatePostEffectShaderArtifact(*artifact, diagnostic)) {
        DEBUGLOG::PushRenderError("[PostEffect][ERROR] HSHADERC resolve failed: " +
                                  (diagnostic.empty() ? resolved.diagnostic : diagnostic));
        return false;
    }
    // Global project effects may consume only the inputs declared by their owner.
    // Internal built-in passes retain their specialized t1-t3 binding owners.
    if (projectShader) {
        const bool declared[]{false, effect && effect->requiresSceneDepth, effect && effect->requiresSurfaceFeatureMask,
                              effect && effect->requiresScreenLayers};
        for (const auto& binding : resolved.lease.GetEntry()->bindings) {
            if (binding.kind == ASSETS::SHADER::ShaderResourceBindingKind::ShaderResource &&
                binding.registerIndex >= 1u && binding.registerIndex < std::size(declared) &&
                !declared[binding.registerIndex]) {
                DEBUGLOG::PushRenderError("[PostEffect][ERROR] Project shader uses an undeclared surface input.");
                return false;
            }
        }
    }
    psLease_ = std::move(resolved.lease);
    return true;
}

void PostEffect::ApplyCommonParams(const CommonParams& p) { params_ = p; }

void PostEffect::SetTime(float t) { params_.time = t; }

bool PostEffect::BindAndDraw(QuadDrawer& drawer, bool additive) {
    if (!BindConstants(drawer, additive)) {
        return false;
    }
    drawer.DrawFullscreen();
    return true;
}

bool PostEffect::BindAndDrawScissored(QuadDrawer& drawer, const std::vector<D3D12_RECT>& rects, bool additive) {
    if (rects.empty()) {
        return true;
    }
    if (context_.cmdList == nullptr || !BindConstants(drawer, additive)) {
        return false;
    }
    for (const D3D12_RECT& rect : rects) {
        context_.cmdList->RSSetScissorRects(1, &rect);
        drawer.DrawFullscreen();
    }
    return true;
}

bool PostEffect::BindConstants(QuadDrawer& drawer, bool additive) {
    const std::span<const uint8_t> cooked = psLease_.GetDxil();
    if (cooked.empty()) {
        return false;
    }
    if (context_.device == nullptr || context_.deviceGeneration == 0u) {
        DEBUGLOG::PushRenderError("[PostEffect][ERROR] no graphics device yet; postpone the post constants.");
        return false;
    }
    SharedConstantUploads& shared = GetSharedConstantUploads();
    if (shared.context.device != context_.device || shared.context.deviceGeneration != context_.deviceGeneration) {
        // 装置が変わった：前の装置の頁はすぐ放す（前の退役の列はもう無いかもしれない）。
        for (DX::DynamicUploadBuffer& upload : shared.uploads) {
            upload.Finalize(nullptr);
        }
    }
    shared.context = context_;
    DX::DynamicUploadBuffer& upload = shared.uploads[context_.frameIndex % GFX::kFrameResourceCount];
    if (!upload.IsInitialized() &&
        !upload.Init(context_.device, kConstantPageBytes, GFX::UPLOAD_TRAFFIC::Owner::PassConstants)) {
        DEBUGLOG::PushRenderError("[PostEffect][ERROR] could not create the post constant upload page.");
        return false;
    }
    upload.ResetForFrame(context_.currentFrameRetireFenceValue);
    const DX::UploadAllocation allocation = upload.Allocate(sizeof(params_));
    if (!allocation) {
        DEBUGLOG::PushRenderError("[PostEffect][ERROR] could not allocate post constants; the draw was skipped.");
        return false;
    }
    std::memcpy(allocation.cpuAddress, &params_, sizeof(params_));

    if (!drawer.SetPixelShader(cooked, additive)) {
        return false;
    }
    drawer.SetConstantBuffer(allocation.gpuAddress);
    return true;
}

} // namespace POST
} // namespace HIKARI

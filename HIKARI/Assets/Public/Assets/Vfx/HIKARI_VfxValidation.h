#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "Assets/Vfx/HIKARI_VfxAssetData.h"
#include "RenderContracts/Texture/HIKARI_TextureTypes.h"

namespace HIKARI::VFX {

enum class VfxDiagnosticSeverity : uint8_t {
    Info,
    Warning,
    Error,
};

struct VfxDiagnostic {
    VfxDiagnosticSeverity severity = VfxDiagnosticSeverity::Error;
    std::string code{};
    std::string message{};
    std::string subjectId{};
};

std::vector<VfxDiagnostic> ValidateVfxAsset(const VfxAssetData& asset);
bool HasVfxErrors(const std::vector<VfxDiagnostic>& diagnostics) noexcept;

// 遮罩・ノイズ・細部ノイズ・流向の口は値をデータとして読む。sRGB で取り込んだ貼図だと溶解の閾値や流れの向きが
// ガンマで歪むので Vfx.TextureColorSpace の警告を足す。colorSpaceOf は貼図資産の色空間を返す（分からない時は nullopt）。
void AppendVfxTextureColorSpaceDiagnostics(
    const VfxAssetData& asset,
    const std::function<std::optional<TextureAssetColorSpace>(const AssetGuid&)>& colorSpaceOf,
    std::vector<VfxDiagnostic>& diagnostics);

} // namespace HIKARI::VFX

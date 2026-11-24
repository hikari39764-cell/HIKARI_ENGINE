#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Assets/Vfx/HIKARI_VfxAssetData.h"
#include "RenderContracts/Texture/HIKARI_TextureTypes.h"

namespace HIKARI {
class AssetDatabase;
}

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

// 診断の subjectId（層・モジュール・効果・曲線の鍵・特殊出力などの安定 ID）が源 JSON のどの欄を指すか。
// emitters[2].modules.spawn のような正規化前の添字付きパスを返す。入力（inputs[k]）も含む。見つからなければ空。
std::string LocateVfxSubject(const VfxAssetData& asset, std::string_view subjectId);

// 遮罩・ノイズ・細部ノイズ・流向の口は値をデータとして読む。sRGB で取り込んだ貼図だと溶解の閾値や流れの向きが
// ガンマで歪むので Vfx.TextureColorSpace の警告を足す。colorSpaceOf は貼図資産の色空間を返す（分からない時は nullopt）。
void AppendVfxTextureColorSpaceDiagnostics(
    const VfxAssetData& asset,
    const std::function<std::optional<TextureAssetColorSpace>(const AssetGuid&)>& colorSpaceOf,
    std::vector<VfxDiagnostic>& diagnostics);
// 貼図の色空間を資産データベースから引く版（取り込み・ファイル検査・vfx.apply が同じ引き方をする）。内蔵の貼図は
// データベースに無いので対象外（色空間は内蔵目録で正してある）。
void AppendVfxTextureColorSpaceDiagnostics(const VfxAssetData& asset, const AssetDatabase& database,
                                           std::vector<VfxDiagnostic>& diagnostics);

} // namespace HIKARI::VFX

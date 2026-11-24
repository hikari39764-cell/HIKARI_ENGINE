#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <json.hpp>

#include "Editor/Workspaces/Vfx/HIKARI_VfxPreviewBounds.h"
#include "Render3D/Core/HIKARI_Camera3D.h"

namespace HIKARI::EDITOR {

// 特効プレビューの機位の名前つき預設。どれも特効の範囲（EstimateVfxPreviewBounds の Framing）から機位を決める。
enum class VfxPreviewCameraPreset : uint8_t { Front, Side, Top, ThreeQuarter, GameplayTop };

inline constexpr std::array<VfxPreviewCameraPreset, 5> kVfxPreviewCameraPresets{
    VfxPreviewCameraPreset::Front, VfxPreviewCameraPreset::Side, VfxPreviewCameraPreset::Top,
    VfxPreviewCameraPreset::ThreeQuarter, VfxPreviewCameraPreset::GameplayTop};

// gameplay_top（俯視戦闘）の取り決め。俯視アクションゲームの標準的な戦闘カメラに合わせる：
// 水平から 55° 見下ろし、特効の範囲（外接球）の直径が画面の短辺の約 40% になる距離に置く。
inline constexpr float kGameplayTopPitchDegrees = 55.0f;
inline constexpr float kGameplayTopFrameFraction = 0.40f;
// それ以外の預設は、外接球の直径が画面の短辺の約 80% になる距離に置く（見切れない程度に大きく）。
inline constexpr float kFramedPresetFrameFraction = 0.80f;

const char* VfxPreviewCameraPresetName(VfxPreviewCameraPreset preset) noexcept;
std::optional<VfxPreviewCameraPreset> FindVfxPreviewCameraPreset(std::string_view name) noexcept;

// 機位の指定。preset があれば範囲から決め、無ければ position / target を使う。
struct VfxPreviewCameraSpec {
    std::optional<VfxPreviewCameraPreset> preset;
    MATH::Vec3 position{};
    MATH::Vec3 target{};
    // 無ければ基準のカメラの画角のまま。
    std::optional<float> fovDegrees;
    // 結果と接触表の見出し。
    std::string label;
};

// "gameplay_top" のような名前か、{position:[x,y,z], target:[x,y,z], fovDegrees?, label?}。形が合わなければ false と理由。
bool ReadVfxPreviewCameraSpec(const nlohmann::json& value, VfxPreviewCameraSpec& spec, std::string& error);

// 範囲が使えないとき（粒子の無い特効など）の代わりの外接球。
VfxPreviewBounds FallbackVfxPreviewBounds() noexcept;

// 機位から実際のカメラを作る。base は画角・近遠面の既定（aspect は描画先の縦横比）。
Camera3D ResolveVfxPreviewCamera(const VfxPreviewCameraSpec& spec, const VfxPreviewBounds& bounds, const Camera3D& base,
                                 float aspect);

// 結果に書くカメラの説明（位置、注視点、画角）。
nlohmann::json DescribeVfxPreviewCamera(const Camera3D& camera);

} // namespace HIKARI::EDITOR

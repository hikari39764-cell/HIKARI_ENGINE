#pragma once

#include <cstdint>
#include <optional>

#include "Core/Math/HIKARI_Math3D.h"
#include "Render3D/Core/HIKARI_Camera3D.h"
#include "Scene/HIKARI_SceneObjectId.h"

namespace HIKARI {
class World;
}

namespace HIKARI::CAMERA {

// 主ビューへ渡す相机だけを置き換える指定（play.run の指定機位）。ゲームの相机・場面の相机・監听・ゲームへ渡す主ビューの
// 快照・流体の観測者は置き換えない。Play の間だけ有効。
struct ViewCameraOverride {
    bool orbit = false; // true：objectId の表示姿勢の周りを azimuth / elevation / distance で回る
    MATH::Vec3 position{};
    MATH::Vec3 target{}; // orbit = false の時の機位
    SceneObjectId objectId{};
    float azimuthDegrees = 0.0f;
    float elevationDegrees = 20.0f;
    float distance = 6.0f;
    float fovDegrees = 0.0f; // 0 はゲームの相机の画角
    uint64_t revision = 0;   // 指定が変わるたびに増やす（cameraCut の判定）
};

// 機位の内容が同じか（revision は見ない）。
bool SameViewpoint(const ViewCameraOverride& left, const ViewCameraOverride& right);

// 検査用の機位（scene.capture_views と play.run の指定機位で共用）。azimuth 0 は +Z、elevation は上向きが正。
MATH::Vec3 ViewpointOrbitDirection(float azimuthDegrees, float elevationDegrees);

// eye から look を見る透視相机。真上・真下は上方向を奥（−Z）へ倒し、近・遠は距離から決める。
Camera3D MakeViewpointCamera(const MATH::Vec3& eye, const MATH::Vec3& look, float fovYRadians, float aspect);

// 指定機位から主ビュー用の相机を作る。orbit は物体の表示姿勢（物理の補間後）の位置を中心にする。物体が無い・機位が
// 有限でない・eye と target が重なる時は nullopt（呼び出し側はゲームの相机をそのまま使う）。近・遠とレンズ（景深・
// 運動ブラー）はゲームの相机のもの。
// 景深と運動ブラーは使わない（MakeViewpointCamera の相机は既定でどちらも無効）。
std::optional<Camera3D> ResolveViewCameraOverride(const ViewCameraOverride& value, const World& world,
                                                  const Camera3D& gameCamera, float aspect);

} // namespace HIKARI::CAMERA

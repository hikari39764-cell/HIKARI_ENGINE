#pragma once

#include <json.hpp>

#include "Assets/Vfx/HIKARI_VfxAssetData.h"

namespace HIKARI::VFX {

// 特効（.hvfx）の能力一覧。智能体が .hvfx を書く前に読む一つの JSON（schema "hikari.vfx.capabilities"）。
// 中身は現在の表と定数から作る：列挙の名前（HIKARI_VfxEnumNames.h）と説明（HIKARI_VfxEnumDescriptions.h）、描画形状の約定
// （HIKARI_VfxRenderShapeContract.h）、材質効果の目録（HIKARI_MaterialEffectStack.h）、可バインド属性の表、内蔵貼図の清単
// （エンジン内容の Vfx/BuiltinAssets.json、エンジン内容が開いていなければ名前だけ）、プリセット、各種の上限、
// そして format（全欄を埋めた見本資産と、欄ごとの型・範囲・既定・必須）。同じ入力なら出力は同じ。
nlohmann::json DescribeVfxCapabilities();

// 全欄を埋めた見本資産（層の種類ごとに 1 層、材質効果は 37 種を 1 つずつ）。ValidateVfxAsset を通る。
// 取り込める特効の手本ではなく、欄の形を示す見本であり、材質効果を詰め込み過ぎているのでそのまま描画はしない。
VfxAssetData MakeVfxFormatExampleAsset();

} // namespace HIKARI::VFX

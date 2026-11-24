#pragma once

#include <json.hpp>

#include "Vfx/Post/HIKARI_PostTypes.h"

namespace HIKARI::POST {

// 効果のパラメーターの一覧（キー・表示名・成分数・既定・範囲）。profile があれば現在値（value）も付ける。
// 編集器の post.profile.describe と hikari describe-postprocess が同じ関数で作る。
nlohmann::json DescribePostParameters(const PostEffectDefinition& effect, const PostProfileAsset* profile);

// 後処理の能力一覧（hikari describe-postprocess）：.hpostprofile の書式と見本、エンジン内蔵の効果ごとのパラメーターと
// 既定のプロファイル。パラメーターの宣言は効果ファイル（.hposteffect）が唯一で、ここは読み出して並べるだけ。
// エンジン内容が開いていなければ効果の中身は読めず、名前だけを返す。
nlohmann::json DescribePostCapabilities();

} // namespace HIKARI::POST

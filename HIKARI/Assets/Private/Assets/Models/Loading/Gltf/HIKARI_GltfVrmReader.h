#pragma once

#include "Assets/Models/Loading/Gltf/HIKARI_GltfAccessorReader.h"
#include "RenderContracts/Model/HIKARI_ModelAsset.h"

namespace HIKARI::ASSETS::MODELS::GLTF {

// VRM 1.0（VRMC_vrm）の表情を読む。preset と custom の各表情の形態目標の組を、節点から網格の番号へ直して入れる
// （網格と形態目标を読んだ後に呼ぶ。範囲外の組は落とす）。材質の色・UV の組は読まない（診断に残す）。
void ReadVrmExpressions(const Json& root, ModelAsset& asset);

} // namespace HIKARI::ASSETS::MODELS::GLTF
